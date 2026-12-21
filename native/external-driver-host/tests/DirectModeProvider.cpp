#include "DirectModeFixture.hpp"

#include <cstring>

using namespace vr;

namespace {

class FixtureDevice final : public ITrackedDeviceServerDriver {
    DirectModeFixtureComponent component;

public:
    unsigned queries = 0;
    bool available = true;

    EVRInitError Activate(uint32_t) override { return VRInitError_None; }
    void Deactivate() override {}
    void EnterStandby() override {}
    void DebugRequest(const char*, char*, uint32_t) override {}
    DriverPose_t GetPose() override { return {}; }

    void* GetComponent(const char* name) override {
        ++queries;
        if (available && std::strcmp(name, IVRDriverDirectModeComponent_Version) == 0) {
            return static_cast<IVRDriverDirectModeComponent*>(&component);
        }
        return nullptr;
    }
};

class FixtureProvider final : public IServerTrackedDeviceProvider {
public:
    bool active = false;
    bool advertise = true;

    EVRInitError Init(IVRDriverContext*) override {
        active = true;
        return VRInitError_None;
    }
    void Cleanup() override { active = false; }
    const char* const* GetInterfaceVersions() override {
        return active && advertise ? k_InterfaceVersions : nullptr;
    }
    void RunFrame() override {}
    bool ShouldBlockStandbyMode() override { return false; }
    void EnterStandby() override {}
    void LeaveStandby() override {}
};

FixtureProvider provider;
FixtureDevice device;

} // namespace

#define API extern "C" __attribute__((visibility("default")))

API void* HmdDriverFactory(const char* name, int* error) {
    if (name && std::strcmp(name, IServerTrackedDeviceProvider_Version) == 0) {
        if (error) *error = VRInitError_None;
        return static_cast<IServerTrackedDeviceProvider*>(&provider);
    }
    if (error) *error = VRInitError_Init_InterfaceNotFound;
    return nullptr;
}

API void* fixture_direct_device() {
    if (provider.active) return static_cast<ITrackedDeviceServerDriver*>(&device);
    return nullptr;
}

API unsigned fixture_direct_queries() { return device.queries; }
API void fixture_direct_available(bool available) { device.available = available; }
API void fixture_direct_advertise(bool advertise) { provider.advertise = advertise; }
