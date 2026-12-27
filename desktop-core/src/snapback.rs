use std::collections::BTreeMap;

use crate::slice_from_raw;

pub const DM_SNAPBACK_MAX_WINDOWS_PER_DEVICE: usize = 32;
pub const DM_SNAPBACK_EMPTY_CLEAR_CONFIRMATIONS: u32 = 2;
pub const DM_SNAPBACK_MIN_CLAMP_WIDTH: f64 = 200.0;
pub const DM_SNAPBACK_MIN_CLAMP_HEIGHT: f64 = 150.0;

pub const DM_SNAPBACK_ACTION_IGNORE: i32 = 0;
pub const DM_SNAPBACK_ACTION_STORE_NON_EMPTY: i32 = 1;
pub const DM_SNAPBACK_ACTION_CLEAR_SNAPSHOT: i32 = 2;

#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct DmSnapbackRect {
    pub x: f64,
    pub y: f64,
    pub width: f64,
    pub height: f64,
}

impl DmSnapbackRect {
    fn is_valid(self) -> bool {
        self.x.is_finite()
            && self.y.is_finite()
            && self.width.is_finite()
            && self.height.is_finite()
            && self.width > 0.0
            && self.height > 0.0
    }
}

#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct DmSavedWindow {
    pub app_id_ptr: *const u8,
    pub app_id_len: usize,
    pub title_ptr: *const u8,
    pub title_len: usize,
    pub window_handle: u64,
    pub rel_x: f64,
    pub rel_y: f64,
    pub rel_w: f64,
    pub rel_h: f64,
    pub was_zoomed: u8,
}

#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct DmLiveWindow {
    pub candidate_id: u64,
    pub window_handle: u64,
    pub app_id_ptr: *const u8,
    pub app_id_len: usize,
    pub title_ptr: *const u8,
    pub title_len: usize,
    pub on_target_display: u8,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct DmSnapbackMove {
    pub candidate_index: u32,
    pub match_tier: u32,
    pub candidate_id: u64,
    pub window_handle: u64,
    pub target_frame: DmSnapbackRect,
    pub was_zoomed: u8,
}

fn trim_ascii_whitespace(bytes: &[u8]) -> &[u8] {
    let mut start = 0;
    while start < bytes.len() && bytes[start].is_ascii_whitespace() {
        start += 1;
    }
    let mut end = bytes.len();
    while end > start && bytes[end - 1].is_ascii_whitespace() {
        end -= 1;
    }
    match bytes.get(start..end) {
        Some(slice) => slice,
        None => &[],
    }
}

fn normalize_app_id_bytes(input: &[u8]) -> Vec<u8> {
    let base = match input.iter().rposition(|&b| b == b'/' || b == b'\\') {
        Some(pos) => match input.get(pos + 1..) {
            Some(rest) => rest,
            None => &[],
        },
        None => input,
    };
    trim_ascii_whitespace(base)
        .iter()
        .map(u8::to_ascii_lowercase)
        .collect()
}

fn normalize_title_lower_bytes(input: &[u8]) -> Vec<u8> {
    trim_ascii_whitespace(input)
        .iter()
        .map(u8::to_ascii_lowercase)
        .collect()
}

fn bytes_contains(haystack: &[u8], needle: &[u8]) -> bool {
    if needle.is_empty() {
        return true;
    }
    if needle.len() > haystack.len() {
        return false;
    }
    haystack.windows(needle.len()).any(|w| w == needle)
}

fn title_tier3_score(saved_lower: &[u8], cand_lower: &[u8]) -> Option<usize> {
    if saved_lower.len() < 2 || cand_lower.len() < 2 {
        return None;
    }
    let min_len = saved_lower.len().min(cand_lower.len());
    if cand_lower.starts_with(saved_lower) || saved_lower.starts_with(cand_lower) {
        return Some(1000 + min_len * 2);
    }
    if bytes_contains(cand_lower, saved_lower) || bytes_contains(saved_lower, cand_lower) {
        return Some(500 + min_len);
    }
    let mut prefix = 0usize;
    while prefix < min_len {
        let a = saved_lower.get(prefix).copied();
        let b = cand_lower.get(prefix).copied();
        if a.is_some() && a == b {
            prefix += 1;
        } else {
            break;
        }
    }
    if prefix >= 6 {
        Some(prefix)
    } else {
        None
    }
}

