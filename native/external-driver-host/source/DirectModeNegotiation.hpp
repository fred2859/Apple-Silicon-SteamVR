#pragma once

#include "openvr_driver.h"

#include <cstring>

namespace external_driver {

enum class DirectModeRevision { v008, v009 };

enum class DirectModeQuery {
    bound,
    unsupportedHostRevision,
    unadvertisedDriverRevision,
    unavailableDeviceComponent,
};

inline const char* directModeInterfaceName(DirectModeRevision revision) {
    switch (revision) {
    case DirectModeRevision::v008: return "IVRDriverDirectModeComponent_008";
    case DirectModeRevision::v009: return "IVRDriverDirectModeComponent_009";
    }
    return nullptr;
}

// Build each ABI consumer against its pinned SDK. Keep the borrow within the
// synchronous callback while the provider and device are active.
template<class UseComponent>
DirectModeQuery withDirectMode(
    vr::IServerTrackedDeviceProvider& provider,
    vr::ITrackedDeviceServerDriver& device,
    DirectModeRevision required,
    UseComponent&& useComponent) {
    const char* name = directModeInterfaceName(required);
    if (!name || std::strcmp(name, vr::IVRDriverDirectModeComponent_Version) != 0) {
        return DirectModeQuery::unsupportedHostRevision;
    }

    const char* const* versions = provider.GetInterfaceVersions();
    if (!versions) {
        return DirectModeQuery::unadvertisedDriverRevision;
    }

    for (; *versions; ++versions) {
        if (std::strcmp(*versions, name) == 0) {
            void* component = device.GetComponent(name);
            if (!component) {
                return DirectModeQuery::unavailableDeviceComponent;
            }

            useComponent(*static_cast<vr::IVRDriverDirectModeComponent*>(component));
            return DirectModeQuery::bound;
        }
    }
    return DirectModeQuery::unadvertisedDriverRevision;
}

} // namespace external_driver
