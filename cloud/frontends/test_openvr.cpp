#include "openvr_frontend.hpp"
#include "test_library.hpp"

#include <openvr_capi.h>

#include <array>
#include <cstring>
#include <string_view>

namespace {

void OPENVR_FNTABLE_CALLTYPE target_size(std::uint32_t* width, std::uint32_t* height) {
    *width = 256;
    *height = 512;
}

class BackendFixture final : public vr::IVRClientCore {
public:
    BackendFixture() { table.GetRecommendedRenderTargetSize = target_size; }

    vr::EVRInitError Init(vr::EVRApplicationType type, const char* startup) override {
        if (type == vr::VRApplication_Scene) {
            return vr::VRInitError_Init_HmdNotFound;
        }
        last_startup = startup == nullptr ? "" : startup;
        ++opens;
        return vr::VRInitError_None;
    }

    void Cleanup() override { ++closes; }

    vr::EVRInitError IsInterfaceVersionValid(const char* name) override {
        return std::string_view(name) == "FnTable:IVRSystem_022"
            ? vr::VRInitError_None : vr::VRInitError_Init_InterfaceNotFound;
    }

    void* GetGenericInterface(const char* name, vr::EVRInitError* error) override {
        *error = IsInterfaceVersionValid(name);
        return *error == vr::VRInitError_None ? &table : nullptr;
    }

    bool BIsHmdPresent() override { return false; }
    const char* GetEnglishStringForHmdError(vr::EVRInitError) override { return "Fixture"; }
    const char* GetIDForVRInitError(vr::EVRInitError) override { return "FixtureId"; }

    std::string_view last_startup;
    int opens{};
    int closes{};

private:
    VR_IVRSystem_FnTable table{};
};

} // namespace

int main(int argc, char** argv) {
    assert(argc == 2);
    const TestLibrary library(argv[1]);
    const auto factory = library.symbol<decltype(&VRClientCoreFactory)>("VRClientCoreFactory");
    const auto install = library.symbol<decltype(&ASVR_InstallOpenVRBackend)>("ASVR_InstallOpenVRBackend");
    const auto init = library.symbol<decltype(&vr::VR_InitInternal2)>("VR_InitInternal2");
    const auto init_legacy = library.symbol<decltype(&VR_InitInternal)>("VR_InitInternal");
    const auto shutdown = library.symbol<decltype(&vr::VR_ShutdownInternal)>("VR_ShutdownInternal");
    const auto token = library.symbol<decltype(&vr::VR_GetInitToken)>("VR_GetInitToken");
    const auto lookup = library.symbol<decltype(&vr::VR_GetGenericInterface)>("VR_GetGenericInterface");
    const auto valid = library.symbol<decltype(&vr::VR_IsInterfaceVersionValid)>("VR_IsInterfaceVersionValid");
    const auto installed = library.symbol<decltype(&vr::VR_IsRuntimeInstalled)>("VR_IsRuntimeInstalled");
    const auto present = library.symbol<decltype(&vr::VR_IsHmdPresent)>("VR_IsHmdPresent");
    const auto runtime_path = library.symbol<decltype(&vr::VR_GetRuntimePath)>("VR_GetRuntimePath");
    const auto runtime_path_legacy = library.symbol<decltype(&VR_RuntimePath)>("VR_RuntimePath");
    const auto english = library.symbol<decltype(&vr::VR_GetVRInitErrorAsEnglishDescription)>(
        "VR_GetVRInitErrorAsEnglishDescription");
    const auto symbol = library.symbol<decltype(&vr::VR_GetVRInitErrorAsSymbol)>("VR_GetVRInitErrorAsSymbol");

    int factory_error{};
    assert(factory("IVRClientCore_002", &factory_error) == nullptr);
    assert(factory_error == vr::VRInitError_Init_InterfaceNotFound);
    auto* core = static_cast<vr::IVRClientCore*>(factory("IVRClientCore_003", &factory_error));
    assert(core != nullptr && factory_error == vr::VRInitError_None);

    vr::EVRInitError error = vr::VRInitError_None;
    assert(token() == 0 && !installed() && !present());
    assert(init_legacy(&error, vr::VRApplication_Scene) == 0);
    assert(error == vr::VRInitError_Init_InstallationNotFound);
    assert(lookup("IVRSystem_022", &error) == nullptr && error == vr::VRInitError_Init_NotInitialized);
    assert(!valid("IVRSystem_022"));
    assert((*english(error)) != '\0');
    assert(std::string_view(symbol(error)) == "VRInitError_Init_NotInitialized");

    BackendFixture backend;
    constexpr std::string_view path = "/fixture/runtime";
    assert(!install("IVRClientCore_002", &backend, path.data()));
    assert(!install("IVRClientCore_003", core, path.data()));
    assert(!install("IVRClientCore_003", &backend, "relative"));
    assert(install("IVRClientCore_003", &backend, path.data()));
    assert(!install("IVRClientCore_003", &backend, path.data()));
    assert(installed() && !present());
    assert(init_legacy(&error, vr::VRApplication_Scene) == 0);
    assert(error == vr::VRInitError_Init_HmdNotFound && token() == 0);

    std::array<char, 64> buffer{};
    std::uint32_t required{};
    assert(runtime_path(nullptr, 0, &required) && required == path.size() + 1);
    assert(runtime_path(buffer.data(), 1, &required) && buffer.front() == '\0');
    assert(runtime_path(buffer.data(), buffer.size(), &required) && buffer.data() == path);
    assert(runtime_path_legacy() == path);

    const auto current = init(&error, vr::VRApplication_Utility, "fixture-startup");
    assert(error == vr::VRInitError_None && current != 0 && token() == current);
    assert(backend.opens == 1 && backend.last_startup == "fixture-startup");
    assert(!valid("FnTable:IVRSystem_021") && valid("FnTable:IVRSystem_022"));
    assert(lookup("IVRSystem_022", &error) == nullptr && error == vr::VRInitError_Init_InterfaceNotFound);
    assert(lookup("FnTable:IVRSystem_023", &error) == nullptr && error == vr::VRInitError_Init_InterfaceNotFound);
    auto* table = static_cast<VR_IVRSystem_FnTable*>(core->GetGenericInterface("FnTable:IVRSystem_022", &error));
    assert(table != nullptr && error == vr::VRInitError_None);
    std::uint32_t width{}, height{};
    table->GetRecommendedRenderTargetSize(&width, &height);
    assert(width == 256 && height == 512);

    assert(init_legacy(&error, vr::VRApplication_Utility) == 0);
    assert(error == vr::VRInitError_Init_AlreadyRunning);
    core->Cleanup();
    shutdown();
    assert(token() != current && backend.closes == 1);
    assert(lookup("FnTable:IVRSystem_022", &error) == nullptr && error == vr::VRInitError_Init_NotInitialized);
    assert(core->Init(vr::VRApplication_Background, nullptr) == vr::VRInitError_None);
    core->Cleanup();
    assert(backend.opens == 2 && backend.closes == 2);
    std::puts("OpenVR exports, client factory, FnTable, and lifecycle passed");
}
