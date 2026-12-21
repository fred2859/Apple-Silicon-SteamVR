#pragma once

#include <openxr/openxr_loader_negotiation.h>

namespace steamvr_cloud::abi {

// Use at the runtime's exported negotiation entry point. The runtime supplies
// its actual dispatch and the inclusive API range it implements.
[[nodiscard]] XrResult negotiate_runtime(
    const XrNegotiateLoaderInfo* loader,
    XrNegotiateRuntimeRequest* request,
    XrVersion runtime_min,
    XrVersion runtime_max,
    PFN_xrGetInstanceProcAddr get_instance_proc_addr) noexcept;

} // namespace steamvr_cloud::abi
