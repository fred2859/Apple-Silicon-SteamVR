#include <openvr_driver.h>

#include <cstddef>
#include <string_view>
#include <type_traits>

using Direct = vr::IVRDriverDirectModeComponent;
using Eye = Direct::SubmitLayerPerEye_t;

static_assert(sizeof(vr::SharedTextureHandle_t) == 8);
static_assert(sizeof(Direct::SwapTextureSetDesc_t) == 16);
static_assert(offsetof(Direct::SwapTextureSet_t, unTextureFlags) == 24);
static_assert(sizeof(Eye) == 144);
static_assert(offsetof(Eye, hDepthTexture) == 8);
static_assert(offsetof(Eye, bounds) == 16);
static_assert(offsetof(Eye, mProjection) == 32);
static_assert(offsetof(Eye, mHmdPose) == 96);
static_assert(std::is_same_v<decltype(&Direct::SubmitLayer), void (Direct::*)(const Eye (&)[2])>);
static_assert(std::is_same_v<decltype(&Direct::Present), void (Direct::*)(vr::SharedTextureHandle_t)>);

int main() {
    return std::string_view(vr::IVRDriverDirectModeComponent_Version)
        == "IVRDriverDirectModeComponent_008" ? 0 : 1;
}
