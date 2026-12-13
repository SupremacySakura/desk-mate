#include "DeskMateMicShm.hpp"

#include <CoreAudio/AudioServerPlugIn.h>
#include <CoreFoundation/CoreFoundation.h>
#include <mach/mach_time.h>

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>

namespace {

// Object IDs within our AudioServerPlugIn.
enum : AudioObjectID {
  kObjectID_PlugIn = kAudioObjectPlugInObject,
  kObjectID_Device = 2,
  kObjectID_Stream_Input = 3,
  kObjectID_Volume_Input_Master = 4,
  kObjectID_Mute_Input_Master = 5,
};

constexpr Float64 kSampleRate = 48000.0;
constexpr UInt32 kRingZeroTimeStampPeriod = 512U;
constexpr UInt32 kSafetyOffsetFrames = 64U;
constexpr UInt32 kLatencyFrames = 64U;

struct DriverState {
  std::mutex mutex;
  std::atomic<UInt32> ref_count{1U};
  AudioServerPlugInHostRef host{nullptr};
  UInt32 io_running_count{0U};
  UInt32 channels{1U};  // supports 1ch (default) or 2ch
  Float32 input_volume_scalar{1.0F};
  bool input_muted{false};

  mach_timebase_info_data_t timebase{1, 1};
  Float64 host_ticks_per_frame{1.0};
  UInt64 anchor_host_time{0ULL};
  UInt64 number_time_stamps{0ULL};

