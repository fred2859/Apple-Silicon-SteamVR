#include <stdbool.h>
#include <stddef.h>
#include <string.h>
#include <openvr_capi.h>

#define CHECK_SLOT(name, member, index, signature) \
    _Static_assert(offsetof(struct VR_##name##_FnTable, member) == (index) * sizeof(signature), \
                   #name "." #member " slot"); \
    _Static_assert(_Generic(((struct VR_##name##_FnTable*)0)->member, signature: 1, default: 0), \
                   #name "." #member " signature")

typedef HmdMatrix44_t (OPENVR_FNTABLE_CALLTYPE *Projection)(EVREye, float, float);
typedef EVRCompositorError (OPENVR_FNTABLE_CALLTYPE *WaitGetPoses)(TrackedDevicePose_t*, uint32_t,
                                                                  TrackedDevicePose_t*, uint32_t);
typedef EVRCompositorError (OPENVR_FNTABLE_CALLTYPE *Submit)(EVREye, Texture_t*, VRTextureBounds_t*,
                                                           EVRSubmitFlags);
typedef EVRInputError (OPENVR_FNTABLE_CALLTYPE *SetActionManifestPath)(char*);
typedef EVROverlayError (OPENVR_FNTABLE_CALLTYPE *FindOverlay)(char*, VROverlayHandle_t*);
typedef EVRRenderModelError (OPENVR_FNTABLE_CALLTYPE *LoadRenderModelAsync)(char*, RenderModel_t**);

CHECK_SLOT(IVRSystem, GetProjectionMatrix, 1, Projection);
CHECK_SLOT(IVRCompositor, WaitGetPoses, 2, WaitGetPoses);
CHECK_SLOT(IVRCompositor, Submit, 5, Submit);
CHECK_SLOT(IVRInput, SetActionManifestPath, 0, SetActionManifestPath);
CHECK_SLOT(IVROverlay, FindOverlay, 0, FindOverlay);
CHECK_SLOT(IVRRenderModels, LoadRenderModel_Async, 0, LoadRenderModelAsync);

int main(void) {
    return strcmp(IVRSystem_Version, "IVRSystem_022") == 0
        && strcmp(IVRInput_Version, "IVRInput_010") == 0
        && strcmp(IVRCompositor_Version, "IVRCompositor_026") == 0
        && strcmp(IVROverlay_Version, "IVROverlay_024") == 0
        && strcmp(IVRRenderModels_Version, "IVRRenderModels_006") == 0 ? 0 : 1;
}
