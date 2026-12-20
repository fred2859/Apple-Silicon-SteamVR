#pragma once

#include <cstdint>
#include <openvr.h>
#include <ivrclientcore.h>

// The existing native host installs its exact IVRClientCore_003 backend once,
// before any client initializes. It owns that backend for the life of the
// process. Its callbacks must not reenter this bridge.
VR_INTERFACE bool VR_CALLTYPE ASVR_InstallOpenVRBackend(
    const char* core_version, vr::IVRClientCore* backend, const char* runtime_path);

VR_INTERFACE void* VR_CALLTYPE VRClientCoreFactory(const char* interface_version, int* error);
VR_INTERFACE std::uint32_t VR_CALLTYPE VR_InitInternal(vr::EVRInitError* error,
                                                       vr::EVRApplicationType application_type);
VR_INTERFACE const char* VR_CALLTYPE VR_RuntimePath();
