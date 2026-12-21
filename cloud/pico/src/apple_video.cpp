#include "steamvr_cloud/pico/apple_video.hpp"

#if defined(__APPLE__)
#include <TargetConditionals.h>
#if TARGET_OS_OSX
#include <AvailabilityMacros.h>
#endif
#endif

#if defined(__APPLE__) && TARGET_OS_OSX && MAC_OS_X_VERSION_MAX_ALLOWED >= 101300 && defined(__clang__)
#include <CoreMedia/CoreMedia.h>
#include <VideoToolbox/VideoToolbox.h>
#define STEAMVR_PICO_LOCAL_VIDEOTOOLBOX 1
#endif

namespace steamvr_cloud::pico::apple {

HardwareDecode query_hardware_decode([[maybe_unused]] Codec codec) noexcept {
#if defined(STEAMVR_PICO_LOCAL_VIDEOTOOLBOX)
    if (__builtin_available(macOS 10.13, *)) {
        CMVideoCodecType type;
        switch (codec) {
        case Codec::h264:
            type = kCMVideoCodecType_H264;
            break;
        case Codec::hevc:
            type = kCMVideoCodecType_HEVC;
            break;
        default:
            return HardwareDecode::unavailable;
        }
        return VTIsHardwareDecodeSupported(type) ? HardwareDecode::reported_supported
                                                 : HardwareDecode::reported_unsupported;
    }
#endif
    return HardwareDecode::unavailable;
}

} // namespace steamvr_cloud::pico::apple