pub fn restore_rect(
    rel_x: f64,
    rel_y: f64,
    rel_w: f64,
    rel_h: f64,
    was_zoomed: bool,
    snap_zoomed_to_work_area: bool,
    work_area: DmSnapbackRect,
) -> DmSnapbackRect {
    if !work_area.is_valid() {
        return DmSnapbackRect {
            x: 0.0,
            y: 0.0,
            width: 0.0,
            height: 0.0,
        };
    }
    if was_zoomed && snap_zoomed_to_work_area {
        return work_area;
    }

    let min_w = DM_SNAPBACK_MIN_CLAMP_WIDTH.min(work_area.width);
    let min_h = DM_SNAPBACK_MIN_CLAMP_HEIGHT.min(work_area.height);

    let safe_w = if rel_w.is_finite() { rel_w } else { 0.6 };
    let safe_h = if rel_h.is_finite() { rel_h } else { 0.6 };
    let safe_x = if rel_x.is_finite() { rel_x } else { 0.05 };
    let safe_y = if rel_y.is_finite() { rel_y } else { 0.05 };

    let raw_w = (safe_w * work_area.width).round();
    let raw_h = (safe_h * work_area.height).round();
    let clamped_w = raw_w.clamp(min_w, work_area.width);
    let clamped_h = raw_h.clamp(min_h, work_area.height);

    let raw_x = work_area.x + (safe_x * work_area.width).round();
    let raw_y = work_area.y + (safe_y * work_area.height).round();
    let max_x = work_area.x + (work_area.width - clamped_w).max(0.0);
    let max_y = work_area.y + (work_area.height - clamped_h).max(0.0);

    let clamped_x = raw_x.clamp(work_area.x, max_x);
    let clamped_y = raw_y.clamp(work_area.y, max_y);

    DmSnapbackRect {
        x: clamped_x,
        y: clamped_y,
        width: clamped_w,
        height: clamped_h,
    }
}

struct OwnedSaved<'a> {
    raw: &'a DmSavedWindow,
    app_id: Vec<u8>,
    title_lower: Vec<u8>,
}

struct OwnedCand<'a> {
    cand_index: usize,
    raw: &'a DmLiveWindow,
    app_id: Vec<u8>,
    title_lower: Vec<u8>,
}

