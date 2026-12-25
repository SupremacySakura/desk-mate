#include "DeskMateMicShm.hpp"

#include <CoreAudio/AudioServerPlugIn.h>
#include <CoreFoundation/CoreFoundation.h>

#include <cassert>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <limits>
#include <string>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

extern "C" void* DeskMateVirtualMicFactory(CFAllocatorRef, CFUUIDRef);

namespace {

constexpr AudioObjectID kObjectID_PlugIn = kAudioObjectPlugInObject;
constexpr AudioObjectID kObjectID_Device = 2;
constexpr AudioObjectID kObjectID_Stream_Input = 3;
constexpr AudioObjectID kObjectID_Volume_Input_Master = 4;
constexpr AudioObjectID kObjectID_Mute_Input_Master = 5;

AudioObjectPropertyAddress make_addr(AudioObjectPropertySelector sel,
                                     AudioObjectPropertyScope scope =
                                         kAudioObjectPropertyScopeGlobal) {
  AudioObjectPropertyAddress addr{};
  addr.mSelector = sel;
  addr.mScope = scope;
  addr.mElement = kAudioObjectPropertyElementMain;
  return addr;
}

AudioStreamBasicDescription make_valid_asbd(UInt32 channels) {
  AudioStreamBasicDescription asbd{};
  asbd.mSampleRate = 48000.0;
  asbd.mFormatID = kAudioFormatLinearPCM;
  asbd.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked;
  asbd.mBytesPerPacket = sizeof(Float32) * channels;
  asbd.mFramesPerPacket = 1U;
  asbd.mBytesPerFrame = sizeof(Float32) * channels;
  asbd.mChannelsPerFrame = channels;
  asbd.mBitsPerChannel = 32U;
  return asbd;
}

void test_shm_non_blocking_lock() {
  char tmpl[] = "/tmp/dm_mic_nb_lock_XXXXXX";
  char* dir_c = ::mkdtemp(tmpl);
  assert(dir_c != nullptr);
  const std::string dir(dir_c);
  const std::string shm_path = dir + "/mic_ring_v2.shm";

  // Tighten dir permissions to 0750 so validate_shm_parent_dir passes.
  assert(::chmod(dir.c_str(), 0750) == 0);

  // Create file first via SharedMicRing.
  {
    deskmate::macos_mic::SharedMicRing init;
    assert(init.open(true, shm_path.c_str()));
  }

  // Hold LOCK_EX from another descriptor to simulate a hostile/wedged user app.
  const int hold_fd = ::open(shm_path.c_str(), O_RDWR | O_NOFOLLOW | O_CLOEXEC);
  assert(hold_fd >= 0);
  assert(::flock(hold_fd, LOCK_EX | LOCK_NB) == 0);

  deskmate::macos_mic::SharedMicRing hal_ring;
  const bool opened = hal_ring.open(false, shm_path.c_str(), std::nullopt, true,
                                    /*non_blocking_lock=*/true);
  assert(!opened);
  assert(hal_ring.last_error() == deskmate::macos_mic::ShmOpenError::LockFailed);
  assert(hal_ring.last_errno() == EWOULDBLOCK ||
         hal_ring.last_errno() == EAGAIN);

  (void)::flock(hold_fd, LOCK_UN);
  ::close(hold_fd);

  // Once unlocked, non-blocking open succeeds.
  assert(hal_ring.open(false, shm_path.c_str(), std::nullopt, true,
                       /*non_blocking_lock=*/true));
  hal_ring.close();

  ::unlink(shm_path.c_str());
  ::rmdir(dir.c_str());
  std::puts("PASS SharedMicRing non-blocking flock rejects contended lock");
}

void test_driver_property_bounds_and_io_guards() {
  auto* raw = DeskMateVirtualMicFactory(nullptr, kAudioServerPlugInTypeUUID);
  assert(raw != nullptr);
  auto driver = static_cast<AudioServerPlugInDriverRef>(raw);
  auto* vtbl = *driver;
  assert(vtbl != nullptr);

  AudioServerPlugInHostInterface dummy_host{};
  assert(vtbl->Initialize(driver, &dummy_host) == kAudioHardwareNoError);

  // 1. Undersized inDataSize checks across scalar/struct properties.
  alignas(16) unsigned char buf[128] = {};
  UInt32 out_size = 0;

  auto check_bad_size = [&](AudioObjectID obj, AudioObjectPropertySelector sel,
                            UInt32 small_size,
                            AudioObjectPropertyScope scope =
                                kAudioObjectPropertyScopeGlobal) {
    const auto addr = make_addr(sel, scope);
    out_size = 999U;
    const OSStatus rc =
        vtbl->GetPropertyData(driver, obj, 0, &addr, 0, nullptr, small_size,
                              &out_size, buf);
    assert(rc == kAudioHardwareBadPropertySizeError);
  };

  check_bad_size(kObjectID_PlugIn, kAudioObjectPropertyBaseClass,
                 sizeof(AudioClassID) - 1);
  check_bad_size(kObjectID_PlugIn, kAudioObjectPropertyOwner,
                 sizeof(AudioObjectID) - 1);
  check_bad_size(kObjectID_PlugIn, kAudioObjectPropertyManufacturer,
                 sizeof(CFStringRef) - 1);
  check_bad_size(kObjectID_PlugIn, kAudioPlugInPropertyTranslateUIDToDevice,
                 sizeof(AudioObjectID) - 1);

  check_bad_size(kObjectID_Device, kAudioDevicePropertyNominalSampleRate,
                 sizeof(Float64) - 1);
  check_bad_size(kObjectID_Device,
                 kAudioDevicePropertyAvailableNominalSampleRates,
                 sizeof(AudioValueRange) - 1);
  check_bad_size(kObjectID_Device,
                 kAudioDevicePropertyPreferredChannelsForStereo,
                 2U * sizeof(UInt32) - 1);
  check_bad_size(kObjectID_Device, kAudioDevicePropertyStreams,
                 sizeof(AudioObjectID) - 1, kAudioObjectPropertyScopeInput);
  check_bad_size(kObjectID_Device, kAudioDevicePropertyLatency,
                 sizeof(UInt32) - 1);

  check_bad_size(kObjectID_Stream_Input, kAudioStreamPropertyVirtualFormat,
                 sizeof(AudioStreamBasicDescription) - 1);
  check_bad_size(kObjectID_Stream_Input, kAudioStreamPropertyPhysicalFormat,
                 sizeof(AudioStreamBasicDescription) - 1);

  check_bad_size(kObjectID_Volume_Input_Master,
                 kAudioLevelControlPropertyScalarValue, sizeof(Float32) - 1);
  check_bad_size(kObjectID_Volume_Input_Master,
                 kAudioLevelControlPropertyDecibelValue, sizeof(Float32) - 1);
  check_bad_size(kObjectID_Volume_Input_Master,
                 kAudioLevelControlPropertyDecibelRange,
                 sizeof(AudioValueRange) - 1);
  check_bad_size(kObjectID_Volume_Input_Master,
                 kAudioLevelControlPropertyConvertScalarToDecibels,
                 sizeof(Float32) - 1);
  check_bad_size(kObjectID_Volume_Input_Master,
                 kAudioLevelControlPropertyConvertDecibelsToScalar,
                 sizeof(Float32) - 1);

  check_bad_size(kObjectID_Mute_Input_Master,
                 kAudioBooleanControlPropertyValue, sizeof(UInt32) - 1);

  // 2. Format validation in SetPropertyData.
  const auto fmt_addr = make_addr(kAudioStreamPropertyVirtualFormat);
  {
    auto bad_rate = make_valid_asbd(2U);
    bad_rate.mSampleRate = 44100.0;
    assert(vtbl->SetPropertyData(driver, kObjectID_Stream_Input, 0, &fmt_addr,
                                 0, nullptr, sizeof(bad_rate), &bad_rate) ==
           kAudioDeviceUnsupportedFormatError);

    auto bad_fmt = make_valid_asbd(2U);
    bad_fmt.mFormatID = kAudioFormatMPEG4AAC;
    assert(vtbl->SetPropertyData(driver, kObjectID_Stream_Input, 0, &fmt_addr,
                                 0, nullptr, sizeof(bad_fmt), &bad_fmt) ==
           kAudioDeviceUnsupportedFormatError);

    auto bad_bits = make_valid_asbd(2U);
    bad_bits.mBitsPerChannel = 16U;
    assert(vtbl->SetPropertyData(driver, kObjectID_Stream_Input, 0, &fmt_addr,
                                 0, nullptr, sizeof(bad_bits), &bad_bits) ==
           kAudioDeviceUnsupportedFormatError);

    auto bad_flags = make_valid_asbd(2U);
    bad_flags.mFormatFlags = kAudioFormatFlagIsSignedInteger;
    assert(vtbl->SetPropertyData(driver, kObjectID_Stream_Input, 0, &fmt_addr,
                                 0, nullptr, sizeof(bad_flags), &bad_flags) ==
           kAudioDeviceUnsupportedFormatError);

    auto bad_ch = make_valid_asbd(3U);
    assert(vtbl->SetPropertyData(driver, kObjectID_Stream_Input, 0, &fmt_addr,
                                 0, nullptr, sizeof(bad_ch), &bad_ch) ==
           kAudioDeviceUnsupportedFormatError);

    auto valid_stereo = make_valid_asbd(2U);
    assert(vtbl->SetPropertyData(driver, kObjectID_Stream_Input, 0, &fmt_addr,
                                 0, nullptr, sizeof(valid_stereo) - 1,
                                 &valid_stereo) ==
           kAudioHardwareBadPropertySizeError);
  }

  // 3. Channel change allowed when IO stopped, rejected while IO running.
  auto stereo = make_valid_asbd(2U);
  auto mono = make_valid_asbd(1U);
  assert(vtbl->SetPropertyData(driver, kObjectID_Stream_Input, 0, &fmt_addr, 0,
                               nullptr, sizeof(stereo), &stereo) ==
         kAudioHardwareNoError);

  assert(vtbl->StartIO(driver, kObjectID_Device, 1U) == kAudioHardwareNoError);
  assert(vtbl->SetPropertyData(driver, kObjectID_Stream_Input, 0, &fmt_addr, 0,
                               nullptr, sizeof(mono), &mono) ==
         kAudioDeviceUnsupportedFormatError);

  // Confirm format remained stereo (2ch) while IO is running.
  AudioStreamBasicDescription current{};
  out_size = 0;
  assert(vtbl->GetPropertyData(driver, kObjectID_Stream_Input, 0, &fmt_addr, 0,
                               nullptr, sizeof(current), &out_size, &current) ==
         kAudioHardwareNoError);
  assert(out_size == sizeof(AudioStreamBasicDescription));
  assert(current.mChannelsPerFrame == 2U);

  // RT DoIOOperation fills silence safely even with no SHM open.
  float io_buf[128] = {};
  for (float& s : io_buf) {
    s = 1.0F;
  }
  AudioServerPlugInIOCycleInfo dummy_cycle{};
  assert(vtbl->DoIOOperation(driver, kObjectID_Device, kObjectID_Stream_Input,
                             1U, kAudioServerPlugInIOOperationReadInput, 64U,
                             &dummy_cycle, io_buf, nullptr) ==
         kAudioHardwareNoError);
  for (float s : io_buf) {
    assert(s == 0.0F);
  }

  assert(vtbl->StopIO(driver, kObjectID_Device, 1U) == kAudioHardwareNoError);
  assert(vtbl->SetPropertyData(driver, kObjectID_Stream_Input, 0, &fmt_addr, 0,
                               nullptr, sizeof(mono), &mono) ==
         kAudioHardwareNoError);

  // 4. Reject undersized / NaN scalar volume & undersized mute.
  const auto vol_addr = make_addr(kAudioLevelControlPropertyScalarValue);
  const float nan_val = std::numeric_limits<float>::quiet_NaN();
  assert(vtbl->SetPropertyData(driver, kObjectID_Volume_Input_Master, 0,
                               &vol_addr, 0, nullptr, sizeof(Float32) - 1,
                               &nan_val) == kAudioHardwareBadPropertySizeError);
  assert(vtbl->SetPropertyData(driver, kObjectID_Volume_Input_Master, 0,
                               &vol_addr, 0, nullptr, sizeof(Float32),
                               &nan_val) == kAudioHardwareIllegalOperationError);

  const auto mute_addr = make_addr(kAudioBooleanControlPropertyValue);
  UInt32 mute_val = 1U;
  assert(vtbl->SetPropertyData(driver, kObjectID_Mute_Input_Master, 0,
                               &mute_addr, 0, nullptr, sizeof(UInt32) - 1,
                               &mute_val) ==
         kAudioHardwareBadPropertySizeError);

  std::puts("PASS DeskMateVirtualMic bounds checks, format validation & IO-running guard");
}

}  // namespace

int main() {
  test_shm_non_blocking_lock();
  test_driver_property_bounds_and_io_guards();
  return 0;
}
