#include "test_library.hpp"

#include "openxr_backend.hpp"
#include <openxr/openxr_loader_negotiation.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <string_view>

namespace {

template <typename Function>
Function resolve(PFN_xrGetInstanceProcAddr get, XrInstance instance, const char* name) {
    PFN_xrVoidFunction output{};
    const auto result = get(instance, name, &output);
    if (result != XR_SUCCESS || output == nullptr) {
        std::fprintf(stderr, "%s returned %d\n", name, result);
        std::exit(1);
    }
    return reinterpret_cast<Function>(output);
}

XrInstanceCreateInfo create_info() {
    XrInstanceCreateInfo info{};
    info.type = XR_TYPE_INSTANCE_CREATE_INFO;
    std::strcpy(info.applicationInfo.applicationName, "Local ABI smoke");
    info.applicationInfo.apiVersion = XR_API_VERSION_1_0;
    return info;
}

XrInstance new_instance(PFN_xrCreateInstance create) {
    const auto info = create_info();
    XrInstance result = XR_NULL_HANDLE;
    assert(create(&info, &result) == XR_SUCCESS && result != XR_NULL_HANDLE);
    return result;
}

void check_smoke(PFN_xrGetInstanceProcAddr get) {
    const auto extensions = resolve<PFN_xrEnumerateInstanceExtensionProperties>(
        get, XR_NULL_HANDLE, "xrEnumerateInstanceExtensionProperties");
    std::uint32_t extension_count = 10;
    assert(extensions(nullptr, 0, &extension_count, nullptr) == XR_SUCCESS);
    // The real loader can contribute its own extensions.
    std::array<XrExtensionProperties, 32> listed{};
    assert(extension_count <= listed.size());
    for (auto& entry : listed) {
        entry.type = XR_TYPE_EXTENSION_PROPERTIES;
    }
    assert(extensions(nullptr, listed.size(), &extension_count, listed.data()) == XR_SUCCESS);
    for (std::uint32_t index = 0; index < extension_count; ++index) {
        assert(std::string_view(listed[index].extensionName) != "XR_KHR_metal_enable");
    }

    const auto create = resolve<PFN_xrCreateInstance>(get, XR_NULL_HANDLE, "xrCreateInstance");
    auto info = create_info();
    const char* extension = "XR_KHR_metal_enable";
    info.enabledExtensionCount = 1;
    info.enabledExtensionNames = &extension;
    XrInstance rejected = XR_NULL_HANDLE;
    assert(create(&info, &rejected) == XR_ERROR_EXTENSION_NOT_PRESENT);

    const auto instance = new_instance(create);
    const auto props = resolve<PFN_xrGetInstanceProperties>(get, instance, "xrGetInstanceProperties");
    XrInstanceProperties properties{};
    properties.type = XR_TYPE_INSTANCE_PROPERTIES;
    assert(props(instance, &properties) == XR_SUCCESS);
    assert(std::string_view(properties.runtimeName) == "Apple Silicon VR Development Runtime");

    const auto get_system = resolve<PFN_xrGetSystem>(get, instance, "xrGetSystem");
    XrSystemGetInfo system_info{};
    system_info.type = XR_TYPE_SYSTEM_GET_INFO;
    system_info.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    XrSystemId system = XR_NULL_SYSTEM_ID;
    assert(get_system(instance, &system_info, &system) == XR_ERROR_FORM_FACTOR_UNAVAILABLE);
    assert(system == XR_NULL_SYSTEM_ID);
    system_info.formFactor = XR_FORM_FACTOR_HANDHELD_DISPLAY;
    assert(get_system(instance, &system_info, &system) == XR_ERROR_FORM_FACTOR_UNSUPPORTED);

    const auto create_session = resolve<PFN_xrCreateSession>(get, instance, "xrCreateSession");
    XrSessionCreateInfo session_info{};
    session_info.type = XR_TYPE_SESSION_CREATE_INFO;
    session_info.systemId = 42;
    XrSession session = XR_NULL_HANDLE;
    assert(create_session(instance, &session_info, &session) == XR_ERROR_SYSTEM_INVALID);
    assert(session == XR_NULL_HANDLE);

    const auto poll_event = resolve<PFN_xrPollEvent>(get, instance, "xrPollEvent");
    XrEventDataBuffer event{};
    event.type = XR_TYPE_EVENT_DATA_BUFFER;
    assert(poll_event(instance, &event) == XR_EVENT_UNAVAILABLE);

    const auto from_string = resolve<PFN_xrStringToPath>(get, instance, "xrStringToPath");
    const auto to_string = resolve<PFN_xrPathToString>(get, instance, "xrPathToString");
    const char* text = "/user/hand/left";
    XrPath path = XR_NULL_PATH;
    assert(from_string(instance, text, &path) == XR_SUCCESS && path != XR_NULL_PATH);
    XrPath repeated = XR_NULL_PATH;
    assert(from_string(instance, text, &repeated) == XR_SUCCESS && repeated == path);
    assert(from_string(instance, "/user//head", &repeated) == XR_ERROR_PATH_FORMAT_INVALID);
    std::uint32_t count{};
    std::array<char, XR_MAX_PATH_LENGTH> output{};
    assert(to_string(instance, path, 0, &count, nullptr) == XR_SUCCESS && count == std::strlen(text) + 1);
    assert(to_string(instance, path, 1, &count, output.data()) == XR_ERROR_SIZE_INSUFFICIENT);
    assert(to_string(instance, path, output.size(), &count, output.data()) == XR_SUCCESS);
    assert(std::string_view(output.data()) == text);

    const auto stringify = resolve<PFN_xrResultToString>(get, instance, "xrResultToString");
    std::array<char, XR_MAX_RESULT_STRING_SIZE> result_name{};
    assert(stringify(instance, XR_ERROR_FORM_FACTOR_UNAVAILABLE, result_name.data()) == XR_SUCCESS);
    assert(std::string_view(result_name.data()) == "XR_ERROR_FORM_FACTOR_UNAVAILABLE");

    PFN_xrVoidFunction missing{};
    assert(get(instance, "xrGetMetalGraphicsRequirementsKHR", &missing) == XR_ERROR_FUNCTION_UNSUPPORTED);
    assert(missing == nullptr);
    const auto destroy = resolve<PFN_xrDestroyInstance>(get, instance, "xrDestroyInstance");
    assert(destroy(instance) == XR_SUCCESS);
}

void check_direct(const TestLibrary& library) {
    const auto negotiate = library.symbol<PFN_xrNegotiateLoaderRuntimeInterface>(
        "xrNegotiateLoaderRuntimeInterface");
    XrNegotiateLoaderInfo loader{XR_LOADER_INTERFACE_STRUCT_LOADER_INFO, XR_LOADER_INFO_STRUCT_VERSION,
        sizeof(XrNegotiateLoaderInfo), 1, 1, XR_MAKE_VERSION(1, 0, 0), XR_API_VERSION_1_1};
    XrNegotiateRuntimeRequest request{XR_LOADER_INTERFACE_STRUCT_RUNTIME_REQUEST,
        XR_RUNTIME_INFO_STRUCT_VERSION, sizeof(XrNegotiateRuntimeRequest), 0, 0, nullptr};
    assert(negotiate(&loader, &request) == XR_SUCCESS);
    assert(request.runtimeApiVersion == XR_API_VERSION_1_0 && request.runtimeInterfaceVersion == 1);
    const auto public_dispatch = library.symbol<PFN_xrGetInstanceProcAddr>("xrGetInstanceProcAddr");
    const auto from_export = resolve<PFN_xrGetInstanceProcAddr>(public_dispatch, XR_NULL_HANDLE,
                                                              "xrGetInstanceProcAddr");
    assert(request.getInstanceProcAddr == from_export);
    auto invalid_loader = loader;
    invalid_loader.minApiVersion = XR_API_VERSION_1_1;
    assert(negotiate(&invalid_loader, &request) == XR_ERROR_INITIALIZATION_FAILED);
    check_smoke(request.getInstanceProcAddr);

    const auto get = request.getInstanceProcAddr;
    const auto create = resolve<PFN_xrCreateInstance>(get, XR_NULL_HANDLE, "xrCreateInstance");
    const auto first = new_instance(create);
    const auto second = new_instance(create);
    const auto destroy = resolve<PFN_xrDestroyInstance>(get, first, "xrDestroyInstance");
    const auto from_string = resolve<PFN_xrStringToPath>(get, first, "xrStringToPath");
    const auto to_string = resolve<PFN_xrPathToString>(get, second, "xrPathToString");
    XrPath path = XR_NULL_PATH;
    assert(from_string(first, "/user/head", &path) == XR_SUCCESS);
    std::uint32_t count{};
    assert(to_string(second, path, 0, &count, nullptr) == XR_ERROR_PATH_INVALID);
    assert(destroy(first) == XR_SUCCESS && destroy(first) == XR_ERROR_HANDLE_INVALID);
    assert(destroy(second) == XR_SUCCESS);
    const auto replacement = new_instance(create);
    assert(replacement != first && replacement != second);
    assert(destroy(replacement) == XR_SUCCESS);
}

XrResult XRAPI_CALL fixture_create(const XrInstanceCreateInfo*, XrInstance*) {
    return XR_ERROR_RUNTIME_FAILURE;
}

XrResult XRAPI_CALL backend_fixture(XrInstance, const char* name, PFN_xrVoidFunction* result) {
    *result = reinterpret_cast<PFN_xrVoidFunction>(fixture_create);
    return std::string_view(name) == "xrCreateInstance" ? XR_SUCCESS : XR_ERROR_FUNCTION_UNSUPPORTED;
}

void check_backend(const TestLibrary& library) {
    using Installer = decltype(&ASVR_InstallOpenXRBackend);
    const auto install = library.symbol<Installer>("ASVR_InstallOpenXRBackend");
    const auto negotiate = library.symbol<PFN_xrNegotiateLoaderRuntimeInterface>(
        "xrNegotiateLoaderRuntimeInterface");
    const auto entry = library.symbol<PFN_xrGetInstanceProcAddr>("xrGetInstanceProcAddr");
    assert(install(XR_API_VERSION_1_0, XR_API_VERSION_1_1, entry) == XR_ERROR_VALIDATION_FAILURE);
    assert(install(XR_API_VERSION_1_1, XR_API_VERSION_1_0, backend_fixture) == XR_ERROR_VALIDATION_FAILURE);
    assert(install(XR_API_VERSION_1_0, XR_API_VERSION_1_1, backend_fixture) == XR_SUCCESS);

    XrNegotiateLoaderInfo loader{XR_LOADER_INTERFACE_STRUCT_LOADER_INFO, XR_LOADER_INFO_STRUCT_VERSION,
        sizeof(XrNegotiateLoaderInfo), 1, 1, XR_MAKE_VERSION(1, 0, 0), XR_API_VERSION_1_1};
    XrNegotiateRuntimeRequest request{XR_LOADER_INTERFACE_STRUCT_RUNTIME_REQUEST,
        XR_RUNTIME_INFO_STRUCT_VERSION, sizeof(XrNegotiateRuntimeRequest), 0, 0, nullptr};
    assert(negotiate(&loader, &request) == XR_SUCCESS && request.runtimeApiVersion == XR_API_VERSION_1_1);
    assert(install(XR_API_VERSION_1_0, XR_API_VERSION_1_1, backend_fixture) == XR_ERROR_CALL_ORDER_INVALID);
    const auto create = resolve<PFN_xrCreateInstance>(request.getInstanceProcAddr, XR_NULL_HANDLE,
                                                     "xrCreateInstance");
    auto info = create_info();
    XrInstance rejected = XR_NULL_HANDLE;
    assert(create(&info, &rejected) == XR_ERROR_RUNTIME_FAILURE);
    PFN_xrVoidFunction missing{};
    assert(request.getInstanceProcAddr(XR_NULL_HANDLE, "xrGetSystem", &missing)
           == XR_ERROR_FUNCTION_UNSUPPORTED);
    assert(missing == nullptr);
}

} // namespace

int main(int argc, char** argv) {
    assert(argc == 3);
    const std::string_view mode(argv[1]);
    const TestLibrary library(argv[2], mode == "loader" ? RTLD_GLOBAL : RTLD_LOCAL);
    if (mode == "loader") {
        check_smoke(library.symbol<PFN_xrGetInstanceProcAddr>("xrGetInstanceProcAddr"));
        std::puts("OpenXR loader discovery and no-device flow passed");
    } else if (mode == "backend") {
        check_backend(library);
        std::puts("OpenXR backend delegation and startup ordering passed");
    } else {
        check_direct(library);
        std::puts("OpenXR direct negotiation and dispatch passed");
    }
}
