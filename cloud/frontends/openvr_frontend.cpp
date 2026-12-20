#include "openvr_frontend.hpp"

#include <array>
#include <cstring>
#include <limits>
#include <mutex>
#include <string_view>

namespace {

using namespace vr;

struct Frontend {
    std::mutex mutex;
    IVRClientCore* backend{};
    std::array<char, 4096> runtime_path{};
    std::uint32_t token{};
    bool initialized{};
};

Frontend front;

bool exact(const char* input, const char* version) noexcept {
    return input != nullptr && std::strcmp(input, version) == 0;
}

void write_error(EVRInitError* output, EVRInitError value) noexcept {
    if (output != nullptr) {
        *output = value;
    }
}

const char* error_text(EVRInitError error, bool symbol) noexcept {
    switch (error) {
    case VRInitError_None:
        return symbol ? "VRInitError_None" : "No error";
    case VRInitError_Init_InstallationNotFound:
        return symbol ? "VRInitError_Init_InstallationNotFound" : "OpenVR backend is unavailable";
    case VRInitError_Init_InterfaceNotFound:
        return symbol ? "VRInitError_Init_InterfaceNotFound" : "Requested OpenVR interface is unavailable";
    case VRInitError_Init_InvalidInterface:
        return symbol ? "VRInitError_Init_InvalidInterface" : "Invalid OpenVR interface name";
    case VRInitError_Init_NotInitialized:
        return symbol ? "VRInitError_Init_NotInitialized" : "OpenVR has not initialized";
    case VRInitError_Init_HmdNotFound:
        return symbol ? "VRInitError_Init_HmdNotFound" : "No headset is available";
    case VRInitError_Init_InvalidApplicationType:
        return symbol ? "VRInitError_Init_InvalidApplicationType" : "Invalid OpenVR application type";
    case VRInitError_Init_AlreadyRunning:
        return symbol ? "VRInitError_Init_AlreadyRunning" : "OpenVR is already initialized";
    case VRInitError_Init_Internal:
        return symbol ? "VRInitError_Init_Internal" : "OpenVR internal error";
    default:
        return nullptr;
    }
}

const char* describe(EVRInitError error, bool symbol) noexcept {
    std::lock_guard lock(front.mutex);
    if (const auto* known = error_text(error, symbol)) {
        return known;
    }
    const auto* fallback = symbol ? "VRInitError_Unknown" : "Unknown OpenVR initialization error";
    if (front.backend == nullptr) {
        return fallback;
    }
    try {
        const auto* text = symbol ? front.backend->GetIDForVRInitError(error)
                                  : front.backend->GetEnglishStringForHmdError(error);
        return text == nullptr ? fallback : text;
    } catch (...) {
        return fallback;
    }
}

class ClientCore final : public IVRClientCore {
public:
    EVRInitError Init(EVRApplicationType type, const char* startup) override {
        EVRInitError error = VRInitError_Unknown;
        VR_InitInternal2(&error, type, startup);
        return error;
    }

    void Cleanup() override { VR_ShutdownInternal(); }

    EVRInitError IsInterfaceVersionValid(const char* version) override {
        if (version == nullptr || *version == '\0') {
            return VRInitError_Init_InvalidInterface;
        }
        std::lock_guard lock(front.mutex);
        if (!front.initialized) {
            return VRInitError_Init_NotInitialized;
        }
        try {
            return front.backend->IsInterfaceVersionValid(version);
        } catch (...) {
            return VRInitError_Init_Internal;
        }
    }

    void* GetGenericInterface(const char* version, EVRInitError* error) override {
        return VR_GetGenericInterface(version, error);
    }

    bool BIsHmdPresent() override { return VR_IsHmdPresent(); }

    const char* GetEnglishStringForHmdError(EVRInitError error) override {
        return VR_GetVRInitErrorAsEnglishDescription(error);
    }

    const char* GetIDForVRInitError(EVRInitError error) override {
        return VR_GetVRInitErrorAsSymbol(error);
    }
};

ClientCore client_core;

} // namespace

bool ASVR_InstallOpenVRBackend(const char* core_version, vr::IVRClientCore* backend,
                              const char* runtime_path) {
    if (!exact(core_version, vr::IVRClientCore_Version) || backend == nullptr
        || backend == &client_core || runtime_path == nullptr || *runtime_path != '/') {
        return false;
    }
    std::lock_guard lock(front.mutex);
    const auto length = strnlen(runtime_path, front.runtime_path.size());
    if (front.backend != nullptr || length == front.runtime_path.size()) {
        return false;
    }
    std::memcpy(front.runtime_path.data(), runtime_path, length + 1);
    front.backend = backend;
    return true;
}

