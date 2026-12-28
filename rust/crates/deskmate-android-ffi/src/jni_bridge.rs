use std::ptr;

use deskmate_mobile_core::cabi::{dm_mc_pressure_eval, dm_mobile_core_v1};
use deskmate_mobile_engine::decode_qr_luma;
use deskmate_protocol::session::DeviceSessionConfig;
use jni::objects::{JByteArray, JClass, JString};
use jni::sys::{jfloat, jint, jstring};
use jni::JNIEnv;

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_decodeQrLumaRust(
    env: JNIEnv<'_>,
    _class: JClass<'_>,
    luma: JByteArray<'_>,
    width: jint,
    height: jint,
    row_stride: jint,
) -> jstring {
    let decoded = decode_luma_array(&env, &luma, width, height, row_stride);
    env.new_string(decoded.unwrap_or_default())
        .map_or(ptr::null_mut(), |value| value.into_raw())
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_evalPressureCurveRust(
    _env: JNIEnv<'_>,
    _class: JClass<'_>,
    mode: jint,
    gamma: jfloat,
    p0: jfloat,
    p1: jfloat,
    p2: jfloat,
    p3: jfloat,
    raw: jfloat,
) -> jfloat {
    let mode_u8 = if (0..=3).contains(&mode) {
        mode as u8
    } else {
        1
    };
    dm_mc_pressure_eval(mode_u8, gamma, p0, p1, p2, p3, raw)
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_invokeMobileCoreJsonRust(
    mut env: JNIEnv<'_>,
    _class: JClass<'_>,
    op: JString<'_>,
    req_json: JString<'_>,
) -> jstring {
    if op.is_null() {
        return ptr::null_mut();
    }
    let op_owned: String = match env.get_string(&op) {
        Ok(value) => value.into(),
        Err(_) => return ptr::null_mut(),
    };
    let req_owned: String = if req_json.is_null() {
        "{}".to_owned()
    } else {
        match env.get_string(&req_json) {
            Ok(value) => value.into(),
            Err(_) => return ptr::null_mut(),
        }
    };

    let api_ptr = dm_mobile_core_v1();
    if api_ptr.is_null() {
        return ptr::null_mut();
    }
    let api = unsafe { &*api_ptr };
    let op_bytes = op_owned.as_bytes();
    let req_bytes = req_owned.as_bytes();
    let mut out_len: usize = 0;
    let out_ptr = unsafe {
        (api.invoke_json)(
            op_bytes.as_ptr(),
            op_bytes.len(),
            req_bytes.as_ptr(),
            req_bytes.len(),
            &mut out_len,
        )
    };
    if out_ptr.is_null() || out_len == 0 {
        return ptr::null_mut();
    }
    let out_slice = unsafe { std::slice::from_raw_parts(out_ptr, out_len) };
    let result_json = std::str::from_utf8(out_slice).ok().map(str::to_owned);
    unsafe { (api.free_string)(out_ptr, out_len) };
    let Some(json) = result_json else {
        return ptr::null_mut();
    };
    env.new_string(json)
        .map_or(ptr::null_mut(), |value| value.into_raw())
}

fn decode_luma_array(
    env: &JNIEnv<'_>,
    luma: &JByteArray<'_>,
    width: jint,
    height: jint,
    row_stride: jint,
) -> Option<String> {
    if luma.is_null()
        || !(21..=16_384).contains(&width)
        || !(21..=16_384).contains(&height)
        || !(width..=32_768).contains(&row_stride)
    {
        return None;
    }
    let (width, height, row_stride) = (width as usize, height as usize, row_stride as usize);
    let required = (height - 1) * row_stride + width;
    if (env.get_array_length(luma).ok()? as usize) < required {
        return None;
    }
    let mut bytes = vec![0_i8; required];
    env.get_byte_array_region(luma, 0, &mut bytes).ok()?;
    let bytes = unsafe { std::slice::from_raw_parts(bytes.as_ptr().cast::<u8>(), bytes.len()) };
    decode_qr_luma(bytes, width, height, row_stride)
}

use std::collections::HashMap;
use std::sync::atomic::{AtomicI64, Ordering};
use std::sync::{Arc, LazyLock, Mutex};

use deskmate_mobile_engine::{
    apply_update_mirror_prefix, discover_lan_hosts_with_ifaces_json, forget_lan_host,
    get_lan_trusted_hosts_json, parse_and_verify_update_manifest_json, parse_lan_pairing_uri_json,
    probe_lan_host_json, verify_update_artifact_file_msg, ClipboardSendResult, LanConnectOptions,
    RuntimeDeviceConfigC, RuntimeStopHandle,
};
use deskmate_protocol::lan_policy::{
    parse_pairing_uri, validate_lan_address, LanPairingEndpoint, LanPolicyError,
    K_DEFAULT_LAN_CONTROL_PORT,
};
use deskmate_protocol::protocol::{
    ClientPlatform, K_CLIPBOARD_MAX_UTF8_BYTES, K_MAX_NON_VIDEO_PAYLOAD, K_MAX_TEXT_INPUT_BYTES,
};
use deskmate_transport::input_frames::TouchSample;
use deskmate_transport::lan_socket::{enumerate_local_lan_ipv4, is_peer_on_usb_network};
use jni::objects::{JFloatArray, JIntArray, JObject};
use jni::sys::{jboolean, jlong, jobject, JNI_FALSE, JNI_TRUE};

use crate::backend::{create_android_runtime, AndroidRuntime};
use crate::sys::ANativeWindow;
use crate::video_decoder::WindowRef;

#[link(name = "android")]
extern "C" {
    fn ANativeWindow_fromSurface(
        env: *mut jni::sys::JNIEnv,
        surface: jobject,
    ) -> *mut ANativeWindow;
}

struct AndroidHandleState {
    runtime: AndroidRuntime,
    supports_main10: bool,
    pinned_lan: bool,
}

struct AndroidHandle {
    /// Lock-free stop handle so `requestStop()` never blocks behind `stop()` / `startLan()`.
    stop_handle: RuntimeStopHandle,
    state: Mutex<AndroidHandleState>,
}

impl AndroidHandleState {
    fn session_config(&self, width: jint, height: jint, refresh: jint) -> DeviceSessionConfig {
        let width = if width > 0 { width } else { 1920 };
        let height = if height > 0 { height } else { 1200 };
        let long = (width.max(height) & !1).clamp(640, 65534) as u16;
        let short = (width.min(height) & !1).clamp(480, 65534) as u16;
        let (width, height) = if width < height {
            (short, long)
        } else {
            (long, short)
        };
        let base = RuntimeDeviceConfigC {
            width,
            height,
            refresh_hz: u16::try_from(refresh)
                .ok()
                .filter(|&hz| hz > 0)
                .unwrap_or(60),
            client_platform: ClientPlatform::Android as u8,
            supports_hevc: true,
            supports_p010: self.supports_main10,
            supports_clipboard_sync: true,
            supports_readiness_feedback: true,
            supports_input_share: false,
        };
        self.runtime.build_session_config(base)
    }
}

type Handle = Arc<AndroidHandle>;
static HANDLES: LazyLock<Mutex<HashMap<jlong, Handle>>> =
    LazyLock::new(|| Mutex::new(HashMap::new()));
static NEXT_HANDLE: AtomicI64 = AtomicI64::new(1);

fn get_handle(handle: jlong) -> Option<Handle> {
    HANDLES
        .lock()
        .unwrap_or_else(|e| e.into_inner())
        .get(&handle)
        .cloned()
}

fn with_handle<T: Default>(handle: jlong, f: impl FnOnce(&mut AndroidHandleState) -> T) -> T {
    get_handle(handle).map_or_else(T::default, |value| {
        f(&mut value.state.lock().unwrap_or_else(|e| e.into_inner()))
    })
}

fn to_jni_bool(value: bool) -> jboolean {
    if value {
        JNI_TRUE
    } else {
        JNI_FALSE
    }
}

fn copy_string(env: &mut JNIEnv<'_>, value: &JString<'_>) -> String {
    if value.is_null() {
        String::new()
    } else {
        env.get_string(value)
            .map_or_else(|_| String::new(), Into::into)
    }
}

fn java_string(env: &JNIEnv<'_>, value: impl AsRef<str>) -> jstring {
    env.new_string(value)
        .map_or(ptr::null_mut(), |v| v.into_raw())
}

fn adopt_surface(env: &JNIEnv<'_>, surface: &JObject<'_>) -> Option<WindowRef> {
    if surface.is_null() {
        return None;
    }
    // The returned reference is owned by the runtime until this window is detached.
    let ptr = unsafe { ANativeWindow_fromSurface(env.get_native_interface(), surface.as_raw()) };
    unsafe { WindowRef::from_acquired(ptr) }
}

fn set_surface(runtime: &AndroidRuntime, window: Option<WindowRef>) {
    let ptr = window.as_ref().map_or(ptr::null_mut(), WindowRef::as_ptr);
    unsafe {
        runtime.set_surface_owned(
            ptr.cast(),
            window.map(|w| Arc::new(w) as Arc<dyn Send + Sync>),
        );
    }
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_create(
    _env: JNIEnv<'_>,
    _class: JClass<'_>,
) -> jlong {
    let handle = NEXT_HANDLE.fetch_add(1, Ordering::Relaxed);
    let runtime = create_android_runtime();
    let stop_handle = runtime.stop_handle();
    HANDLES.lock().unwrap_or_else(|e| e.into_inner()).insert(
        handle,
        Arc::new(AndroidHandle {
            stop_handle,
            state: Mutex::new(AndroidHandleState {
                runtime,
                supports_main10: false,
                pinned_lan: false,
            }),
        }),
    );
    handle
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_start(
    env: JNIEnv<'_>,
    _class: JClass<'_>,
    handle: jlong,
    fd: jint,
    surface: JObject<'_>,
    width: jint,
    height: jint,
    refresh: jint,
) -> jboolean {
    if fd <= 0 {
        return JNI_FALSE;
    }
    with_handle(handle, |engine| {
        if engine.runtime.is_usb_running() {
            return JNI_TRUE;
        }
        if engine.pinned_lan && engine.runtime.is_lan_running() {
            return JNI_FALSE;
        }
        // Borrow Java's ParcelFileDescriptor fd directly (matching HarmonyOS and
        // pre-migration Android client_engine.cpp) so AccessoryLink.close() after
        // requestStop() actually releases the kernel open file description and
        // wakes poll()/read() with POLLHUP instead of leaking a dup'd fd refcount.
        // If a kernel driver ignores close() and the worker times out, FdByteIo's
        // shared external cancel flag prevents any further read()/write() on `fd`.
        let config = engine.session_config(width, height, refresh);
        if let Some(window) = adopt_surface(&env, &surface) {
            set_surface(&engine.runtime, Some(window));
        }
        let ok = engine.runtime.start_usb(fd, config).is_ok();
        if ok {
            engine.pinned_lan = false;
        }
        to_jni_bool(ok)
    })
}

#[allow(clippy::too_many_arguments)]
fn start_lan(
    env: &mut JNIEnv<'_>,
    handle: jlong,
    ip: JString<'_>,
    port: jint,
    pin: JString<'_>,
    uri: JString<'_>,
    fingerprint: JString<'_>,
    trust: JString<'_>,
    name: JString<'_>,
    fec: jint,
    preempt: jboolean,
    usb_ip: jboolean,
    surface: JObject<'_>,
    width: jint,
    height: jint,
    refresh: jint,
) -> jboolean {
    let host_ip = copy_string(env, &ip);
    let qr_uri = copy_string(env, &uri);
    let mut endpoint = LanPairingEndpoint::default();
    let target_ip = if qr_uri.is_empty() {
        if validate_lan_address(&host_ip, false, None) != LanPolicyError::Ok {
            return JNI_FALSE;
        }
        &host_ip
    } else {
        if parse_pairing_uri(&qr_uri, &mut endpoint, false) != LanPolicyError::Ok {
            return JNI_FALSE;
        }
        &endpoint.ip
    };
    let target_is_usb_ip_hint =
        usb_ip != JNI_FALSE || is_peer_on_usb_network(target_ip, &enumerate_local_lan_ipv4());
    let options = LanConnectOptions {
        host_ip: target_ip.to_owned(),
        tcp_port: u16::try_from(port)
            .ok()
            .filter(|&port| port != 0)
            .unwrap_or(K_DEFAULT_LAN_CONTROL_PORT),
        pin: copy_string(env, &pin),
        qr_uri,
        expected_fingerprint: copy_string(env, &fingerprint),
        trust_store_path: copy_string(env, &trust),
        device_name: copy_string(env, &name),
        fec_mode: u8::try_from(fec).unwrap_or_default(),
        allow_preempt_usb: preempt != JNI_FALSE || target_is_usb_ip_hint,
        target_is_usb_ip_hint,
        ..LanConnectOptions::default()
    };
    with_handle(handle, |engine| {
        if !options.allow_preempt_usb && engine.runtime.is_usb_streaming() {
            return JNI_FALSE;
        }
        let config = engine.session_config(width, height, refresh);
        if let Some(window) = adopt_surface(env, &surface) {
            set_surface(&engine.runtime, Some(window));
        }
        let started = engine
            .runtime
            .start_lan_with_config(options, config)
            .is_ok();
        if started {
            engine.pinned_lan = preempt != JNI_FALSE || target_is_usb_ip_hint;
        }
        to_jni_bool(started)
    })
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_startLan(
    mut env: JNIEnv<'_>,
    _class: JClass<'_>,
    handle: jlong,
    ip: JString<'_>,
    port: jint,
    pin: JString<'_>,
    uri: JString<'_>,
    fingerprint: JString<'_>,
    trust: JString<'_>,
    name: JString<'_>,
    fec: jint,
    surface: JObject<'_>,
    width: jint,
    height: jint,
    refresh: jint,
) -> jboolean {
    start_lan(
        &mut env,
        handle,
        ip,
        port,
        pin,
        uri,
        fingerprint,
        trust,
        name,
        fec,
        JNI_FALSE,
        JNI_FALSE,
        surface,
        width,
        height,
        refresh,
    )
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_startLanWithOptions(
    mut env: JNIEnv<'_>,
    _class: JClass<'_>,
    handle: jlong,
    ip: JString<'_>,
    port: jint,
    pin: JString<'_>,
    uri: JString<'_>,
    fingerprint: JString<'_>,
    trust: JString<'_>,
    name: JString<'_>,
    fec: jint,
    preempt: jboolean,
    usb_ip: jboolean,
    surface: JObject<'_>,
    width: jint,
    height: jint,
    refresh: jint,
) -> jboolean {
    start_lan(
        &mut env,
        handle,
        ip,
        port,
        pin,
        uri,
        fingerprint,
        trust,
        name,
        fec,
        preempt,
        usb_ip,
        surface,
        width,
        height,
        refresh,
    )
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_destroy(
    _env: JNIEnv<'_>,
    _class: JClass<'_>,
    handle: jlong,
) {
    let handle = HANDLES
        .lock()
        .unwrap_or_else(|e| e.into_inner())
        .remove(&handle);
    if let Some(handle) = handle {
        // Wake any blocked worker immediately without waiting for `state` mutex.
        handle.stop_handle.request_stop();
        let mut engine = handle.state.lock().unwrap_or_else(|e| e.into_inner());
        engine.runtime.set_clipboard_callback(None);
        engine.runtime.stop();
        set_surface(&engine.runtime, None);
    }
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_setSurface(
    env: JNIEnv<'_>,
    _class: JClass<'_>,
    handle: jlong,
    surface: JObject<'_>,
) {
    let window = adopt_surface(&env, &surface);
    if surface.is_null() || window.is_some() {
        with_handle(handle, |engine| set_surface(&engine.runtime, window));
    }
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_discoverLanHosts(
    env: JNIEnv<'_>,
    _class: JClass<'_>,
    timeout: jint,
) -> jstring {
    java_string(
        &env,
        discover_lan_hosts_with_ifaces_json(timeout.max(0) as u32, "", false),
    )
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_discoverLanHostsWithIfaces(
    mut env: JNIEnv<'_>,
    _class: JClass<'_>,
    timeout: jint,
    interfaces: JString<'_>,
) -> jstring {
    let interfaces = copy_string(&mut env, &interfaces);
    java_string(
        &env,
        discover_lan_hosts_with_ifaces_json(timeout.max(0) as u32, &interfaces, false),
    )
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_probeLanHost(
    mut env: JNIEnv<'_>,
    _class: JClass<'_>,
    ip: JString<'_>,
    timeout: jint,
) -> jstring {
    let ip = copy_string(&mut env, &ip);
    java_string(
        &env,
        probe_lan_host_json(
            &ip,
            K_DEFAULT_LAN_CONTROL_PORT,
            timeout.max(0) as u32,
            false,
        ),
    )
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_getLanTrustedHosts(
    mut env: JNIEnv<'_>,
    _class: JClass<'_>,
    path: JString<'_>,
) -> jstring {
    let path = copy_string(&mut env, &path);
    java_string(&env, get_lan_trusted_hosts_json(&path))
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_forgetLanHost(
    mut env: JNIEnv<'_>,
    _class: JClass<'_>,
    path: JString<'_>,
    fingerprint: JString<'_>,
) -> jboolean {
    let path = copy_string(&mut env, &path);
    to_jni_bool(forget_lan_host(&path, &copy_string(&mut env, &fingerprint)))
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_parseLanPairingUri(
    mut env: JNIEnv<'_>,
    _class: JClass<'_>,
    uri: JString<'_>,
) -> jstring {
    let uri = copy_string(&mut env, &uri);
    java_string(&env, parse_lan_pairing_uri_json(&uri))
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_parseAndVerifyUpdateManifest(
    mut env: JNIEnv<'_>,
    _class: JClass<'_>,
    json: JString<'_>,
    version: JString<'_>,
    platform: JString<'_>,
) -> jstring {
    let result = parse_and_verify_update_manifest_json(
        &copy_string(&mut env, &json),
        &copy_string(&mut env, &version),
        &copy_string(&mut env, &platform),
    );
    java_string(&env, result)
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_verifyUpdateArtifactFile(
    mut env: JNIEnv<'_>,
    _class: JClass<'_>,
    file: JString<'_>,
    version: JString<'_>,
    platform: JString<'_>,
    sha: JString<'_>,
    size: jlong,
    signature: JString<'_>,
) -> jstring {
    let result = verify_update_artifact_file_msg(
        &copy_string(&mut env, &file),
        &copy_string(&mut env, &version),
        &copy_string(&mut env, &platform),
        &copy_string(&mut env, &sha),
        size,
        &copy_string(&mut env, &signature),
    );
    java_string(&env, result)
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_applyUpdateMirrorPrefix(
    mut env: JNIEnv<'_>,
    _class: JClass<'_>,
    url: JString<'_>,
    prefix: JString<'_>,
) -> jstring {
    let result = apply_update_mirror_prefix(
        &copy_string(&mut env, &url),
        &copy_string(&mut env, &prefix),
    );
    java_string(&env, result)
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_setPreferredCodec(
    mut env: JNIEnv<'_>,
    _class: JClass<'_>,
    handle: jlong,
    codec: JString<'_>,
) {
    if !codec.is_null() {
        let codec = copy_string(&mut env, &codec);
        with_handle(handle, |engine| engine.runtime.set_preferred_codec(&codec));
    }
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_setClientHdrCapabilities(
    mut env: JNIEnv<'_>,
    _class: JClass<'_>,
    handle: jlong,
    main10: jboolean,
    hdr10: jboolean,
    codec: JString<'_>,
) {
    let codec = copy_string(&mut env, &codec);
    with_handle(handle, |engine| {
        engine.supports_main10 = main10 != JNI_FALSE;
        engine.runtime.set_client_hdr_capabilities(
            engine.supports_main10,
            hdr10 != JNI_FALSE,
            codec,
        );
    });
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_setClientHevc444Support(
    _env: JNIEnv<'_>,
    _class: JClass<'_>,
    handle: jlong,
    enabled: jboolean,
) {
    with_handle(handle, |engine| {
        engine
            .runtime
            .set_client_hevc444_support(enabled != JNI_FALSE);
    });
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_sendTextInputUtf8(
    env: JNIEnv<'_>,
    _class: JClass<'_>,
    handle: jlong,
    bytes: JByteArray<'_>,
) -> jboolean {
    if bytes.is_null() {
        return JNI_FALSE;
    }
    let len = env.get_array_length(&bytes).unwrap_or(0) as usize;
    if !(1..=K_MAX_TEXT_INPUT_BYTES).contains(&len) {
        return JNI_FALSE;
    }
    let Ok(bytes) = env.convert_byte_array(&bytes) else {
        return JNI_FALSE;
    };
    let Ok(text) = std::str::from_utf8(&bytes) else {
        return JNI_FALSE;
    };
    with_handle(handle, |engine| {
        to_jni_bool(engine.runtime.send_text_input(text))
    })
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_touchBarAction(
    mut env: JNIEnv<'_>,
    _class: JClass<'_>,
    handle: jlong,
    kind: jint,
    param: jint,
    payload: JString<'_>,
) -> jboolean {
    let payload = copy_string(&mut env, &payload);
    with_handle(handle, |engine| {
        to_jni_bool(engine.runtime.touchbar_action(kind as u8, param, &payload))
    })
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_setClipboardListener(
    env: JNIEnv<'_>,
    _class: JClass<'_>,
    handle: jlong,
    listener: JObject<'_>,
) {
    let callback = if listener.is_null() {
        None
    } else {
        let (Ok(vm), Ok(listener)) = (env.get_java_vm(), env.new_global_ref(listener)) else {
            return;
        };
        Some(Arc::new(move |text: &str| {
            if let Ok(mut env) = vm.attach_current_thread() {
                if let Ok(bytes) = env.byte_array_from_slice(text.as_bytes()) {
                    let _ = env.call_method(
                        listener.as_obj(),
                        "onClipboardReceived",
                        "([B)V",
                        &[jni::objects::JValue::Object(bytes.as_ref())],
                    );
                    if env.exception_check().unwrap_or(false) {
                        let _ = env.exception_clear();
                    }
                }
            }
        })
            as deskmate_mobile_engine::engine_state::ClipboardCallback)
    };
    with_handle(handle, |engine| {
        engine.runtime.set_clipboard_callback(callback)
    });
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_sendClipboardUtf8(
    env: JNIEnv<'_>,
    _class: JClass<'_>,
    handle: jlong,
    bytes: JByteArray<'_>,
) -> jint {
    let len = if bytes.is_null() {
        0
    } else {
        env.get_array_length(&bytes).unwrap_or(0)
    } as usize;
    if len == 0 {
        return ClipboardSendResult::EmptyPayload as jint;
    }
    if len > K_CLIPBOARD_MAX_UTF8_BYTES {
        return ClipboardSendResult::TooLarge as jint;
    }
    let Ok(bytes) = env.convert_byte_array(&bytes) else {
        return ClipboardSendResult::InvalidUtf8 as jint;
    };
    let Ok(text) = std::str::from_utf8(&bytes) else {
        return ClipboardSendResult::InvalidUtf8 as jint;
    };
    with_handle(handle, |engine| engine.runtime.send_clipboard_text(text)) as jint
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_sendUplinkMicPcm(
    env: JNIEnv<'_>,
    _class: JClass<'_>,
    handle: jlong,
    bytes: JByteArray<'_>,
    len: jint,
    rate: jint,
    channels: jint,
    flags: jint,
) -> jboolean {
    if bytes.is_null() {
        return JNI_FALSE;
    }
    let capacity = env.get_array_length(&bytes).unwrap_or(0);
    let len = len.min(capacity);
    if !(1..=K_MAX_NON_VIDEO_PAYLOAD as jint).contains(&len) {
        return JNI_FALSE;
    }
    let mut data = vec![0_i8; len as usize];
    if env.get_byte_array_region(&bytes, 0, &mut data).is_err() {
        return JNI_FALSE;
    }
    let bytes = unsafe { std::slice::from_raw_parts(data.as_ptr().cast(), data.len()) };
    with_handle(handle, |engine| {
        to_jni_bool(engine.runtime.send_uplink_mic_pcm(
            bytes,
            rate.max(8000) as u32,
            channels.clamp(1, 2) as u8,
            flags as u16,
        ))
    })
}

#[allow(clippy::too_many_arguments)]
fn touch_frame(
    env: &JNIEnv<'_>,
    handle: jlong,
    cancel: jboolean,
    canvas: bool,
    count: jint,
    ids: JIntArray<'_>,
    xs: JFloatArray<'_>,
    ys: JFloatArray<'_>,
) {
    if cancel != JNI_FALSE || count <= 0 {
        with_handle(handle, |engine| {
            engine
                .runtime
                .touch_frame_with_options(&[], cancel != JNI_FALSE, canvas);
        });
        return;
    }
    if ids.is_null() || xs.is_null() || ys.is_null() {
        return;
    }
    if [
        env.get_array_length(&ids),
        env.get_array_length(&xs),
        env.get_array_length(&ys),
    ]
    .into_iter()
    .any(|len| len.unwrap_or(0) < count)
    {
        return;
    }
    const MAX_CONTACTS: usize = 32;
    let len = (count as usize).min(MAX_CONTACTS);
    let mut id_values = [0_i32; MAX_CONTACTS];
    let mut x_values = [0_f32; MAX_CONTACTS];
    let mut y_values = [0_f32; MAX_CONTACTS];
    if env
        .get_int_array_region(&ids, 0, &mut id_values[..len])
        .is_err()
        || env
            .get_float_array_region(&xs, 0, &mut x_values[..len])
            .is_err()
        || env
            .get_float_array_region(&ys, 0, &mut y_values[..len])
            .is_err()
    {
        return;
    }
    let samples = std::array::from_fn::<_, MAX_CONTACTS, _>(|idx| TouchSample {
        pointer_id: id_values[idx],
        x: x_values[idx],
        y: y_values[idx],
        pressed: true,
    });
    with_handle(handle, |engine| {
        engine
            .runtime
            .touch_frame_with_options(&samples[..len], false, canvas);
    });
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_touchFrame(
    env: JNIEnv<'_>,
    _class: JClass<'_>,
    handle: jlong,
    cancel: jboolean,
    count: jint,
    ids: JIntArray<'_>,
    xs: JFloatArray<'_>,
    ys: JFloatArray<'_>,
) {
    touch_frame(&env, handle, cancel, false, count, ids, xs, ys);
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_touchFrameWithOptions(
    env: JNIEnv<'_>,
    _class: JClass<'_>,
    handle: jlong,
    cancel: jboolean,
    canvas: jboolean,
    count: jint,
    ids: JIntArray<'_>,
    xs: JFloatArray<'_>,
    ys: JFloatArray<'_>,
) {
    touch_frame(
        &env,
        handle,
        cancel,
        canvas != JNI_FALSE,
        count,
        ids,
        xs,
        ys,
    );
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_isRustMicAvailable(
    _env: JNIEnv<'_>,
    _class: JClass<'_>,
) -> jboolean {
    JNI_TRUE
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_snapshot(
    env: JNIEnv<'_>,
    _class: JClass<'_>,
    handle: jlong,
) -> jstring {
    let snapshot = with_handle(handle, |engine| engine.runtime.snapshot_json());
    java_string(&env, if snapshot.is_empty() { "{}" } else { &snapshot })
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_touchBarStateJson(
    env: JNIEnv<'_>,
    _class: JClass<'_>,
    handle: jlong,
) -> jstring {
    let snapshot = with_handle(handle, |engine| engine.runtime.touchbar_state_json());
    java_string(&env, if snapshot.is_empty() { "{}" } else { &snapshot })
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_isRunning(
    _env: JNIEnv<'_>,
    _class: JClass<'_>,
    handle: jlong,
) -> jboolean {
    with_handle(handle, |engine| to_jni_bool(engine.runtime.is_running()))
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_reconnectSession(
    _env: JNIEnv<'_>,
    _class: JClass<'_>,
    handle: jlong,
) -> jboolean {
    with_handle(handle, |engine| {
        to_jni_bool(engine.runtime.reconnect_session())
    })
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_requestStop(
    _env: JNIEnv<'_>,
    _class: JClass<'_>,
    handle: jlong,
) {
    if let Some(handle) = get_handle(handle) {
        handle.stop_handle.request_stop();
    }
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_stop(
    _env: JNIEnv<'_>,
    _class: JClass<'_>,
    handle: jlong,
) {
    with_handle(handle, |engine| {
        engine.pinned_lan = false;
        engine.runtime.stop();
    });
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_stopLan(
    _env: JNIEnv<'_>,
    _class: JClass<'_>,
    handle: jlong,
) {
    with_handle(handle, |engine| {
        engine.pinned_lan = false;
        engine.runtime.stop_lan();
    });
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_setViewport(
    _env: JNIEnv<'_>,
    _class: JClass<'_>,
    handle: jlong,
    width: jint,
    height: jint,
) {
    with_handle(handle, |engine| {
        engine
            .runtime
            .set_viewport(width.max(0) as u32, height.max(0) as u32);
    });
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_setDisplayMetrics(
    _env: JNIEnv<'_>,
    _class: JClass<'_>,
    handle: jlong,
    width: jint,
    height: jint,
    refresh: jint,
) {
    with_handle(handle, |engine| {
        engine.runtime.set_display_metrics(
            width.max(0) as u32,
            height.max(0) as u32,
            1.0,
            refresh.max(0) as u32,
        );
    });
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_setPreferredRefreshHz(
    _env: JNIEnv<'_>,
    _class: JClass<'_>,
    handle: jlong,
    refresh: jint,
) {
    with_handle(handle, |engine| {
        engine
            .runtime
            .set_preferred_refresh_hz(refresh.max(0) as u32);
    });
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_setPreferredResolution(
    _env: JNIEnv<'_>,
    _class: JClass<'_>,
    handle: jlong,
    width: jint,
    height: jint,
) {
    with_handle(handle, |engine| {
        engine
            .runtime
            .set_preferred_resolution(width.max(0) as u32, height.max(0) as u32);
    });
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_setTouchEnabled(
    _env: JNIEnv<'_>,
    _class: JClass<'_>,
    handle: jlong,
    enabled: jboolean,
) {
    with_handle(handle, |engine| {
        engine.runtime.set_touch_enabled(enabled != JNI_FALSE);
    });
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_setAudioPlaybackEnabled(
    _env: JNIEnv<'_>,
    _class: JClass<'_>,
    handle: jlong,
    enabled: jboolean,
) {
    with_handle(handle, |engine| {
        engine
            .runtime
            .set_audio_playback_enabled(enabled != JNI_FALSE);
    });
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_setDisplayTrackpadTuning(
    _env: JNIEnv<'_>,
    _class: JClass<'_>,
    handle: jlong,
    pointer: jfloat,
    scroll: jfloat,
) {
    with_handle(handle, |engine| {
        engine.runtime.set_display_trackpad_tuning(pointer, scroll);
    });
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_setWorkMode(
    _env: JNIEnv<'_>,
    _class: JClass<'_>,
    handle: jlong,
    mode: jint,
) -> jboolean {
    with_handle(handle, |engine| {
        to_jni_bool(engine.runtime.set_work_mode(mode as u8))
    })
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_setStreamQuality(
    _env: JNIEnv<'_>,
    _class: JClass<'_>,
    handle: jlong,
    preset: jint,
    max_bitrate: jint,
) -> jboolean {
    with_handle(handle, |engine| {
        to_jni_bool(engine.runtime.set_stream_quality(
            preset as u8,
            max_bitrate.clamp(0, i32::from(u16::MAX)) as u16,
        ))
    })
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_setColorProfile(
    _env: JNIEnv<'_>,
    _class: JClass<'_>,
    handle: jlong,
    mode: jint,
) -> jboolean {
    with_handle(handle, |engine| {
        to_jni_bool(engine.runtime.set_color_profile(mode as u8))
    })
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_setDynamicRangeMode(
    _env: JNIEnv<'_>,
    _class: JClass<'_>,
    handle: jlong,
    mode: jint,
) -> jboolean {
    with_handle(handle, |engine| {
        to_jni_bool(engine.runtime.set_dynamic_range_mode(mode as u8))
    })
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_sendInput(
    _env: JNIEnv<'_>,
    _class: JClass<'_>,
    handle: jlong,
    kind: jint,
    id: jint,
    flags: jint,
    x: jfloat,
    y: jfloat,
    dx: jfloat,
    dy: jfloat,
    keycode: jint,
) -> jboolean {
    with_handle(handle, |engine| {
        to_jni_bool(engine.runtime.send_input(
            kind as u8,
            id as u8,
            flags as u16,
            x,
            y,
            dx,
            dy,
            keycode as u32,
        ))
    })
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_sendPenInput(
    _env: JNIEnv<'_>,
    _class: JClass<'_>,
    handle: jlong,
    phase: jint,
    flags: jint,
    x: jfloat,
    y: jfloat,
    pressure: jfloat,
    tilt_x: jfloat,
    tilt_y: jfloat,
    twist: jfloat,
) -> jboolean {
    with_handle(handle, |engine| {
        to_jni_bool(engine.runtime.send_pen_input(
            phase as u8,
            flags as u16,
            x,
            y,
            pressure,
            tilt_x,
            tilt_y,
            twist,
        ))
    })
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_touchBarSubscribe(
    _env: JNIEnv<'_>,
    _class: JClass<'_>,
    handle: jlong,
    mask: jint,
    flags: jint,
    hz: jint,
    bands: jint,
) -> jboolean {
    with_handle(handle, |engine| {
        to_jni_bool(engine.runtime.touchbar_subscribe(
            mask as u16,
            flags as u8,
            hz as u8,
            bands as u8,
        ))
    })
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_setMicCaptureGate(
    _env: JNIEnv<'_>,
    _class: JClass<'_>,
    handle: jlong,
    enabled: jboolean,
    session: jlong,
    request: jlong,
) -> jboolean {
    with_handle(handle, |engine| {
        to_jni_bool(engine.runtime.set_mic_capture_gate(
            enabled != JNI_FALSE,
            session.max(0) as u64,
            request.max(0) as u64,
        ))
    })
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_requestMicHotStandby(
    _env: JNIEnv<'_>,
    _class: JClass<'_>,
    handle: jlong,
    enabled: jboolean,
) -> jboolean {
    with_handle(handle, |engine| {
        to_jni_bool(engine.runtime.request_mic_hot_standby(enabled != JNI_FALSE))
    })
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_setMicMuted(
    _env: JNIEnv<'_>,
    _class: JClass<'_>,
    handle: jlong,
    muted: jboolean,
) -> jboolean {
    with_handle(handle, |engine| {
        to_jni_bool(engine.runtime.set_mic_muted(muted != JNI_FALSE))
    })
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_sendMicControl(
    _env: JNIEnv<'_>,
    _class: JClass<'_>,
    handle: jlong,
    command: jint,
    flags: jint,
    rate: jint,
    channels: jint,
) -> jboolean {
    with_handle(handle, |engine| {
        to_jni_bool(engine.runtime.send_mic_control(
            command as u8,
            flags as u8,
            rate.max(0) as u32,
            channels.clamp(0, 2) as u8,
        ))
    })
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_startNativeMicCapture(
    _env: JNIEnv<'_>,
    _class: JClass<'_>,
    handle: jlong,
    rate: jint,
    channels: jint,
    aec: jboolean,
    muted: jboolean,
) -> jboolean {
    with_handle(handle, |engine| {
        to_jni_bool(engine.runtime.start_native_mic(
            rate.max(8000) as u32,
            channels.clamp(1, 2) as u8,
            aec != JNI_FALSE,
            muted != JNI_FALSE,
        ))
    })
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_stopNativeMicCapture(
    _env: JNIEnv<'_>,
    _class: JClass<'_>,
    handle: jlong,
) {
    with_handle(handle, |engine| {
        engine.runtime.stop_native_mic();
    });
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_setNativeMicLocalMuted(
    _env: JNIEnv<'_>,
    _class: JClass<'_>,
    handle: jlong,
    muted: jboolean,
) {
    with_handle(handle, |engine| {
        engine
            .runtime
            .set_native_mic_local_muted(muted != JNI_FALSE);
    });
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_getNativeMicRmsLevel(
    _env: JNIEnv<'_>,
    _class: JClass<'_>,
    handle: jlong,
) -> jfloat {
    with_handle(handle, |engine| engine.runtime.get_native_mic_rms_level())
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_setNativeMicAecEnabled(
    _env: JNIEnv<'_>,
    _class: JClass<'_>,
    handle: jlong,
    enabled: jboolean,
) -> jboolean {
    with_handle(handle, |engine| {
        to_jni_bool(
            engine
                .runtime
                .set_native_mic_aec_enabled(enabled != JNI_FALSE),
        )
    })
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_isNativeMicRunning(
    _env: JNIEnv<'_>,
    _class: JClass<'_>,
    handle: jlong,
) -> jboolean {
    with_handle(handle, |engine| {
        to_jni_bool(engine.runtime.is_native_mic_running())
    })
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_isNativeMicAecNsEnabled(
    _env: JNIEnv<'_>,
    _class: JClass<'_>,
    handle: jlong,
) -> jboolean {
    with_handle(handle, |engine| {
        to_jni_bool(engine.runtime.is_native_mic_aec_ns_enabled())
    })
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_nativeMicNeedsReopen(
    _env: JNIEnv<'_>,
    _class: JClass<'_>,
    handle: jlong,
) -> jboolean {
    with_handle(handle, |engine| {
        to_jni_bool(engine.runtime.native_mic_needs_reopen())
    })
}

#[no_mangle]
extern "system" fn Java_dev_deskmate_client_NativeBridge_touch(
    _env: JNIEnv<'_>,
    _class: JClass<'_>,
    handle: jlong,
    action: jint,
    id: jint,
    x: jfloat,
    y: jfloat,
) {
    with_handle(handle, |engine| {
        engine.runtime.touch_single(action, id, x, y);
    });
}