  deskmate::macos_mic::SharedMicRing shm;
};

DriverState g_state;

void ensure_timebase_initialized() {
  static std::once_flag once;
  std::call_once(once, [] {
    mach_timebase_info(&g_state.timebase);
    const double ns_per_tick =
        static_cast<double>(g_state.timebase.numer) /
        static_cast<double>(g_state.timebase.denom);
    const double ticks_per_sec = 1'000'000'000.0 / ns_per_tick;
    g_state.host_ticks_per_frame = ticks_per_sec / kSampleRate;
  });
}

AudioStreamBasicDescription make_stream_asbd(UInt32 channels) {
  AudioStreamBasicDescription desc{};
  desc.mSampleRate = kSampleRate;
  desc.mFormatID = kAudioFormatLinearPCM;
  desc.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked;
  desc.mBytesPerPacket = sizeof(Float32) * channels;
  desc.mFramesPerPacket = 1U;
  desc.mBytesPerFrame = sizeof(Float32) * channels;
  desc.mChannelsPerFrame = channels;
  desc.mBitsPerChannel = 32U;
  return desc;
}

AudioStreamRangedDescription make_stream_ranged_desc(UInt32 channels) {
  AudioStreamRangedDescription ranged{};
  ranged.mFormat = make_stream_asbd(channels);
  ranged.mSampleRateRange.mMinimum = kSampleRate;
  ranged.mSampleRateRange.mMaximum = kSampleRate;
  return ranged;
}

HRESULT dm_QueryInterface(void* inDriver, REFIID inUUID, LPVOID* outInterface) {
  if (outInterface == nullptr) {
    return kAudioHardwareIllegalOperationError;
  }
  const CFUUIDRef requested = CFUUIDCreateFromUUIDBytes(nullptr, inUUID);
  const bool match =
      CFEqual(requested, IUnknownUUID) ||
      CFEqual(requested, kAudioServerPlugInDriverInterfaceUUID);
  CFRelease(requested);
  if (match) {
    g_state.ref_count.fetch_add(1U, std::memory_order_relaxed);
    *outInterface = inDriver;
    return kAudioHardwareNoError;
  }
  *outInterface = nullptr;
  return E_NOINTERFACE;
}

ULONG dm_AddRef(void*) {
  return g_state.ref_count.fetch_add(1U, std::memory_order_relaxed) + 1U;
}

ULONG dm_Release(void*) {
  const UInt32 prev = g_state.ref_count.fetch_sub(1U, std::memory_order_acq_rel);
  return prev > 0U ? (prev - 1U) : 0U;
}

OSStatus dm_Initialize(AudioServerPlugInDriverRef,
                       AudioServerPlugInHostRef inHost) {
  ensure_timebase_initialized();
  std::lock_guard lock(g_state.mutex);
  g_state.host = inHost;
  (void)g_state.shm.open(false);
  return kAudioHardwareNoError;
}

OSStatus dm_CreateDevice(AudioServerPlugInDriverRef, CFDictionaryRef,
                         const AudioServerPlugInClientInfo*, AudioObjectID*) {
  return kAudioHardwareUnsupportedOperationError;
}

OSStatus dm_DestroyDevice(AudioServerPlugInDriverRef, AudioObjectID) {
  return kAudioHardwareUnsupportedOperationError;
}

OSStatus dm_AddDeviceClient(AudioServerPlugInDriverRef, AudioObjectID,
                            const AudioServerPlugInClientInfo*) {
  return kAudioHardwareNoError;
}

OSStatus dm_RemoveDeviceClient(AudioServerPlugInDriverRef, AudioObjectID,
                               const AudioServerPlugInClientInfo*) {
  return kAudioHardwareNoError;
}

OSStatus dm_PerformDeviceConfigurationChange(AudioServerPlugInDriverRef,
                                             AudioObjectID, UInt64, void*) {
  return kAudioHardwareNoError;
}

OSStatus dm_AbortDeviceConfigurationChange(AudioServerPlugInDriverRef,
                                           AudioObjectID, UInt64, void*) {
  return kAudioHardwareNoError;
}

Boolean dm_HasProperty(AudioServerPlugInDriverRef, AudioObjectID inObjectID,
                       pid_t, const AudioObjectPropertyAddress* inAddress) {
  if (inAddress == nullptr) {
    return false;
  }
  const AudioObjectPropertySelector sel = inAddress->mSelector;
  const AudioObjectPropertyScope scope = inAddress->mScope;

  if (inObjectID == kObjectID_PlugIn) {
    switch (sel) {
      case kAudioObjectPropertyBaseClass:
      case kAudioObjectPropertyClass:
      case kAudioObjectPropertyOwner:
      case kAudioObjectPropertyManufacturer:
      case kAudioObjectPropertyOwnedObjects:
      case kAudioPlugInPropertyDeviceList:
      case kAudioPlugInPropertyTranslateUIDToDevice:
      case kAudioPlugInPropertyResourceBundle:
        return true;
      default:
        return false;
    }
  }

  if (inObjectID == kObjectID_Device) {
    switch (sel) {
      case kAudioObjectPropertyBaseClass:
      case kAudioObjectPropertyClass:
      case kAudioObjectPropertyOwner:
      case kAudioObjectPropertyName:
      case kAudioObjectPropertyManufacturer:
      case kAudioObjectPropertyOwnedObjects:
      case kAudioDevicePropertyDeviceUID:
      case kAudioDevicePropertyModelUID:
      case kAudioDevicePropertyTransportType:
      case kAudioDevicePropertyRelatedDevices:
      case kAudioDevicePropertyClockDomain:
      case kAudioDevicePropertyDeviceIsAlive:
      case kAudioDevicePropertyDeviceIsRunning:
      case kAudioDevicePropertyDeviceCanBeDefaultDevice:
      case kAudioDevicePropertyDeviceCanBeDefaultSystemDevice:
      case kAudioDevicePropertyLatency:
      case kAudioDevicePropertyStreams:
      case kAudioObjectPropertyControlList:
      case kAudioDevicePropertySafetyOffset:
      case kAudioDevicePropertyNominalSampleRate:
      case kAudioDevicePropertyAvailableNominalSampleRates:
      case kAudioDevicePropertyIsHidden:
      case kAudioDevicePropertyZeroTimeStampPeriod:
      case kAudioDevicePropertyPreferredChannelsForStereo:
        return true;
      default:
        return false;
    }
  }

  if (inObjectID == kObjectID_Stream_Input) {
    switch (sel) {
      case kAudioObjectPropertyBaseClass:
      case kAudioObjectPropertyClass:
      case kAudioObjectPropertyOwner:
      case kAudioStreamPropertyIsActive:
      case kAudioStreamPropertyDirection:
      case kAudioStreamPropertyTerminalType:
      case kAudioStreamPropertyStartingChannel:
      case kAudioStreamPropertyLatency:
      case kAudioStreamPropertyVirtualFormat:
      case kAudioStreamPropertyPhysicalFormat:
      case kAudioStreamPropertyAvailableVirtualFormats:
      case kAudioStreamPropertyAvailablePhysicalFormats:
        return true;
      default:
        return false;
    }
  }

  if (inObjectID == kObjectID_Volume_Input_Master) {
    switch (sel) {
      case kAudioObjectPropertyBaseClass:
      case kAudioObjectPropertyClass:
      case kAudioObjectPropertyOwner:
      case kAudioControlPropertyScope:
      case kAudioControlPropertyElement:
      case kAudioLevelControlPropertyScalarValue:
      case kAudioLevelControlPropertyDecibelValue:
      case kAudioLevelControlPropertyDecibelRange:
      case kAudioLevelControlPropertyConvertScalarToDecibels:
      case kAudioLevelControlPropertyConvertDecibelsToScalar:
        return true;
      default:
        return false;
    }
  }

  if (inObjectID == kObjectID_Mute_Input_Master) {
    switch (sel) {
      case kAudioObjectPropertyBaseClass:
      case kAudioObjectPropertyClass:
      case kAudioObjectPropertyOwner:
      case kAudioControlPropertyScope:
      case kAudioControlPropertyElement:
      case kAudioBooleanControlPropertyValue:
        return true;
      default:
        return false;
    }
  }
  (void)scope;
  return false;
}

OSStatus dm_IsPropertySettable(AudioServerPlugInDriverRef,
                               AudioObjectID inObjectID, pid_t,
                               const AudioObjectPropertyAddress* inAddress,
                               Boolean* outIsSettable) {
  if (inAddress == nullptr || outIsSettable == nullptr) {
    return kAudioHardwareIllegalOperationError;
  }
  *outIsSettable = false;
  if (inObjectID == kObjectID_Stream_Input &&
      (inAddress->mSelector == kAudioStreamPropertyVirtualFormat ||
       inAddress->mSelector == kAudioStreamPropertyPhysicalFormat)) {
    *outIsSettable = true;
  } else if (inObjectID == kObjectID_Volume_Input_Master &&
             (inAddress->mSelector == kAudioLevelControlPropertyScalarValue ||
              inAddress->mSelector == kAudioLevelControlPropertyDecibelValue)) {
    *outIsSettable = true;
  } else if (inObjectID == kObjectID_Mute_Input_Master &&
             inAddress->mSelector == kAudioBooleanControlPropertyValue) {
    *outIsSettable = true;
  }
  return kAudioHardwareNoError;
}

OSStatus dm_GetPropertyDataSize(AudioServerPlugInDriverRef,
                                AudioObjectID inObjectID, pid_t,
                                const AudioObjectPropertyAddress* inAddress,
                                UInt32, const void*, UInt32* outDataSize) {
  if (inAddress == nullptr || outDataSize == nullptr) {
    return kAudioHardwareIllegalOperationError;
  }
  const AudioObjectPropertySelector sel = inAddress->mSelector;
  const AudioObjectPropertyScope scope = inAddress->mScope;

  if (inObjectID == kObjectID_PlugIn) {
    switch (sel) {
      case kAudioObjectPropertyBaseClass:
      case kAudioObjectPropertyClass:
        *outDataSize = sizeof(AudioClassID);
        return kAudioHardwareNoError;
      case kAudioObjectPropertyOwner:
      case kAudioPlugInPropertyTranslateUIDToDevice:
        *outDataSize = sizeof(AudioObjectID);
        return kAudioHardwareNoError;
      case kAudioObjectPropertyManufacturer:
      case kAudioPlugInPropertyResourceBundle:
        *outDataSize = sizeof(CFStringRef);
        return kAudioHardwareNoError;
      case kAudioObjectPropertyOwnedObjects:
      case kAudioPlugInPropertyDeviceList:
        *outDataSize = sizeof(AudioObjectID);
        return kAudioHardwareNoError;
      default:
        return kAudioHardwareUnknownPropertyError;
    }
  }

  if (inObjectID == kObjectID_Device) {
    switch (sel) {
      case kAudioObjectPropertyBaseClass:
      case kAudioObjectPropertyClass:
        *outDataSize = sizeof(AudioClassID);
        return kAudioHardwareNoError;
      case kAudioObjectPropertyOwner:
      case kAudioDevicePropertyRelatedDevices:
        *outDataSize = sizeof(AudioObjectID);
        return kAudioHardwareNoError;
      case kAudioObjectPropertyName:
      case kAudioObjectPropertyManufacturer:
      case kAudioDevicePropertyDeviceUID:
      case kAudioDevicePropertyModelUID:
        *outDataSize = sizeof(CFStringRef);
        return kAudioHardwareNoError;
      case kAudioObjectPropertyOwnedObjects:
        if (scope == kAudioObjectPropertyScopeInput ||
            scope == kAudioObjectPropertyScopeGlobal) {
          *outDataSize = 3U * sizeof(AudioObjectID);
        } else {
          *outDataSize = 0U;
        }
        return kAudioHardwareNoError;
      case kAudioDevicePropertyStreams:
        if (scope == kAudioObjectPropertyScopeInput ||
            scope == kAudioObjectPropertyScopeGlobal) {
          *outDataSize = sizeof(AudioObjectID);
        } else {
          *outDataSize = 0U;
        }
        return kAudioHardwareNoError;
      case kAudioObjectPropertyControlList:
        if (scope == kAudioObjectPropertyScopeInput ||
            scope == kAudioObjectPropertyScopeGlobal) {
          *outDataSize = 2U * sizeof(AudioObjectID);
        } else {
          *outDataSize = 0U;
        }
        return kAudioHardwareNoError;
      case kAudioDevicePropertyTransportType:
      case kAudioDevicePropertyClockDomain:
      case kAudioDevicePropertyDeviceIsAlive:
      case kAudioDevicePropertyDeviceIsRunning:
      case kAudioDevicePropertyDeviceCanBeDefaultDevice:
      case kAudioDevicePropertyDeviceCanBeDefaultSystemDevice:
      case kAudioDevicePropertyLatency:
      case kAudioDevicePropertySafetyOffset:
      case kAudioDevicePropertyIsHidden:
      case kAudioDevicePropertyZeroTimeStampPeriod:
        *outDataSize = sizeof(UInt32);
        return kAudioHardwareNoError;
      case kAudioDevicePropertyNominalSampleRate:
        *outDataSize = sizeof(Float64);
        return kAudioHardwareNoError;
      case kAudioDevicePropertyAvailableNominalSampleRates:
        *outDataSize = sizeof(AudioValueRange);
        return kAudioHardwareNoError;
      case kAudioDevicePropertyPreferredChannelsForStereo:
        *outDataSize = 2U * sizeof(UInt32);
        return kAudioHardwareNoError;
      default:
        return kAudioHardwareUnknownPropertyError;
    }
  }

  if (inObjectID == kObjectID_Stream_Input) {
    switch (sel) {
      case kAudioObjectPropertyBaseClass:
      case kAudioObjectPropertyClass:
        *outDataSize = sizeof(AudioClassID);
        return kAudioHardwareNoError;
      case kAudioObjectPropertyOwner:
        *outDataSize = sizeof(AudioObjectID);
        return kAudioHardwareNoError;
      case kAudioStreamPropertyIsActive:
      case kAudioStreamPropertyDirection:
      case kAudioStreamPropertyTerminalType:
      case kAudioStreamPropertyStartingChannel:
      case kAudioStreamPropertyLatency:
        *outDataSize = sizeof(UInt32);
        return kAudioHardwareNoError;
      case kAudioStreamPropertyVirtualFormat:
      case kAudioStreamPropertyPhysicalFormat:
        *outDataSize = sizeof(AudioStreamBasicDescription);
        return kAudioHardwareNoError;
      case kAudioStreamPropertyAvailableVirtualFormats:
      case kAudioStreamPropertyAvailablePhysicalFormats:
        *outDataSize = 2U * sizeof(AudioStreamRangedDescription);
        return kAudioHardwareNoError;
      default:
        return kAudioHardwareUnknownPropertyError;
    }
  }

  if (inObjectID == kObjectID_Volume_Input_Master) {
    switch (sel) {
      case kAudioObjectPropertyBaseClass:
      case kAudioObjectPropertyClass:
        *outDataSize = sizeof(AudioClassID);
        return kAudioHardwareNoError;
      case kAudioObjectPropertyOwner:
        *outDataSize = sizeof(AudioObjectID);
        return kAudioHardwareNoError;
      case kAudioControlPropertyScope:
      case kAudioControlPropertyElement:
        *outDataSize = sizeof(UInt32);
        return kAudioHardwareNoError;
      case kAudioLevelControlPropertyScalarValue:
      case kAudioLevelControlPropertyDecibelValue:
      case kAudioLevelControlPropertyConvertScalarToDecibels:
      case kAudioLevelControlPropertyConvertDecibelsToScalar:
        *outDataSize = sizeof(Float32);
        return kAudioHardwareNoError;
      case kAudioLevelControlPropertyDecibelRange:
        *outDataSize = sizeof(AudioValueRange);
        return kAudioHardwareNoError;
      default:
        return kAudioHardwareUnknownPropertyError;
    }
  }

  if (inObjectID == kObjectID_Mute_Input_Master) {
    switch (sel) {
      case kAudioObjectPropertyBaseClass:
      case kAudioObjectPropertyClass:
        *outDataSize = sizeof(AudioClassID);
        return kAudioHardwareNoError;
      case kAudioObjectPropertyOwner:
        *outDataSize = sizeof(AudioObjectID);
        return kAudioHardwareNoError;
      case kAudioControlPropertyScope:
      case kAudioControlPropertyElement:
      case kAudioBooleanControlPropertyValue:
        *outDataSize = sizeof(UInt32);
        return kAudioHardwareNoError;
      default:
        return kAudioHardwareUnknownPropertyError;
    }
  }

  return kAudioHardwareBadObjectError;
}

OSStatus dm_GetPropertyData(AudioServerPlugInDriverRef,
                            AudioObjectID inObjectID, pid_t,
                            const AudioObjectPropertyAddress* inAddress,
                            UInt32 inQualifierDataSize,
                            const void* inQualifierData, UInt32 inDataSize,
                            UInt32* outDataSize, void* outData) {
  if (inAddress == nullptr || outDataSize == nullptr || outData == nullptr) {
    return kAudioHardwareIllegalOperationError;
  }
  const AudioObjectPropertySelector sel = inAddress->mSelector;
  const AudioObjectPropertyScope scope = inAddress->mScope;

  if (inObjectID == kObjectID_PlugIn) {
    switch (sel) {
      case kAudioObjectPropertyBaseClass:
        *static_cast<AudioClassID*>(outData) = kAudioObjectClassID;
        *outDataSize = sizeof(AudioClassID);
        return kAudioHardwareNoError;
      case kAudioObjectPropertyClass:
        *static_cast<AudioClassID*>(outData) = kAudioPlugInClassID;
        *outDataSize = sizeof(AudioClassID);
        return kAudioHardwareNoError;
      case kAudioObjectPropertyOwner:
        *static_cast<AudioObjectID*>(outData) = kAudioObjectUnknown;
        *outDataSize = sizeof(AudioObjectID);
        return kAudioHardwareNoError;
      case kAudioObjectPropertyManufacturer:
        *static_cast<CFStringRef*>(outData) = CFSTR("DeskMate");
        *outDataSize = sizeof(CFStringRef);
        return kAudioHardwareNoError;
      case kAudioObjectPropertyOwnedObjects:
      case kAudioPlugInPropertyDeviceList:
        *static_cast<AudioObjectID*>(outData) = kObjectID_Device;
        *outDataSize = sizeof(AudioObjectID);
        return kAudioHardwareNoError;
      case kAudioPlugInPropertyTranslateUIDToDevice: {
        AudioObjectID result = kAudioObjectUnknown;
        if (inQualifierDataSize >= sizeof(CFStringRef) &&
            inQualifierData != nullptr) {
          const CFStringRef uid = *static_cast<const CFStringRef*>(inQualifierData);
          if (uid != nullptr &&
              CFStringCompare(uid, CFSTR("dev.deskmate.virtualmic.device"), 0) ==
                  kCFCompareEqualTo) {
            result = kObjectID_Device;
          }
        }
        *static_cast<AudioObjectID*>(outData) = result;
        *outDataSize = sizeof(AudioObjectID);
        return kAudioHardwareNoError;
      }
      case kAudioPlugInPropertyResourceBundle:
        *static_cast<CFStringRef*>(outData) = CFSTR("");
        *outDataSize = sizeof(CFStringRef);
        return kAudioHardwareNoError;
      default:
        return kAudioHardwareUnknownPropertyError;
    }
  }

  if (inObjectID == kObjectID_Device) {
    switch (sel) {
      case kAudioObjectPropertyBaseClass:
        *static_cast<AudioClassID*>(outData) = kAudioObjectClassID;
        *outDataSize = sizeof(AudioClassID);
        return kAudioHardwareNoError;
      case kAudioObjectPropertyClass:
        *static_cast<AudioClassID*>(outData) = kAudioDeviceClassID;
        *outDataSize = sizeof(AudioClassID);
        return kAudioHardwareNoError;
      case kAudioObjectPropertyOwner:
        *static_cast<AudioObjectID*>(outData) = kObjectID_PlugIn;
        *outDataSize = sizeof(AudioObjectID);
        return kAudioHardwareNoError;
      case kAudioObjectPropertyName:
        *static_cast<CFStringRef*>(outData) =
            CFSTR("桌伴副屏麦克风 (DeskMate Mic)");
        *outDataSize = sizeof(CFStringRef);
        return kAudioHardwareNoError;
      case kAudioObjectPropertyManufacturer:
        *static_cast<CFStringRef*>(outData) = CFSTR("DeskMate");
        *outDataSize = sizeof(CFStringRef);
        return kAudioHardwareNoError;
      case kAudioDevicePropertyDeviceUID:
        *static_cast<CFStringRef*>(outData) =
            CFSTR("dev.deskmate.virtualmic.device");
        *outDataSize = sizeof(CFStringRef);
        return kAudioHardwareNoError;
      case kAudioDevicePropertyModelUID:
        *static_cast<CFStringRef*>(outData) =
            CFSTR("dev.deskmate.virtualmic.model");
        *outDataSize = sizeof(CFStringRef);
        return kAudioHardwareNoError;
      case kAudioDevicePropertyTransportType:
        *static_cast<UInt32*>(outData) = kAudioDeviceTransportTypeUSB;
        *outDataSize = sizeof(UInt32);
        return kAudioHardwareNoError;
      case kAudioDevicePropertyRelatedDevices:
        *static_cast<AudioObjectID*>(outData) = kObjectID_Device;
        *outDataSize = sizeof(AudioObjectID);
        return kAudioHardwareNoError;
      case kAudioDevicePropertyClockDomain:
        *static_cast<UInt32*>(outData) = 0U;
        *outDataSize = sizeof(UInt32);
        return kAudioHardwareNoError;
      case kAudioDevicePropertyDeviceIsAlive:
        *static_cast<UInt32*>(outData) = 1U;
        *outDataSize = sizeof(UInt32);
        return kAudioHardwareNoError;
      case kAudioDevicePropertyDeviceIsRunning: {
        std::lock_guard lock(g_state.mutex);
        *static_cast<UInt32*>(outData) = g_state.io_running_count > 0U ? 1U : 0U;
        *outDataSize = sizeof(UInt32);
        return kAudioHardwareNoError;
      }
      case kAudioDevicePropertyDeviceCanBeDefaultDevice:
      case kAudioDevicePropertyDeviceCanBeDefaultSystemDevice:
        *static_cast<UInt32*>(outData) =
            (scope == kAudioObjectPropertyScopeInput) ? 1U : 0U;
        *outDataSize = sizeof(UInt32);
        return kAudioHardwareNoError;
      case kAudioDevicePropertyLatency:
        *static_cast<UInt32*>(outData) = kLatencyFrames;
        *outDataSize = sizeof(UInt32);
        return kAudioHardwareNoError;
      case kAudioDevicePropertySafetyOffset:
        *static_cast<UInt32*>(outData) = kSafetyOffsetFrames;
        *outDataSize = sizeof(UInt32);
        return kAudioHardwareNoError;
      case kAudioDevicePropertyIsHidden:
        *static_cast<UInt32*>(outData) = 0U;
        *outDataSize = sizeof(UInt32);
        return kAudioHardwareNoError;
      case kAudioDevicePropertyZeroTimeStampPeriod:
        *static_cast<UInt32*>(outData) = kRingZeroTimeStampPeriod;
        *outDataSize = sizeof(UInt32);
        return kAudioHardwareNoError;
      case kAudioDevicePropertyNominalSampleRate:
        *static_cast<Float64*>(outData) = kSampleRate;
        *outDataSize = sizeof(Float64);
        return kAudioHardwareNoError;
      case kAudioDevicePropertyAvailableNominalSampleRates: {
        auto* range = static_cast<AudioValueRange*>(outData);
        range->mMinimum = kSampleRate;
        range->mMaximum = kSampleRate;
        *outDataSize = sizeof(AudioValueRange);
        return kAudioHardwareNoError;
      }
      case kAudioObjectPropertyOwnedObjects: {
        if (scope == kAudioObjectPropertyScopeInput ||
            scope == kAudioObjectPropertyScopeGlobal) {
          const UInt32 count =
              std::min<UInt32>(3U, inDataSize / sizeof(AudioObjectID));
          const AudioObjectID ids[3] = {kObjectID_Stream_Input,
                                        kObjectID_Volume_Input_Master,
                                        kObjectID_Mute_Input_Master};
          std::memcpy(outData, ids, count * sizeof(AudioObjectID));
          *outDataSize = count * sizeof(AudioObjectID);
        } else {
          *outDataSize = 0U;
        }
        return kAudioHardwareNoError;
      }
      case kAudioDevicePropertyStreams: {
        if (scope == kAudioObjectPropertyScopeInput ||
            scope == kAudioObjectPropertyScopeGlobal) {
          *static_cast<AudioObjectID*>(outData) = kObjectID_Stream_Input;
          *outDataSize = sizeof(AudioObjectID);
        } else {
          *outDataSize = 0U;
        }
        return kAudioHardwareNoError;
      }
      case kAudioObjectPropertyControlList: {
        if (scope == kAudioObjectPropertyScopeInput ||
            scope == kAudioObjectPropertyScopeGlobal) {
          const UInt32 count =
              std::min<UInt32>(2U, inDataSize / sizeof(AudioObjectID));
          const AudioObjectID ids[2] = {kObjectID_Volume_Input_Master,
                                        kObjectID_Mute_Input_Master};
          std::memcpy(outData, ids, count * sizeof(AudioObjectID));
          *outDataSize = count * sizeof(AudioObjectID);
        } else {
          *outDataSize = 0U;
        }
        return kAudioHardwareNoError;
      }
      case kAudioDevicePropertyPreferredChannelsForStereo: {
        auto* ch = static_cast<UInt32*>(outData);
        ch[0] = 1U;
        ch[1] = 2U;
        *outDataSize = 2U * sizeof(UInt32);
        return kAudioHardwareNoError;
      }
      default:
        return kAudioHardwareUnknownPropertyError;
    }
  }

  if (inObjectID == kObjectID_Stream_Input) {
    switch (sel) {
      case kAudioObjectPropertyBaseClass:
        *static_cast<AudioClassID*>(outData) = kAudioObjectClassID;
        *outDataSize = sizeof(AudioClassID);
        return kAudioHardwareNoError;
      case kAudioObjectPropertyClass:
        *static_cast<AudioClassID*>(outData) = kAudioStreamClassID;
        *outDataSize = sizeof(AudioClassID);
        return kAudioHardwareNoError;
      case kAudioObjectPropertyOwner:
        *static_cast<AudioObjectID*>(outData) = kObjectID_Device;
        *outDataSize = sizeof(AudioObjectID);
        return kAudioHardwareNoError;
      case kAudioStreamPropertyIsActive:
        *static_cast<UInt32*>(outData) = 1U;
        *outDataSize = sizeof(UInt32);
        return kAudioHardwareNoError;
      case kAudioStreamPropertyDirection:
        // 1 = input, 0 = output
        *static_cast<UInt32*>(outData) = 1U;
        *outDataSize = sizeof(UInt32);
        return kAudioHardwareNoError;
      case kAudioStreamPropertyTerminalType:
        *static_cast<UInt32*>(outData) = kAudioStreamTerminalTypeMicrophone;
        *outDataSize = sizeof(UInt32);
        return kAudioHardwareNoError;
      case kAudioStreamPropertyStartingChannel:
        *static_cast<UInt32*>(outData) = 1U;
        *outDataSize = sizeof(UInt32);
        return kAudioHardwareNoError;
      case kAudioStreamPropertyLatency:
        *static_cast<UInt32*>(outData) = kLatencyFrames;
        *outDataSize = sizeof(UInt32);
        return kAudioHardwareNoError;
      case kAudioStreamPropertyVirtualFormat:
      case kAudioStreamPropertyPhysicalFormat: {
        std::lock_guard lock(g_state.mutex);
        *static_cast<AudioStreamBasicDescription*>(outData) =
            make_stream_asbd(g_state.channels);
        *outDataSize = sizeof(AudioStreamBasicDescription);
        return kAudioHardwareNoError;
      }
      case kAudioStreamPropertyAvailableVirtualFormats:
      case kAudioStreamPropertyAvailablePhysicalFormats: {
        auto* list = static_cast<AudioStreamRangedDescription*>(outData);
        const UInt32 count =
            std::min<UInt32>(2U, inDataSize / sizeof(AudioStreamRangedDescription));
        if (count >= 1U) {
          list[0] = make_stream_ranged_desc(1U);
        }
        if (count >= 2U) {
          list[1] = make_stream_ranged_desc(2U);
        }
        *outDataSize = count * sizeof(AudioStreamRangedDescription);
        return kAudioHardwareNoError;
      }
      default:
        return kAudioHardwareUnknownPropertyError;
    }
  }

  if (inObjectID == kObjectID_Volume_Input_Master) {
    switch (sel) {
      case kAudioObjectPropertyBaseClass:
        *static_cast<AudioClassID*>(outData) = kAudioLevelControlClassID;
        *outDataSize = sizeof(AudioClassID);
        return kAudioHardwareNoError;
      case kAudioObjectPropertyClass:
        *static_cast<AudioClassID*>(outData) = kAudioVolumeControlClassID;
        *outDataSize = sizeof(AudioClassID);
        return kAudioHardwareNoError;
      case kAudioObjectPropertyOwner:
        *static_cast<AudioObjectID*>(outData) = kObjectID_Device;
        *outDataSize = sizeof(AudioObjectID);
        return kAudioHardwareNoError;
      case kAudioControlPropertyScope:
        *static_cast<AudioObjectPropertyScope*>(outData) =
            kAudioObjectPropertyScopeInput;
        *outDataSize = sizeof(UInt32);
        return kAudioHardwareNoError;
      case kAudioControlPropertyElement:
        *static_cast<AudioObjectPropertyElement*>(outData) =
            kAudioObjectPropertyElementMain;
        *outDataSize = sizeof(UInt32);
        return kAudioHardwareNoError;
      case kAudioLevelControlPropertyScalarValue: {
        std::lock_guard lock(g_state.mutex);
        *static_cast<Float32*>(outData) = g_state.input_volume_scalar;
        *outDataSize = sizeof(Float32);
        return kAudioHardwareNoError;
      }
      case kAudioLevelControlPropertyDecibelValue: {
        std::lock_guard lock(g_state.mutex);
        const Float32 s = g_state.input_volume_scalar;
        *static_cast<Float32*>(outData) =
            (s <= 0.0001F) ? -96.0F : (20.0F * std::log10(s));
        *outDataSize = sizeof(Float32);
        return kAudioHardwareNoError;
      }
      case kAudioLevelControlPropertyDecibelRange: {
        auto* range = static_cast<AudioValueRange*>(outData);
        range->mMinimum = -96.0;
        range->mMaximum = 0.0;
        *outDataSize = sizeof(AudioValueRange);
        return kAudioHardwareNoError;
      }
      case kAudioLevelControlPropertyConvertScalarToDecibels: {
        const Float32 s = *static_cast<const Float32*>(outData);
        *static_cast<Float32*>(outData) =
            (s <= 0.0001F) ? -96.0F : (20.0F * std::log10(s));
        *outDataSize = sizeof(Float32);
        return kAudioHardwareNoError;
      }
      case kAudioLevelControlPropertyConvertDecibelsToScalar: {
        const Float32 db = *static_cast<const Float32*>(outData);
        *static_cast<Float32*>(outData) =
            (db <= -96.0F) ? 0.0F : std::pow(10.0F, db / 20.0F);
        *outDataSize = sizeof(Float32);
        return kAudioHardwareNoError;
      }
      default:
        return kAudioHardwareUnknownPropertyError;
    }
  }

  if (inObjectID == kObjectID_Mute_Input_Master) {
    switch (sel) {
      case kAudioObjectPropertyBaseClass:
        *static_cast<AudioClassID*>(outData) = kAudioBooleanControlClassID;
        *outDataSize = sizeof(AudioClassID);
        return kAudioHardwareNoError;
      case kAudioObjectPropertyClass:
        *static_cast<AudioClassID*>(outData) = kAudioMuteControlClassID;
        *outDataSize = sizeof(AudioClassID);
        return kAudioHardwareNoError;
      case kAudioObjectPropertyOwner:
        *static_cast<AudioObjectID*>(outData) = kObjectID_Device;
        *outDataSize = sizeof(AudioObjectID);
        return kAudioHardwareNoError;
      case kAudioControlPropertyScope:
        *static_cast<AudioObjectPropertyScope*>(outData) =
            kAudioObjectPropertyScopeInput;
        *outDataSize = sizeof(UInt32);
        return kAudioHardwareNoError;
      case kAudioControlPropertyElement:
        *static_cast<AudioObjectPropertyElement*>(outData) =
            kAudioObjectPropertyElementMain;
        *outDataSize = sizeof(UInt32);
        return kAudioHardwareNoError;
      case kAudioBooleanControlPropertyValue: {
        std::lock_guard lock(g_state.mutex);
        *static_cast<UInt32*>(outData) = g_state.input_muted ? 1U : 0U;
        *outDataSize = sizeof(UInt32);
        return kAudioHardwareNoError;
      }
      default:
        return kAudioHardwareUnknownPropertyError;
    }
  }

  return kAudioHardwareBadObjectError;
}

OSStatus dm_SetPropertyData(AudioServerPlugInDriverRef,
                            AudioObjectID inObjectID, pid_t,
                            const AudioObjectPropertyAddress* inAddress, UInt32,
                            const void*, UInt32 inDataSize,
                            const void* inData) {
  if (inAddress == nullptr || inData == nullptr) {
    return kAudioHardwareIllegalOperationError;
  }
  if (inObjectID == kObjectID_Stream_Input &&
      (inAddress->mSelector == kAudioStreamPropertyVirtualFormat ||
       inAddress->mSelector == kAudioStreamPropertyPhysicalFormat) &&
      inDataSize >= sizeof(AudioStreamBasicDescription)) {
    const auto* asbd = static_cast<const AudioStreamBasicDescription*>(inData);
    if (asbd->mChannelsPerFrame == 1U || asbd->mChannelsPerFrame == 2U) {
      std::lock_guard lock(g_state.mutex);
      g_state.channels = asbd->mChannelsPerFrame;
      return kAudioHardwareNoError;
    }
    return kAudioDeviceUnsupportedFormatError;
  }
  if (inObjectID == kObjectID_Volume_Input_Master &&
      inDataSize >= sizeof(Float32)) {
    std::lock_guard lock(g_state.mutex);
    if (inAddress->mSelector == kAudioLevelControlPropertyScalarValue) {
      g_state.input_volume_scalar =
          std::clamp(*static_cast<const Float32*>(inData), 0.0F, 1.0F);
      return kAudioHardwareNoError;
    }
    if (inAddress->mSelector == kAudioLevelControlPropertyDecibelValue) {
      const Float32 db = *static_cast<const Float32*>(inData);
      g_state.input_volume_scalar =
          (db <= -96.0F) ? 0.0F : std::clamp(std::pow(10.0F, db / 20.0F), 0.0F, 1.0F);
      return kAudioHardwareNoError;
    }
  }
  if (inObjectID == kObjectID_Mute_Input_Master &&
      inAddress->mSelector == kAudioBooleanControlPropertyValue &&
      inDataSize >= sizeof(UInt32)) {
    std::lock_guard lock(g_state.mutex);
    g_state.input_muted = (*static_cast<const UInt32*>(inData) != 0U);
    return kAudioHardwareNoError;
  }
  return kAudioHardwareUnsupportedOperationError;
}

OSStatus dm_StartIO(AudioServerPlugInDriverRef, AudioObjectID inDeviceObjectID,
                    UInt32) {
  if (inDeviceObjectID != kObjectID_Device) {
    return kAudioHardwareBadObjectError;
  }
  ensure_timebase_initialized();
  std::lock_guard lock(g_state.mutex);
  if (g_state.io_running_count == 0U) {
    (void)g_state.shm.open(false);
    g_state.anchor_host_time = mach_absolute_time();
    g_state.number_time_stamps = 0ULL;
  }
  ++g_state.io_running_count;
  return kAudioHardwareNoError;
}

OSStatus dm_StopIO(AudioServerPlugInDriverRef, AudioObjectID inDeviceObjectID,
                   UInt32) {
  if (inDeviceObjectID != kObjectID_Device) {
    return kAudioHardwareBadObjectError;
  }
  std::lock_guard lock(g_state.mutex);
  if (g_state.io_running_count > 0U) {
    --g_state.io_running_count;
  }
  return kAudioHardwareNoError;
}

OSStatus dm_GetZeroTimeStamp(AudioServerPlugInDriverRef,
                             AudioObjectID inDeviceObjectID, UInt32,
                             Float64* outSampleTime, UInt64* outHostTime,
                             UInt64* outSeed) {
  if (inDeviceObjectID != kObjectID_Device || outSampleTime == nullptr ||
      outHostTime == nullptr || outSeed == nullptr) {
    return kAudioHardwareIllegalOperationError;
  }
  ensure_timebase_initialized();
  const UInt64 now = mach_absolute_time();
  const Float64 ticks_per_cycle =
      g_state.host_ticks_per_frame * static_cast<Float64>(kRingZeroTimeStampPeriod);
  UInt64 anchor = g_state.anchor_host_time;
  if (anchor == 0ULL || now < anchor) {
    anchor = now;
    g_state.anchor_host_time = anchor;
  }
  const UInt64 cycles = static_cast<UInt64>(
      static_cast<Float64>(now - anchor) / ticks_per_cycle);
  *outSampleTime = static_cast<Float64>(cycles * kRingZeroTimeStampPeriod);
  *outHostTime = anchor + static_cast<UInt64>(
                              static_cast<Float64>(cycles) * ticks_per_cycle);
  *outSeed = 1ULL;
  return kAudioHardwareNoError;
}

OSStatus dm_WillDoIOOperation(AudioServerPlugInDriverRef,
                              AudioObjectID inDeviceObjectID, UInt32,
                              UInt32 inOperationID, Boolean* outWillDo,
                              Boolean* outWillDoInPlace) {
  if (inDeviceObjectID != kObjectID_Device || outWillDo == nullptr ||
      outWillDoInPlace == nullptr) {
    return kAudioHardwareIllegalOperationError;
  }
  const bool will_do = (inOperationID == kAudioServerPlugInIOOperationReadInput);
  *outWillDo = will_do;
  *outWillDoInPlace = true;
  return kAudioHardwareNoError;
}

OSStatus dm_BeginIOOperation(AudioServerPlugInDriverRef, AudioObjectID, UInt32,
                             UInt32, UInt32,
                             const AudioServerPlugInIOCycleInfo*) {
  return kAudioHardwareNoError;
}

OSStatus dm_DoIOOperation(AudioServerPlugInDriverRef,
                          AudioObjectID inDeviceObjectID, AudioObjectID, UInt32,
                          UInt32 inOperationID, UInt32 inIOBufferFrameSize,
                          const AudioServerPlugInIOCycleInfo*,
                          void* ioMainBuffer, void*) {
  if (inDeviceObjectID != kObjectID_Device || ioMainBuffer == nullptr) {
    return kAudioHardwareNoError;
  }
  if (inOperationID != kAudioServerPlugInIOOperationReadInput) {
    return kAudioHardwareNoError;
  }
  const UInt32 ch = g_state.channels;
  const bool muted = g_state.input_muted;
  const Float32 gain = g_state.input_volume_scalar;
  auto* out = static_cast<Float32*>(ioMainBuffer);
  if (muted || gain <= 0.0001F) {
    std::memset(out, 0,
                static_cast<std::size_t>(inIOBufferFrameSize) * ch *
                    sizeof(Float32));
    return kAudioHardwareNoError;
  }
  if (!g_state.shm.is_open()) {
    (void)g_state.shm.open(false);
  }
  g_state.shm.read_float_frames(out, inIOBufferFrameSize, ch);
  if (gain < 0.999F) {
    const std::size_t n = static_cast<std::size_t>(inIOBufferFrameSize) * ch;
    for (std::size_t i = 0; i < n; ++i) {
      out[i] *= gain;
    }
  }
  return kAudioHardwareNoError;
}

OSStatus dm_EndIOOperation(AudioServerPlugInDriverRef, AudioObjectID, UInt32,
                           UInt32, UInt32,
                           const AudioServerPlugInIOCycleInfo*) {
  return kAudioHardwareNoError;
}

AudioServerPlugInDriverInterface g_driver_interface = {
    nullptr,
    dm_QueryInterface,
    dm_AddRef,
    dm_Release,
    dm_Initialize,
    dm_CreateDevice,
    dm_DestroyDevice,
    dm_AddDeviceClient,
    dm_RemoveDeviceClient,
    dm_PerformDeviceConfigurationChange,
    dm_AbortDeviceConfigurationChange,
    dm_HasProperty,
    dm_IsPropertySettable,
    dm_GetPropertyDataSize,
    dm_GetPropertyData,
    dm_SetPropertyData,
    dm_StartIO,
    dm_StopIO,
    dm_GetZeroTimeStamp,
    dm_WillDoIOOperation,
    dm_BeginIOOperation,
    dm_DoIOOperation,
    dm_EndIOOperation,
};

AudioServerPlugInDriverInterface* g_driver_interface_ptr = &g_driver_interface;

}  // namespace

extern "C" void* DeskMateVirtualMicFactory(CFAllocatorRef,
                                           CFUUIDRef inRequestedTypeUUID) {
  if (inRequestedTypeUUID != nullptr &&
      CFEqual(inRequestedTypeUUID, kAudioServerPlugInTypeUUID)) {
    return &g_driver_interface_ptr;
  }
  return nullptr;
}
