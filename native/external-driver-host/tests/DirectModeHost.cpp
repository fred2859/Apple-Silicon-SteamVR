#include "../source/DirectModeNegotiation.hpp"
#include "DirectModeFixture.hpp"

#include <cstdio>
#include <dlfcn.h>
#include <stdexcept>

using namespace vr;
using namespace external_driver;

namespace {

unsigned checks = 0;

void check(bool condition, const char* label) {
    ++checks;
    if (!condition) throw std::runtime_error(label);
}

template<class Function>
Function loadFunction(void* module, const char* name) {
    auto function = reinterpret_cast<Function>(dlsym(module, name));
    check(function != nullptr, name);
    return function;
}

} // namespace

int main(int argc, char** argv) {
    try {
        check(argc == 2 || (argc == 3 && std::strcmp(argv[2], "--different-sdk") == 0),
              "fixture library and expected SDK match");
        void* module = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
        if (!module) throw std::runtime_error(dlerror());

        auto factory = loadFunction<void*(*)(const char*, int*)>(module, "HmdDriverFactory");
        auto getDevice = loadFunction<void*(*)()>(module, "fixture_direct_device");
        auto queries = loadFunction<unsigned(*)()>(module, "fixture_direct_queries");
        auto available = loadFunction<void(*)(bool)>(module, "fixture_direct_available");
        auto advertise = loadFunction<void(*)(bool)>(module, "fixture_direct_advertise");

        int error = 0;
        auto* provider = static_cast<IServerTrackedDeviceProvider*>(
            factory(IServerTrackedDeviceProvider_Version, &error));
        check(provider && error == VRInitError_None, "exact provider ABI");
        check(provider->Init(nullptr) == VRInitError_None, "provider Init");
        auto* device = static_cast<ITrackedDeviceServerDriver*>(getDevice());
        check(device && device->Activate(1) == VRInitError_None, "device Activate");

        const bool is008 = std::strcmp(IVRDriverDirectModeComponent_Version,
                                      directModeInterfaceName(DirectModeRevision::v008)) == 0;
        const auto pinned = is008 ? DirectModeRevision::v008 : DirectModeRevision::v009;
        const auto other = is008 ? DirectModeRevision::v009 : DirectModeRevision::v008;
        const auto unexpected = [](IVRDriverDirectModeComponent&) {
            throw std::runtime_error("unexpected DirectMode callback");
        };
        check(withDirectMode(*provider, *device, other, unexpected) ==
              DirectModeQuery::unsupportedHostRevision, "different host revision rejected");
        check(withDirectMode(*provider, *device, static_cast<DirectModeRevision>(99), unexpected) ==
              DirectModeQuery::unsupportedHostRevision, "unknown revision rejected");
        check(queries() == 0, "unavailable host revisions never queried device");

        advertise(false);
        check(withDirectMode(*provider, *device, pinned, unexpected) ==
              DirectModeQuery::unadvertisedDriverRevision, "null provider inventory rejected");
        check(queries() == 0, "missing provider inventory never queried device");
        advertise(true);

        if (argc == 3) {
            check(withDirectMode(*provider, *device, pinned, unexpected) ==
                  DirectModeQuery::unadvertisedDriverRevision, "different provider revision rejected");
            check(queries() == 0, "different provider revision never queried device");
        } else {
            available(false);
            check(withDirectMode(*provider, *device, pinned, unexpected) ==
                  DirectModeQuery::unavailableDeviceComponent, "advertisement alone does not bind");
            check(queries() == 1, "queried exact revision once");
            available(true);

            auto result = withDirectMode(*provider, *device, pinned, [](auto& component) {
                IVRDriverDirectModeComponent::SubmitLayerPerEye_t eyes[2]{};
                prepareDirectFixtureEyes(eyes);
                component.SubmitLayer(eyes);
                DriverDirectMode_FrameTiming timing{};
                timing.m_nSize = sizeof(timing);
                component.GetFrameTiming(&timing);
                check(timing.m_nReprojectionFlags == directFixtureSuccess, "matching two-eye ABI");
            });
            check(result == DirectModeQuery::bound && queries() == 2, "exact revision bound");
        }

        device->Deactivate();
        provider->Cleanup();
        check(!getDevice(), "fixture device unavailable after cleanup");
        check(dlclose(module) == 0, "provider unload");
        std::printf("PASS %u %s host assertions (%s provider)\n", checks,
                    IVRDriverDirectModeComponent_Version, argc == 2 ? "matching" : "different");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAIL after %u checks: %s\n", checks, error.what());
        return 1;
    }
}
