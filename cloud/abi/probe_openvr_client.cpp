#include <openvr.h>

#include <cstddef>
#include <string_view>
#include <type_traits>

static_assert(sizeof(void*) == 8);
static_assert(sizeof(vr::TrackedDevicePose_t) == 80);
static_assert(alignof(vr::TrackedDevicePose_t) == 4);
static_assert(offsetof(vr::TrackedDevicePose_t, eTrackingResult) == 72);
static_assert(offsetof(vr::TrackedDevicePose_t, bPoseIsValid) == 76);
static_assert(sizeof(vr::HmdMatrix44_t) == 64);
static_assert(sizeof(vr::VREvent_Data_t) == 48);
static_assert(vr::VRInitError_Init_InterfaceNotFound == 105);

#if defined(_WIN32)
#error This probe targets the pinned POSIX declarations. Use a separate Windows layout profile.
#endif
static_assert(alignof(vr::VREvent_t) == 4);
static_assert(offsetof(vr::VREvent_t, data) == 12);
static_assert(sizeof(vr::VREvent_t) == 60);

static_assert(std::is_same_v<decltype(&vr::IVRSystem::GetProjectionMatrix),
                            vr::HmdMatrix44_t (vr::IVRSystem::*)(vr::EVREye, float, float)>);
static_assert(std::is_same_v<decltype(&vr::IVRCompositor::WaitGetPoses),
                            vr::EVRCompositorError (vr::IVRCompositor::*)(
                                vr::TrackedDevicePose_t*, uint32_t, vr::TrackedDevicePose_t*, uint32_t)>);
static_assert(std::is_same_v<decltype(&vr::IVRInput::SetActionManifestPath),
                            vr::EVRInputError (vr::IVRInput::*)(const char*)>);
static_assert(std::is_same_v<decltype(&vr::IVROverlay::FindOverlay),
                            vr::EVROverlayError (vr::IVROverlay::*)(const char*, vr::VROverlayHandle_t*)>);
static_assert(std::is_same_v<decltype(&vr::IVRRenderModels::LoadRenderModel_Async),
                            vr::EVRRenderModelError (vr::IVRRenderModels::*)(
                                const char*, vr::RenderModel_t**)>);

int main() {
    using std::string_view;
    return string_view(vr::IVRSystem_Version) == "IVRSystem_022"
        && string_view(vr::IVRInput_Version) == "IVRInput_010"
        && string_view(vr::IVRCompositor_Version) == "IVRCompositor_026"
        && string_view(vr::IVROverlay_Version) == "IVROverlay_024"
        && string_view(vr::IVRRenderModels_Version) == "IVRRenderModels_006" ? 0 : 1;
}
