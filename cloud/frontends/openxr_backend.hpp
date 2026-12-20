#pragma once

#include <openxr/openxr.h>

// Install the existing runtime's dispatch before the loader discovers this
// library. The host keeps the dispatch and everything behind it alive until
// the library is released. The same dispatch handles every instance.
extern "C" __attribute__((visibility("default"))) XrResult XRAPI_CALL ASVR_InstallOpenXRBackend(
    XrVersion minimum_api, XrVersion maximum_api, PFN_xrGetInstanceProcAddr dispatch);