void* VRClientCoreFactory(const char* interface_version, int* error) {
    const bool matches = exact(interface_version, vr::IVRClientCore_Version);
    if (error != nullptr) {
        *error = matches ? vr::VRInitError_None : vr::VRInitError_Init_InterfaceNotFound;
    }
    return matches ? static_cast<vr::IVRClientCore*>(&client_core) : nullptr;
}

namespace vr {

std::uint32_t VR_InitInternal2(EVRInitError* error, EVRApplicationType type, const char* startup) {
    std::lock_guard lock(front.mutex);
    EVRInitError result = VRInitError_Init_InstallationNotFound;
    if (type < VRApplication_Other || type >= VRApplication_Max) {
        result = VRInitError_Init_InvalidApplicationType;
    } else if (front.initialized) {
        result = VRInitError_Init_AlreadyRunning;
    } else if (front.token >= std::numeric_limits<std::uint32_t>::max() - 1) {
        result = VRInitError_Init_Internal;
    } else if (front.backend != nullptr) {
        try {
            result = front.backend->Init(type, startup);
        } catch (...) {
            result = VRInitError_Init_Internal;
        }
    }

    write_error(error, result);
    if (result != VRInitError_None) {
        return 0;
    }
    front.initialized = true;
    return ++front.token;
}

std::uint32_t VR_GetInitToken() {
    std::lock_guard lock(front.mutex);
    return front.token;
}

void VR_ShutdownInternal() {
    std::lock_guard lock(front.mutex);
    if (front.initialized) {
        front.initialized = false;
        ++front.token;
        try {
            front.backend->Cleanup();
        } catch (...) {
            // There is no return channel. Revoke the token before invoking cleanup.
        }
    }
}

void* VR_GetGenericInterface(const char* name, EVRInitError* error) {
    if (name == nullptr || *name == '\0') {
        write_error(error, VRInitError_Init_InvalidInterface);
        return nullptr;
    }
    std::lock_guard lock(front.mutex);
    if (!front.initialized) {
        write_error(error, VRInitError_Init_NotInitialized);
        return nullptr;
    }
    try {
        EVRInitError result = front.backend->IsInterfaceVersionValid(name);
        void* interface = nullptr;
        if (result == VRInitError_None) {
            interface = front.backend->GetGenericInterface(name, &result);
            if (result == VRInitError_None && interface == nullptr) {
                result = VRInitError_Init_InterfaceNotFound;
            }
        }
        write_error(error, result);
        return result == VRInitError_None ? interface : nullptr;
    } catch (...) {
        write_error(error, VRInitError_Init_Internal);
        return nullptr;
    }
}

bool VR_IsInterfaceVersionValid(const char* name) {
    return client_core.IsInterfaceVersionValid(name) == VRInitError_None;
}

bool VR_IsHmdPresent() {
    std::lock_guard lock(front.mutex);
    if (front.backend != nullptr) {
        try {
            return front.backend->BIsHmdPresent();
        } catch (...) {
            return false;
        }
    }
    return false;
}

bool VR_IsRuntimeInstalled() {
    std::lock_guard lock(front.mutex);
    return front.backend != nullptr;
}

bool VR_GetRuntimePath(char* buffer, std::uint32_t capacity, std::uint32_t* required) {
    if (required == nullptr || (capacity != 0 && buffer == nullptr)) {
        return false;
    }
    std::lock_guard lock(front.mutex);
    *required = 0;
    if (front.backend == nullptr) {
        return false;
    }
    *required = static_cast<std::uint32_t>(std::strlen(front.runtime_path.data()) + 1);
    if (capacity >= *required) {
        std::memcpy(buffer, front.runtime_path.data(), *required);
    } else if (capacity != 0) {
        buffer[0] = '\0';
    }
    return true;
}

const char* VR_GetVRInitErrorAsSymbol(EVRInitError error) {
    return describe(error, true);
}

const char* VR_GetVRInitErrorAsEnglishDescription(EVRInitError error) {
    return describe(error, false);
}

} // namespace vr

std::uint32_t VR_InitInternal(vr::EVRInitError* error, vr::EVRApplicationType type) {
    return vr::VR_InitInternal2(error, type, nullptr);
}

const char* VR_RuntimePath() {
    std::lock_guard lock(front.mutex);
    return front.backend == nullptr ? nullptr : front.runtime_path.data();
}