#[allow(clippy::too_many_arguments)]
fn claim_pair(
    saved: &[OwnedSaved<'_>],
    cands: &[OwnedCand<'_>],
    used_saved: &mut [bool],
    used_cand: &mut [bool],
    moves: &mut Vec<DmSnapbackMove>,
    s_idx: usize,
    c_idx: usize,
    tier: u32,
    target_work_area: DmSnapbackRect,
    snap_zoomed_to_work_area: bool,
) {
    if let Some(flag) = used_saved.get_mut(s_idx) {
        *flag = true;
    }
    if let Some(flag) = used_cand.get_mut(c_idx) {
        *flag = true;
    }
    let (Some(s), Some(c)) = (saved.get(s_idx), cands.get(c_idx)) else {
        return;
    };
    if c.raw.on_target_display != 0 {
        return;
    }
    let target_frame = restore_rect(
        s.raw.rel_x,
        s.raw.rel_y,
        s.raw.rel_w,
        s.raw.rel_h,
        s.raw.was_zoomed != 0,
        snap_zoomed_to_work_area,
        target_work_area,
    );
    if target_frame.is_valid() {
        let candidate_index = u32::try_from(c.cand_index).unwrap_or(u32::MAX);
        moves.push(DmSnapbackMove {
            candidate_index,
            match_tier: tier,
            candidate_id: c.raw.candidate_id,
            window_handle: c.raw.window_handle,
            target_frame,
            was_zoomed: u8::from(s.raw.was_zoomed != 0),
        });
    }
}

fn plan_moves_internal(
    saved: &[OwnedSaved<'_>],
    cands: &[OwnedCand<'_>],
    target_work_area: DmSnapbackRect,
    snap_zoomed_to_work_area: bool,
) -> Vec<DmSnapbackMove> {
    if !target_work_area.is_valid()
        || target_work_area.width <= 1.0
        || target_work_area.height <= 1.0
        || saved.is_empty()
        || cands.is_empty()
    {
        return Vec::new();
    }

    let mut used_saved = vec![false; saved.len()];
    let mut used_cand = vec![false; cands.len()];
    let mut moves = Vec::new();

    // Tier 1: non-zero exact window_handle + same normalized app_id.
    for (s_idx, s) in saved.iter().enumerate() {
        if s.raw.window_handle == 0 || s.app_id.is_empty() {
            continue;
        }
        if let Some(c_idx) = cands.iter().enumerate().find_map(|(idx, c)| {
            if !used_cand.get(idx).copied().unwrap_or(true)
                && c.raw.window_handle == s.raw.window_handle
                && c.app_id == s.app_id
            {
                Some(idx)
            } else {
                None
            }
        }) {
            claim_pair(
                saved,
                cands,
                &mut used_saved,
                &mut used_cand,
                &mut moves,
                s_idx,
                c_idx,
                1,
                target_work_area,
                snap_zoomed_to_work_area,
            );
        }
    }

    // Tier 2: same normalized app_id + trimmed case-insensitive exact title.
    for (s_idx, s) in saved.iter().enumerate() {
        if used_saved.get(s_idx).copied().unwrap_or(true)
            || s.app_id.is_empty()
            || s.title_lower.is_empty()
        {
            continue;
        }
        if let Some(c_idx) = cands.iter().enumerate().find_map(|(idx, c)| {
            if !used_cand.get(idx).copied().unwrap_or(true)
                && c.app_id == s.app_id
                && c.title_lower == s.title_lower
            {
                Some(idx)
            } else {
                None
            }
        }) {
            claim_pair(
                saved,
                cands,
                &mut used_saved,
                &mut used_cand,
                &mut moves,
                s_idx,
                c_idx,
                2,
                target_work_area,
                snap_zoomed_to_work_area,
            );
        }
    }

    // Tier 3: same normalized app_id + prefix / substring / common-prefix (>= 6 bytes).
    for (s_idx, s) in saved.iter().enumerate() {
        if used_saved.get(s_idx).copied().unwrap_or(true)
            || s.app_id.is_empty()
            || s.title_lower.is_empty()
        {
            continue;
        }
        let mut best: Option<(usize, usize)> = None;
        for (c_idx, c) in cands.iter().enumerate() {
            if used_cand.get(c_idx).copied().unwrap_or(true) || c.app_id != s.app_id {
                continue;
            }
            if let Some(score) = title_tier3_score(&s.title_lower, &c.title_lower) {
                if best.is_none_or(|(_, best_score)| score > best_score) {
                    best = Some((c_idx, score));
                }
            }
        }
        if let Some((best_c_idx, _)) = best {
            claim_pair(
                saved,
                cands,
                &mut used_saved,
                &mut used_cand,
                &mut moves,
                s_idx,
                best_c_idx,
                3,
                target_work_area,
                snap_zoomed_to_work_area,
            );
        }
    }

    // Tier 4: sole remaining unmatched window for the same app_id in both pools.
    let mut rem_saved: BTreeMap<&[u8], Vec<usize>> = BTreeMap::new();
    for (s_idx, s) in saved.iter().enumerate() {
        if !used_saved.get(s_idx).copied().unwrap_or(true) && !s.app_id.is_empty() {
            rem_saved
                .entry(s.app_id.as_slice())
                .or_default()
                .push(s_idx);
        }
    }
    let mut rem_cands: BTreeMap<&[u8], Vec<usize>> = BTreeMap::new();
    for (c_idx, c) in cands.iter().enumerate() {
        if !used_cand.get(c_idx).copied().unwrap_or(true) && !c.app_id.is_empty() {
            rem_cands
                .entry(c.app_id.as_slice())
                .or_default()
                .push(c_idx);
        }
    }
    for (app, s_list) in rem_saved {
        if let (Some(&s_idx), Some(c_list)) = (
            (s_list.len() == 1).then(|| s_list.first()).flatten(),
            rem_cands.get(app),
        ) {
            if c_list.len() == 1 {
                if let Some(&c_idx) = c_list.first() {
                    claim_pair(
                        saved,
                        cands,
                        &mut used_saved,
                        &mut used_cand,
                        &mut moves,
                        s_idx,
                        c_idx,
                        4,
                        target_work_area,
                        snap_zoomed_to_work_area,
                    );
                }
            }
        }
    }

    moves
}

/// Normalizes an application identifier or path (strips path prefix up to last
/// `/` or `\`, trims ASCII whitespace, lowercases ASCII).
///
/// # Safety
/// - If `in_ptr` is non-null and `in_len > 0`, it must be valid for `in_len` bytes.
/// - If `out_ptr` is non-null and `out_cap > 0`, it must be valid for `out_cap` writable bytes
///   and must not overlap with `in_ptr..in_ptr + in_len`.
#[no_mangle]
pub unsafe extern "C" fn dm_snapback_normalize_app_id(
    in_ptr: *const u8,
    in_len: usize,
    out_ptr: *mut u8,
    out_cap: usize,
) -> usize {
    let input = slice_from_raw(in_ptr, in_len);
    let normalized = normalize_app_id_bytes(input);
    if !out_ptr.is_null() && out_cap > 0 {
        let to_copy = normalized.len().min(out_cap);
        if to_copy > 0 {
            std::ptr::copy_nonoverlapping(normalized.as_ptr(), out_ptr, to_copy);
        }
    }
    normalized.len()
}

/// Normalizes a window frame into work-area-relative coordinates.
///
/// Returns `1` on success, `0` when inputs are invalid.
///
/// # Safety
/// Each non-null output pointer must be properly aligned and writable.
#[no_mangle]
#[allow(clippy::too_many_arguments)]
pub unsafe extern "C" fn dm_snapback_normalize_window(
    frame: DmSnapbackRect,
    work_area: DmSnapbackRect,
    min_dim: f64,
    infer_zoomed_if_unset: i32,
    out_rel_x: *mut f64,
    out_rel_y: *mut f64,
    out_rel_w: *mut f64,
    out_rel_h: *mut f64,
    out_was_zoomed: *mut u8,
) -> i32 {
    if !frame.is_valid()
        || !work_area.is_valid()
        || work_area.width <= 1.0
        || work_area.height <= 1.0
        || !min_dim.is_finite()
    {
        return 0;
    }
    if min_dim > 0.0 && (frame.width < min_dim || frame.height < min_dim) {
        return 0;
    }

    let rel_x = (frame.x - work_area.x) / work_area.width;
    let rel_y = (frame.y - work_area.y) / work_area.height;
    let mut rel_w = frame.width / work_area.width;
    let mut rel_h = frame.height / work_area.height;

    let was_zoomed = if infer_zoomed_if_unset != 0 {
        u8::from(rel_w >= 0.98 && rel_h >= 0.98)
    } else {
        rel_w = rel_w.max(0.01);
        rel_h = rel_h.max(0.01);
        0
    };

    if !out_rel_x.is_null() {
        *out_rel_x = rel_x;
    }
    if !out_rel_y.is_null() {
        *out_rel_y = rel_y;
    }
    if !out_rel_w.is_null() {
        *out_rel_w = rel_w;
    }
    if !out_rel_h.is_null() {
        *out_rel_h = rel_h;
    }
    if !out_was_zoomed.is_null() {
        *out_was_zoomed = was_zoomed;
    }
    1
}

/// Computes a clamped target frame inside `work_area` from relative coordinates.
#[no_mangle]
pub extern "C" fn dm_snapback_restore_rect(
    rel_x: f64,
    rel_y: f64,
    rel_w: f64,
    rel_h: f64,
    was_zoomed: u8,
    snap_zoomed_to_work_area: u8,
    work_area: DmSnapbackRect,
) -> DmSnapbackRect {
    restore_rect(
        rel_x,
        rel_y,
        rel_w,
        rel_h,
        was_zoomed != 0,
        snap_zoomed_to_work_area != 0,
        work_area,
    )
}

/// Plans one-to-one window snapback moves using the 4-tier matching strategy.
///
/// # Safety
/// - If `saved` is non-null and `saved_len > 0`, it must be valid for `saved_len` items,
///   and each item's string pointer must be valid for its length.
/// - If `candidates` is non-null and `cand_len > 0`, it must be valid for `cand_len` items,
///   and each item's string pointer must be valid for its length.
/// - If `out_moves` is non-null and `out_cap > 0`, it must be valid for `out_cap` writable items.
#[no_mangle]
#[allow(clippy::too_many_arguments)]
pub unsafe extern "C" fn dm_snapback_plan_moves(
    saved: *const DmSavedWindow,
    saved_len: usize,
    candidates: *const DmLiveWindow,
    cand_len: usize,
    target_work_area: DmSnapbackRect,
    snap_zoomed_to_work_area: u8,
    out_moves: *mut DmSnapbackMove,
    out_cap: usize,
) -> usize {
    let saved_slice = slice_from_raw(saved, saved_len);
    let cand_slice = slice_from_raw(candidates, cand_len);

    let owned_saved: Vec<OwnedSaved<'_>> = saved_slice
        .iter()
        .map(|s| OwnedSaved {
            raw: s,
            app_id: normalize_app_id_bytes(slice_from_raw(s.app_id_ptr, s.app_id_len)),
            title_lower: normalize_title_lower_bytes(slice_from_raw(s.title_ptr, s.title_len)),
        })
        .collect();

    let owned_cands: Vec<OwnedCand<'_>> = cand_slice
        .iter()
        .enumerate()
        .filter_map(|(idx, c)| {
            let app_id = normalize_app_id_bytes(slice_from_raw(c.app_id_ptr, c.app_id_len));
            if app_id.is_empty() {
                None
            } else {
                Some(OwnedCand {
                    cand_index: idx,
                    raw: c,
                    app_id,
                    title_lower: normalize_title_lower_bytes(slice_from_raw(
                        c.title_ptr,
                        c.title_len,
                    )),
                })
            }
        })
        .collect();

    let moves = plan_moves_internal(
        &owned_saved,
        &owned_cands,
        target_work_area,
        snap_zoomed_to_work_area != 0,
    );

    if !out_moves.is_null() && out_cap > 0 {
        let to_copy = moves.len().min(out_cap);
        if to_copy > 0 {
            std::ptr::copy_nonoverlapping(moves.as_ptr(), out_moves, to_copy);
        }
    }
    moves.len()
}

/// Computes the next snapshot store action and updates `*consecutive_empty_io`.
///
/// # Safety
/// If `consecutive_empty_io` is non-null, it must be properly aligned, readable, and writable.
#[no_mangle]
pub unsafe extern "C" fn dm_snapback_next_empty_action(
    has_existing: u8,
    is_empty: u8,
    display_online_and_active: u8,
    allow_empty_clear: u8,
    consecutive_empty_io: *mut u32,
) -> i32 {
    if display_online_and_active == 0 {
        return DM_SNAPBACK_ACTION_IGNORE;
    }
    if is_empty == 0 {
        if !consecutive_empty_io.is_null() {
            *consecutive_empty_io = 0;
        }
        return DM_SNAPBACK_ACTION_STORE_NON_EMPTY;
    }
    if allow_empty_clear == 0 {
        return DM_SNAPBACK_ACTION_IGNORE;
    }
    if has_existing == 0 {
        if !consecutive_empty_io.is_null() {
            *consecutive_empty_io = 0;
        }
        return DM_SNAPBACK_ACTION_IGNORE;
    }
    if consecutive_empty_io.is_null() {
        return DM_SNAPBACK_ACTION_IGNORE;
    }
    let next = (*consecutive_empty_io).saturating_add(1);
    if next >= DM_SNAPBACK_EMPTY_CLEAR_CONFIRMATIONS {
        *consecutive_empty_io = 0;
        DM_SNAPBACK_ACTION_CLEAR_SNAPSHOT
    } else {
        *consecutive_empty_io = next;
        DM_SNAPBACK_ACTION_IGNORE
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn mk_saved(
        app: &'static [u8],
        title: &'static [u8],
        handle: u64,
        rel: (f64, f64, f64, f64),
        was_zoomed: u8,
    ) -> DmSavedWindow {
        let (rel_x, rel_y, rel_w, rel_h) = rel;
        DmSavedWindow {
            app_id_ptr: app.as_ptr(),
            app_id_len: app.len(),
            title_ptr: title.as_ptr(),
            title_len: title.len(),
            window_handle: handle,
            rel_x,
            rel_y,
            rel_w,
            rel_h,
            was_zoomed,
        }
    }

    fn mk_live(
        cid: u64,
        handle: u64,
        app: &'static [u8],
        title: &'static [u8],
        on_target: u8,
    ) -> DmLiveWindow {
        DmLiveWindow {
            candidate_id: cid,
            window_handle: handle,
            app_id_ptr: app.as_ptr(),
            app_id_len: app.len(),
            title_ptr: title.as_ptr(),
            title_len: title.len(),
            on_target_display: on_target,
        }
    }

    #[test]
    fn normalize_app_id_strips_paths_trims_and_lowercases() {
        let cases: &[(&[u8], &[u8])] = &[
            (b"  com.tencent.xinWeChat \r\n", b"com.tencent.xinwechat"),
            (b"C:\\Program Files\\WeChat\\WeChat.EXE", b"wechat.exe"),
            (b"/Applications/Foo/Bar.App  ", b"bar.app"),
            (b"", b""),
        ];
        for &(input, expected) in cases {
            let mut buf = [0u8; 64];
            let full_len = unsafe {
                dm_snapback_normalize_app_id(
                    input.as_ptr(),
                    input.len(),
                    buf.as_mut_ptr(),
                    buf.len(),
                )
            };
            assert_eq!(full_len, expected.len());
            assert_eq!(&buf[..full_len], expected);
        }

        // Null output buffer queries length safely.
        let src = b"Chrome.EXE";
        let queried = unsafe {
            dm_snapback_normalize_app_id(src.as_ptr(), src.len(), std::ptr::null_mut(), 0)
        };
        assert_eq!(queried, 10);

        // Truncated buffer copies prefix while returning full length.
        let mut tiny = [0u8; 4];
        let full = unsafe {
            dm_snapback_normalize_app_id(src.as_ptr(), src.len(), tiny.as_mut_ptr(), tiny.len())
        };
        assert_eq!(full, 10);
        assert_eq!(&tiny, b"chro");

        // Null input is safe.
        assert_eq!(
            unsafe { dm_snapback_normalize_app_id(std::ptr::null(), 5, tiny.as_mut_ptr(), 4) },
            0
        );
    }

    #[test]
    fn normalize_and_restore_rect_match_macos_and_windows() {
        let orig_work = DmSnapbackRect {
            x: 1512.0,
            y: 25.0,
            width: 1400.0,
            height: 895.0,
        };
        let win_frame = DmSnapbackRect {
            x: 1652.0,
            y: 115.0,
            width: 700.0,
            height: 500.0,
        };
        let (mut rx, mut ry, mut rw, mut rh, mut zoomed) = (0.0, 0.0, 0.0, 0.0, 99u8);
        let ok = unsafe {
            dm_snapback_normalize_window(
                win_frame,
                orig_work,
                40.0,
                1,
                &mut rx,
                &mut ry,
                &mut rw,
                &mut rh,
                &mut zoomed,
            )
        };
        assert_eq!(ok, 1);
        assert!((rx - 0.1).abs() < 1e-3);
        assert!((rw - 0.5).abs() < 1e-3);
        assert_eq!(zoomed, 0);

        // Reject too-small window when min_dim = 40 (macOS).
        let too_small = DmSnapbackRect {
            x: 1600.0,
            y: 100.0,
            width: 30.0,
            height: 30.0,
        };
        assert_eq!(
            unsafe {
                dm_snapback_normalize_window(
                    too_small,
                    orig_work,
                    40.0,
                    1,
                    &mut rx,
                    &mut ry,
                    &mut rw,
                    &mut rh,
                    &mut zoomed,
                )
            },
            0
        );

        // Zoom inference (macOS): 98%+ of work area -> was_zoomed = 1.
        let near_full = DmSnapbackRect {
            x: 1512.0,
            y: 25.0,
            width: 1380.0,
            height: 880.0,
        };
        assert_eq!(
            unsafe {
                dm_snapback_normalize_window(
                    near_full,
                    orig_work,
                    40.0,
                    1,
                    &mut rx,
                    &mut ry,
                    &mut rw,
                    &mut rh,
                    &mut zoomed,
                )
            },
            1
        );
        assert_eq!(zoomed, 1);

        // Windows mode: infer_zoomed_if_unset = 0 clamps rel_w/rel_h >= 0.01 and leaves zoomed = 0.
        let tiny_win = DmSnapbackRect {
            x: -1920.0,
            y: -200.0,
            width: 5.0,
            height: 5.0,
        };
        let left_work = DmSnapbackRect {
            x: -1920.0,
            y: -200.0,
            width: 1920.0,
            height: 1040.0,
        };
        assert_eq!(
            unsafe {
                dm_snapback_normalize_window(
                    tiny_win,
                    left_work,
                    0.0,
                    0,
                    &mut rx,
                    &mut ry,
                    &mut rw,
                    &mut rh,
                    &mut zoomed,
                )
            },
            1
        );
        assert!((rw - 0.01).abs() < 1e-9);
        assert!((rh - 0.01).abs() < 1e-9);
        assert_eq!(zoomed, 0);

        // Restore onto negative-X work area.
        let new_work = DmSnapbackRect {
            x: -1200.0,
            y: 25.0,
            width: 1200.0,
            height: 775.0,
        };
        let restored = dm_snapback_restore_rect(0.1, 0.1, 0.5, 0.5, 0, 1, new_work);
        assert!(
            restored.x >= new_work.x && restored.x + restored.width <= new_work.x + new_work.width
        );
        assert!((restored.width - 600.0).abs() <= 1.0);

        // Out-of-bounds and tiny clamping.
        let clamped_tiny = dm_snapback_restore_rect(-0.5, 1.5, 0.02, 0.02, 0, 1, new_work);
        assert_eq!(clamped_tiny.width, 200.0);
        assert_eq!(clamped_tiny.height, 150.0);
        assert_eq!(clamped_tiny.x, new_work.x);
        assert_eq!(
            clamped_tiny.y + clamped_tiny.height,
            new_work.y + new_work.height
        );

        // Small work area < 200x150.
        let small_work = DmSnapbackRect {
            x: 100.0,
            y: 50.0,
            width: 180.0,
            height: 120.0,
        };
        let clamped_small = dm_snapback_restore_rect(0.9, 0.9, 1.8, 2.0, 0, 1, small_work);
        assert_eq!(clamped_small, small_work);

        // Zoomed snap behavior.
        let zoomed_full = dm_snapback_restore_rect(0.1, 0.1, 0.5, 0.5, 1, 1, new_work);
        assert_eq!(zoomed_full, new_work);
        let zoomed_normal = dm_snapback_restore_rect(0.1, 0.1, 0.5, 0.5, 1, 0, new_work);
        assert_eq!(zoomed_normal.width, 600.0);

        // Non-finite fallback defaults (0.05, 0.05, 0.6, 0.6).
        let nan_rect = dm_snapback_restore_rect(
            f64::NAN,
            f64::INFINITY,
            f64::NAN,
            f64::NEG_INFINITY,
            0,
            0,
            DmSnapbackRect {
                x: 0.0,
                y: 0.0,
                width: 1000.0,
                height: 1000.0,
            },
        );
        assert_eq!(nan_rect.x, 50.0);
        assert_eq!(nan_rect.y, 50.0);
        assert_eq!(nan_rect.width, 600.0);
        assert_eq!(nan_rect.height, 600.0);

        // Invalid work area returns zero rect.
        assert_eq!(
            dm_snapback_restore_rect(
                0.1,
                0.1,
                0.5,
                0.5,
                0,
                1,
                DmSnapbackRect {
                    x: 0.0,
                    y: 0.0,
                    width: 0.0,
                    height: 500.0,
                }
            ),
            DmSnapbackRect {
                x: 0.0,
                y: 0.0,
                width: 0.0,
                height: 0.0,
            }
        );
    }

    #[test]
    fn four_tier_matching_dedup_ambiguous_and_on_target() {
        let work = DmSnapbackRect {
            x: 1512.0,
            y: 25.0,
            width: 1400.0,
            height: 900.0,
        };
        let saved = [
            mk_saved(
                b"com.google.chrome",
                b"Old Tab Name",
                101,
                (0.0, 0.0, 0.5, 1.0),
                1,
            ),
            mk_saved(
                b"com.google.chrome",
                b"DeskMate Architecture",
                999,
                (0.5, 0.0, 0.5, 1.0),
                0,
            ),
            mk_saved(
                b"com.apple.preview",
                b"Design Spec v1.pdf",
                888,
                (0.1, 0.1, 0.4, 0.8),
                0,
            ),
            mk_saved(
                b"com.apple.terminal",
                b"old-shell",
                777,
                (0.2, 0.2, 0.5, 0.5),
                0,
            ),
            mk_saved(
                b"com.tencent.xinwechat",
                "微信".as_bytes(),
                555,
                (0.0, 0.0, 0.4, 0.6),
                0,
            ),
            mk_saved(b"com.closed.app", b"Gone", 444, (0.0, 0.0, 0.5, 0.5), 0),
            mk_saved(b"com.multi.editor", b"A", 301, (0.0, 0.0, 0.5, 0.5), 0),
            mk_saved(b"com.multi.editor", b"B", 302, (0.5, 0.0, 0.5, 0.5), 0),
        ];
        let cands = [
            mk_live(1, 101, b"com.google.chrome", b"New Tab - Google", 0),
            mk_live(2, 202, b"com.google.chrome", b"deskmate architecture", 0),
            mk_live(
                3,
                203,
                b"com.apple.preview",
                "Design Spec v1.pdf — Page 4".as_bytes(),
                0,
            ),
            mk_live(
                4,
                204,
                b"com.apple.terminal",
                "zsh — desk-mate".as_bytes(),
                0,
            ),
            mk_live(5, 555, b"com.tencent.xinwechat", "微信".as_bytes(), 1),
            mk_live(6, 401, b"com.multi.editor", b"X", 0),
            mk_live(7, 402, b"com.multi.editor", b"Y", 0),
        ];

        let mut out = [DmSnapbackMove {
            candidate_index: 0,
            match_tier: 0,
            candidate_id: 0,
            window_handle: 0,
            target_frame: DmSnapbackRect {
                x: 0.0,
                y: 0.0,
                width: 0.0,
                height: 0.0,
            },
            was_zoomed: 0,
        }; 8];

        let count = unsafe {
            dm_snapback_plan_moves(
                saved.as_ptr(),
                saved.len(),
                cands.as_ptr(),
                cands.len(),
                work,
                1,
                out.as_mut_ptr(),
                out.len(),
            )
        };
        assert_eq!(count, 4);

        let by_id: BTreeMap<u64, &DmSnapbackMove> =
            out[..count].iter().map(|m| (m.candidate_id, m)).collect();
        assert_eq!(by_id[&1].match_tier, 1);
        assert_eq!(by_id[&1].was_zoomed, 1);
        assert_eq!(by_id[&1].target_frame, work);
        assert_eq!(by_id[&2].match_tier, 2);
        assert_eq!(by_id[&3].match_tier, 3);
        assert_eq!(by_id[&4].match_tier, 4);
        assert!(!by_id.contains_key(&5));
        assert!(!by_id.contains_key(&6));
        assert!(!by_id.contains_key(&7));
    }

    #[test]
    fn tier3_common_prefix_and_short_title_guard() {
        let work = DmSnapbackRect {
            x: 0.0,
            y: 0.0,
            width: 1280.0,
            height: 760.0,
        };
        // Common prefix >= 6 bytes matches Tier 3; 1-byte titles do not match Tier 3.
        let saved = [
            mk_saved(
                b"chrome.exe",
                b"Report (v1) - Chrome",
                10,
                (0.0, 0.0, 0.5, 0.5),
                0,
            ),
            mk_saved(b"chrome.exe", b"A", 11, (0.0, 0.0, 0.5, 0.5), 0),
            mk_saved(b"chrome.exe", b"Z", 12, (0.0, 0.0, 0.5, 0.5), 0),
        ];
        let cands = [
            mk_live(1, 20, b"C:\\Chrome\\chrome.exe", b"Report (v2) - Chrome", 0),
            mk_live(2, 21, b"chrome.exe", b"AB", 0),
            mk_live(3, 22, b"chrome.exe", b"XY", 0),
        ];
        let mut out = [DmSnapbackMove {
            candidate_index: 0,
            match_tier: 0,
            candidate_id: 0,
            window_handle: 0,
            target_frame: work,
            was_zoomed: 0,
        }; 4];
        let count = unsafe {
            dm_snapback_plan_moves(
                saved.as_ptr(),
                saved.len(),
                cands.as_ptr(),
                cands.len(),
                work,
                0,
                out.as_mut_ptr(),
                out.len(),
            )
        };
        assert_eq!(count, 1);
        assert_eq!(out[0].candidate_id, 1);
        assert_eq!(out[0].match_tier, 3);
    }

    #[test]
    fn empty_action_state_machine_protects_and_confirms() {
        let mut empty_count = 0u32;
        // Offline ignored.
        assert_eq!(
            unsafe { dm_snapback_next_empty_action(0, 0, 0, 1, &mut empty_count) },
            DM_SNAPBACK_ACTION_IGNORE
        );
        // Online non-empty stores and resets counter.
        empty_count = 1;
        assert_eq!(
            unsafe { dm_snapback_next_empty_action(0, 0, 1, 1, &mut empty_count) },
            DM_SNAPBACK_ACTION_STORE_NON_EMPTY
        );
        assert_eq!(empty_count, 0);
        // Pre-destroy empty (allow_empty_clear = 0) never clears.
        assert_eq!(
            unsafe { dm_snapback_next_empty_action(1, 1, 1, 0, &mut empty_count) },
            DM_SNAPBACK_ACTION_IGNORE
        );
        assert_eq!(empty_count, 0);
        // Offline empty never clears.
        assert_eq!(
            unsafe { dm_snapback_next_empty_action(1, 1, 0, 1, &mut empty_count) },
            DM_SNAPBACK_ACTION_IGNORE
        );
        // Empty when no existing snapshot resets counter and ignores.
        empty_count = 1;
        assert_eq!(
            unsafe { dm_snapback_next_empty_action(0, 1, 1, 1, &mut empty_count) },
            DM_SNAPBACK_ACTION_IGNORE
        );
        assert_eq!(empty_count, 0);
        // First online empty waits for confirmation.
        assert_eq!(
            unsafe { dm_snapback_next_empty_action(1, 1, 1, 1, &mut empty_count) },
            DM_SNAPBACK_ACTION_IGNORE
        );
        assert_eq!(empty_count, 1);
        // Second consecutive online empty clears snapshot and resets counter.
        assert_eq!(
            unsafe { dm_snapback_next_empty_action(1, 1, 1, 1, &mut empty_count) },
            DM_SNAPBACK_ACTION_CLEAR_SNAPSHOT
        );
        assert_eq!(empty_count, 0);
        // Null pointer safety on empty with existing snapshot.
        assert_eq!(
            unsafe { dm_snapback_next_empty_action(1, 1, 1, 1, std::ptr::null_mut()) },
            DM_SNAPBACK_ACTION_IGNORE
        );
    }
}
