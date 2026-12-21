#include "openxr_negotiation.hpp"

#include <algorithm>

namespace steamvr_cloud::abi {

XrResult negotiate_runtime(
    const XrNegotiateLoaderInfo* loader,
    XrNegotiateRuntimeRequest* request,
    const XrVersion runtime_min,
    const XrVersion runtime_max,
    const PFN_xrGetInstanceProcAddr get_instance_proc_addr) noexcept {
    constexpr auto interface_version = XR_CURRENT_LOADER_RUNTIME_VERSION;

    if (loader == nullptr || request == nullptr || get_instance_proc_addr == nullptr) {
        return XR_ERROR_INITIALIZATION_FAILED;
    }
    if (loader->structType != XR_LOADER_INTERFACE_STRUCT_LOADER_INFO
        || loader->structVersion != XR_LOADER_INFO_STRUCT_VERSION
        || loader->structSize != sizeof(*loader)
        || request->structType != XR_LOADER_INTERFACE_STRUCT_RUNTIME_REQUEST
        || request->structVersion != XR_RUNTIME_INFO_STRUCT_VERSION
        || request->structSize != sizeof(*request)) {
        return XR_ERROR_INITIALIZATION_FAILED;
    }
    if (loader->minInterfaceVersion > interface_version
        || loader->maxInterfaceVersion < interface_version
        || loader->minApiVersion > loader->maxApiVersion
        || runtime_min == 0
        || runtime_min > runtime_max
        || XR_VERSION_MAJOR(runtime_min) == 0
        || XR_VERSION_MAJOR(runtime_min) != XR_VERSION_MAJOR(runtime_max)) {
        return XR_ERROR_INITIALIZATION_FAILED;
    }

    const auto minimum_api = std::max(loader->minApiVersion, runtime_min);
    const auto maximum_api = std::min(loader->maxApiVersion, runtime_max);
    if (minimum_api > maximum_api) {
        return XR_ERROR_INITIALIZATION_FAILED;
    }

    request->runtimeApiVersion = maximum_api;
    request->getInstanceProcAddr = get_instance_proc_addr;
    request->runtimeInterfaceVersion = interface_version;
    return XR_SUCCESS;
}

} // namespace steamvr_cloud::abi
