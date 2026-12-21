// What the OpenXR loader sees: the negotiation entry point and xrGetInstanceProcAddr.
#include "api.h"

#include <openxr/openxr_loader_negotiation.h>

namespace metalvr {

namespace {

struct Entry {
  const char *name;
  PFN_xrVoidFunction function;
};

XRAPI_ATTR XrResult XRAPI_CALL instanceProcAddr(XrInstance instance, const char *name, PFN_xrVoidFunction *function);

const Entry kEntries[] = {
#define MVR_ENTRY(name) {#name, reinterpret_cast<PFN_xrVoidFunction>(static_cast<PFN_##name>(&api::name))},
    MVR_API_FUNCTIONS(MVR_ENTRY)
#undef MVR_ENTRY
    {"xrGetInstanceProcAddr", reinterpret_cast<PFN_xrVoidFunction>(&instanceProcAddr)},
    {"xrLocateSpacesKHR", reinterpret_cast<PFN_xrVoidFunction>(static_cast<PFN_xrLocateSpacesKHR>(&api::xrLocateSpaces))},
};

XRAPI_ATTR XrResult XRAPI_CALL instanceProcAddr(XrInstance instance, const char *name, PFN_xrVoidFunction *function) {
  if (!name || !function)
    return XR_ERROR_VALIDATION_FAILURE;
  *function = nullptr;
  if (instance == XR_NULL_HANDLE) {
    // without an instance only the functions that lead to one may be asked for
    if (std::strcmp(name, "xrEnumerateInstanceExtensionProperties") && std::strcmp(name, "xrCreateInstance") &&
        std::strcmp(name, "xrEnumerateApiLayerProperties") && std::strcmp(name, "xrGetInstanceProcAddr"))
      return XR_ERROR_HANDLE_INVALID;
  } else {
    auto* owner=lookup<Instance>(instance);
    if(!owner) return XR_ERROR_HANDLE_INVALID;
    std::lock_guard<std::recursive_mutex> lock(owner->mutex);
    struct ExtensionCommand {const char* command; const char* extension;};
    static constexpr ExtensionCommand commands[]={
#ifdef _WIN32
      {"xrGetD3D11GraphicsRequirementsKHR", XR_KHR_D3D11_ENABLE_EXTENSION_NAME},
      {"xrGetD3D12GraphicsRequirementsKHR", XR_KHR_D3D12_ENABLE_EXTENSION_NAME},
      {"xrConvertWin32PerformanceCounterToTimeKHR", XR_KHR_WIN32_CONVERT_PERFORMANCE_COUNTER_TIME_EXTENSION_NAME},
      {"xrConvertTimeToWin32PerformanceCounterKHR", XR_KHR_WIN32_CONVERT_PERFORMANCE_COUNTER_TIME_EXTENSION_NAME},
#else
      {"xrGetMetalGraphicsRequirementsKHR", XR_KHR_METAL_ENABLE_EXTENSION_NAME},
      {"xrConvertTimespecTimeToTimeKHR", XR_KHR_CONVERT_TIMESPEC_TIME_EXTENSION_NAME},
      {"xrConvertTimeToTimespecTimeKHR", XR_KHR_CONVERT_TIMESPEC_TIME_EXTENSION_NAME},
#endif
      {"xrGetVisibilityMaskKHR", XR_KHR_VISIBILITY_MASK_EXTENSION_NAME},
      {"xrEnumerateDisplayRefreshRatesFB", XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME},
      {"xrGetDisplayRefreshRateFB", XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME},
      {"xrRequestDisplayRefreshRateFB", XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME},
      {"xrCreateHandTrackerEXT", XR_EXT_HAND_TRACKING_EXTENSION_NAME},
      {"xrDestroyHandTrackerEXT", XR_EXT_HAND_TRACKING_EXTENSION_NAME},
      {"xrLocateHandJointsEXT", XR_EXT_HAND_TRACKING_EXTENSION_NAME},
      {"xrLocateSpacesKHR", XR_KHR_LOCATE_SPACES_EXTENSION_NAME},
    };
    for(const auto& entry:commands)
      if(!std::strcmp(name,entry.command)&&!owner->hasExtension(entry.extension))
        return XR_ERROR_FUNCTION_UNSUPPORTED;
  }
  return getProcAddr(name, function);
}

} // namespace

XrResult getProcAddr(const char *name, PFN_xrVoidFunction *function) {
  for (const Entry &entry : kEntries)
    if (!std::strcmp(entry.name, name)) {
      *function = entry.function;
      return XR_SUCCESS;
    }
  *function = nullptr;
  return XR_ERROR_FUNCTION_UNSUPPORTED;
}

} // namespace metalvr

extern "C" {

#ifdef _WIN32
__declspec(dllexport)
#else
__attribute__((visibility("default")))
#endif
XrResult XRAPI_CALL
xrNegotiateLoaderRuntimeInterface(const XrNegotiateLoaderInfo *loader, XrNegotiateRuntimeRequest *runtime) {
  if (!loader || !runtime || loader->structType != XR_LOADER_INTERFACE_STRUCT_LOADER_INFO ||
      loader->structVersion != XR_LOADER_INFO_STRUCT_VERSION || loader->structSize != sizeof(XrNegotiateLoaderInfo) ||
      runtime->structType != XR_LOADER_INTERFACE_STRUCT_RUNTIME_REQUEST ||
      runtime->structVersion != XR_RUNTIME_INFO_STRUCT_VERSION ||
      runtime->structSize != sizeof(XrNegotiateRuntimeRequest))
    return XR_ERROR_INITIALIZATION_FAILED;
  if (loader->minInterfaceVersion > XR_CURRENT_LOADER_RUNTIME_VERSION ||
      loader->maxInterfaceVersion < XR_CURRENT_LOADER_RUNTIME_VERSION)
    return XR_ERROR_INITIALIZATION_FAILED;
  // the loader must be able to speak a version this runtime implements: 1.0 or 1.1
  const XrVersion ours_min = XR_MAKE_VERSION(1, 0, 0);
  const XrVersion ours_max = XR_MAKE_VERSION(1, XR_VERSION_MINOR(XR_CURRENT_API_VERSION), 0xfff);
  if (loader->minApiVersion > ours_max || loader->maxApiVersion < ours_min)
    return XR_ERROR_INITIALIZATION_FAILED;
  runtime->runtimeInterfaceVersion = XR_CURRENT_LOADER_RUNTIME_VERSION;
  runtime->runtimeApiVersion = XR_CURRENT_API_VERSION;
  runtime->getInstanceProcAddr = &metalvr::instanceProcAddr;
  return XR_SUCCESS;
}

} // extern "C"
