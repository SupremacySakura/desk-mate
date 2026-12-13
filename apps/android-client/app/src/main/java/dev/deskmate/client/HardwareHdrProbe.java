package dev.deskmate.client;

import android.app.Activity;
import android.media.MediaCodecInfo;
import android.media.MediaCodecList;
import android.os.Build;
import android.view.Display;

import java.util.Locale;

/**
 * Probes Android hardware HEVC Main10 decoder and HDR10 display capabilities
 * safely across minSdk 26+.
 */
final class HardwareHdrProbe {
    static final class Result {
        final boolean supportsHevcMain10;
        final boolean supportsHdr10Display;
        final String hevcHwCodecName;

        Result(boolean supportsHevcMain10, boolean supportsHdr10Display, String hevcHwCodecName) {
            this.supportsHevcMain10 = supportsHevcMain10;
            this.supportsHdr10Display = supportsHdr10Display;
            this.hevcHwCodecName = hevcHwCodecName != null ? hevcHwCodecName : "";
        }
    }

    private HardwareHdrProbe() {}

    static Result probe(Activity activity) {
        String hwCodecName = "";
        boolean supportsMain10 = false;
        try {
            final MediaCodecList codecList = new MediaCodecList(MediaCodecList.REGULAR_CODECS);
            final MediaCodecInfo[] infos = codecList.getCodecInfos();
            if (infos != null) {
                for (MediaCodecInfo info : infos) {
                    try {
                        if (info == null || info.isEncoder() || !isHardwareDecoder(info)) {
                            continue;
                        }
                        final String[] types = info.getSupportedTypes();
                        if (types == null) {
                            continue;
                        }
                        boolean supportsHevc = false;
                        for (String type : types) {
                            if ("video/hevc".equalsIgnoreCase(type)) {
                                supportsHevc = true;
                                break;
                            }
                        }
                        if (!supportsHevc) {
                            continue;
                        }
                        final MediaCodecInfo.CodecCapabilities caps =
                            info.getCapabilitiesForType("video/hevc");
                        if (caps == null || caps.profileLevels == null) {
                            continue;
                        }
                        for (MediaCodecInfo.CodecProfileLevel pl : caps.profileLevels) {
                            if (pl == null) {
                                continue;
                            }
                            if (pl.profile == MediaCodecInfo.CodecProfileLevel.HEVCProfileMain10
                                    || pl.profile == MediaCodecInfo.CodecProfileLevel.HEVCProfileMain10HDR10
                                    || (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q
                                        && pl.profile == MediaCodecInfo.CodecProfileLevel.HEVCProfileMain10HDR10Plus)) {
                                supportsMain10 = true;
                                hwCodecName = info.getName() != null ? info.getName() : "";
                                break;
                            }
                        }
                        if (supportsMain10) {
                            break;
                        }
                    } catch (RuntimeException ignored) {
                        // Skip broken codec components so subsequent hardware decoders are still scanned.
                    }
                }
            }
        } catch (Throwable ignored) {
            supportsMain10 = false;
            hwCodecName = "";
        }

        boolean supportsHdr10Display = false;
        try {
            Display display = null;
            if (activity != null) {
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
                    display = activity.getDisplay();
                }
                if (display == null && activity.getWindowManager() != null) {
                    @SuppressWarnings("deprecation")
                    final Display fallback = activity.getWindowManager().getDefaultDisplay();
                    display = fallback;
                }
            }
            if (display != null) {
                final Display.HdrCapabilities hdrCaps = display.getHdrCapabilities();
                if (hdrCaps != null) {
                    final int[] types = hdrCaps.getSupportedHdrTypes();
                    if (types != null) {
                        for (int hdrType : types) {
                            if (hdrType == Display.HdrCapabilities.HDR_TYPE_HDR10) {
                                supportsHdr10Display = true;
                                break;
                            }
                        }
                    }
                }
            }
        } catch (Throwable ignored) {
            supportsHdr10Display = false;
        }

        return new Result(supportsMain10, supportsHdr10Display, hwCodecName);
    }

    private static boolean isHardwareDecoder(MediaCodecInfo info) {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
            return info.isHardwareAccelerated() && !info.isSoftwareOnly();
        }
        final String name = info.getName();
        if (name == null || name.isEmpty()) {
            return false;
        }
        final String lower = name.toLowerCase(Locale.US);
        return !lower.startsWith("omx.google.")
            && !lower.startsWith("c2.android.")
            && !lower.startsWith("omx.ffmpeg.")
            && !lower.contains(".sw.");
    }
}
