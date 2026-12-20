#define XR_EXTENSION_PROTOTYPES
#include "openxr_backend.hpp"
#include "../abi/openxr_negotiation.hpp"

#include <openxr/openxr_reflection.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <mutex>
#include <new>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#define ASVR_EXPORT extern "C" __attribute__((visibility("default")))

namespace {

constexpr auto max_instances = 16;
constexpr auto max_paths = 1024;
constexpr auto api_floor = XR_MAKE_VERSION(1, 0, 0);
constexpr auto api_ceiling = XR_API_VERSION_1_0;
constexpr std::string_view runtime_name = "Apple Silicon VR Development Runtime";
static_assert(sizeof(XrInstance) == sizeof(std::uintptr_t) && sizeof(XrInstance) == 8);

struct Instance {
    XrInstance id{};
    std::vector<std::pair<XrPath, std::string>> paths;
};

std::mutex instance_mutex;
std::array<Instance, max_instances> instances;
std::uintptr_t next_handle = 1;
XrPath next_path = 1;

struct LoaderBackend {
    XrVersion minimum{api_floor};
    XrVersion maximum{api_ceiling};
    PFN_xrGetInstanceProcAddr dispatch{};
};

std::mutex loader_mutex;
LoaderBackend backend;
bool loader_started{};

Instance* find_instance(XrInstance handle) {
    if (handle == XR_NULL_HANDLE) {
        return nullptr;
    }
    const auto instance = std::ranges::find(instances, handle, &Instance::id);
    return instance == instances.end() ? nullptr : &*instance;
}

bool active(XrInstance handle) {
    std::lock_guard lock(instance_mutex);
    return find_instance(handle) != nullptr;
}

bool valid_path(std::string_view path) noexcept {
    if (path.size() < 2 || path.size() >= XR_MAX_PATH_LENGTH || path.front() != '/') {
        return false;
    }
    bool has_non_dot = false;
    for (const char byte : path.substr(1)) {
        if (byte == '/') {
            if (!has_non_dot) {
                return false;
            }
            has_non_dot = false;
            continue;
        }
        const bool letter_or_digit = (byte >= 'a' && byte <= 'z') || (byte >= '0' && byte <= '9');
        if (!letter_or_digit && byte != '-' && byte != '_' && byte != '.') {
            return false;
        }
        has_non_dot = has_non_dot || byte != '.';
    }
    return has_non_dot;
}

XrResult XRAPI_CALL EnumerateApiLayerProperties(std::uint32_t capacity, std::uint32_t* count,
                                                XrApiLayerProperties* properties) {
    if (count == nullptr || (capacity != 0 && properties == nullptr)) {
        return XR_ERROR_VALIDATION_FAILURE;
    }
    *count = 0;
    return XR_SUCCESS;
}

XrResult XRAPI_CALL EnumerateInstanceExtensionProperties(const char* layer_name,
                                                         std::uint32_t capacity,
                                                         std::uint32_t* count,
                                                         XrExtensionProperties* properties) {
    if (count == nullptr || (capacity != 0 && properties == nullptr)) {
        return XR_ERROR_VALIDATION_FAILURE;
    }
    if (layer_name != nullptr) {
        return XR_ERROR_API_LAYER_NOT_PRESENT;
    }
    *count = 0;
    return XR_SUCCESS;
}

XrResult XRAPI_CALL CreateInstance(const XrInstanceCreateInfo* info, XrInstance* output) {
    if (output == nullptr) {
        return XR_ERROR_VALIDATION_FAILURE;
    }
    *output = XR_NULL_HANDLE;
    if (info == nullptr || info->type != XR_TYPE_INSTANCE_CREATE_INFO || info->createFlags != 0
        || info->applicationInfo.applicationName[0] == '\0'
        || std::memchr(info->applicationInfo.applicationName, '\0', XR_MAX_APPLICATION_NAME_SIZE) == nullptr
        || std::memchr(info->applicationInfo.engineName, '\0', XR_MAX_ENGINE_NAME_SIZE) == nullptr
        || (info->enabledApiLayerCount != 0 && info->enabledApiLayerNames == nullptr)
        || (info->enabledExtensionCount != 0 && info->enabledExtensionNames == nullptr)) {
        return XR_ERROR_VALIDATION_FAILURE;
    }
    const auto version = info->applicationInfo.apiVersion;
    if (XR_VERSION_MAJOR(version) != 1 || XR_VERSION_MINOR(version) != 0) {
        return XR_ERROR_API_VERSION_UNSUPPORTED;
    }
    if (info->enabledExtensionCount != 0) {
        return XR_ERROR_EXTENSION_NOT_PRESENT;
    }

    // Layer names and chains are owned by the loader. This runtime advertises
    // no extensions and consumes only fields from the known core structures.
    std::lock_guard lock(instance_mutex);
    const auto slot = std::ranges::find_if(instances, [](const Instance& instance) {
        return instance.id == XR_NULL_HANDLE;
    });
    if (slot == instances.end() || next_handle == std::numeric_limits<std::intptr_t>::max()) {
        return XR_ERROR_LIMIT_REACHED;
    }
    // Opaque process-local handle. It is never dereferenced or reused.
    slot->id = reinterpret_cast<XrInstance>(next_handle++);
    *output = slot->id;
    return XR_SUCCESS;
}

XrResult XRAPI_CALL DestroyInstance(XrInstance handle) {
    std::lock_guard lock(instance_mutex);
    auto* instance = find_instance(handle);
    if (instance == nullptr) {
        return XR_ERROR_HANDLE_INVALID;
    }
    *instance = {};
    return XR_SUCCESS;
}

XrResult XRAPI_CALL GetInstanceProperties(XrInstance handle, XrInstanceProperties* properties) {
    if (!active(handle)) {
        return XR_ERROR_HANDLE_INVALID;
    }
    if (properties == nullptr || properties->type != XR_TYPE_INSTANCE_PROPERTIES) {
        return XR_ERROR_VALIDATION_FAILURE;
    }
    static_assert(runtime_name.size() < XR_MAX_RUNTIME_NAME_SIZE);
    properties->runtimeVersion = XR_MAKE_VERSION(0, 1, 0);
    std::memcpy(properties->runtimeName, runtime_name.data(), runtime_name.size() + 1);
    return XR_SUCCESS;
}

XrResult XRAPI_CALL PollEvent(XrInstance handle, XrEventDataBuffer* buffer) {
    if (!active(handle)) {
        return XR_ERROR_HANDLE_INVALID;
    }
    if (buffer == nullptr || buffer->type != XR_TYPE_EVENT_DATA_BUFFER) {
        return XR_ERROR_VALIDATION_FAILURE;
    }
    return XR_EVENT_UNAVAILABLE;
}

XrResult XRAPI_CALL ResultToString(XrInstance handle, XrResult value, char* buffer) {
    if (!active(handle)) {
        return XR_ERROR_HANDLE_INVALID;
    }
    if (buffer == nullptr) {
        return XR_ERROR_VALIDATION_FAILURE;
    }
    switch (value) {
#define ASVR_ENUM_TEXT(name, number) \
    case name: std::snprintf(buffer, XR_MAX_RESULT_STRING_SIZE, "%s", #name); break;
        XR_LIST_ENUM_XrResult(ASVR_ENUM_TEXT)
    default:
        std::snprintf(buffer, XR_MAX_RESULT_STRING_SIZE, "XR_UNKNOWN_%s_%d",
                      value >= 0 ? "SUCCESS" : "FAILURE", value);
        break;
    }
    return XR_SUCCESS;
}

XrResult XRAPI_CALL StructureTypeToString(XrInstance handle, XrStructureType value, char* buffer) {
    if (!active(handle)) {
        return XR_ERROR_HANDLE_INVALID;
    }
    if (buffer == nullptr) {
        return XR_ERROR_VALIDATION_FAILURE;
    }
    switch (value) {
#undef ASVR_ENUM_TEXT
#define ASVR_ENUM_TEXT(name, number) \
    case name: std::snprintf(buffer, XR_MAX_STRUCTURE_NAME_SIZE, "%s", #name); break;
        XR_LIST_ENUM_XrStructureType(ASVR_ENUM_TEXT)
#undef ASVR_ENUM_TEXT
    default:
        std::snprintf(buffer, XR_MAX_STRUCTURE_NAME_SIZE, "XR_UNKNOWN_STRUCTURE_TYPE_%d", value);
        break;
    }
    return XR_SUCCESS;
}

XrResult XRAPI_CALL GetSystem(XrInstance handle, const XrSystemGetInfo* info, XrSystemId* system) {
    if (!active(handle)) {
        return XR_ERROR_HANDLE_INVALID;
    }
    if (info == nullptr || info->type != XR_TYPE_SYSTEM_GET_INFO || system == nullptr) {
        return XR_ERROR_VALIDATION_FAILURE;
    }
    *system = XR_NULL_SYSTEM_ID;
    return info->formFactor == XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY
        ? XR_ERROR_FORM_FACTOR_UNAVAILABLE : XR_ERROR_FORM_FACTOR_UNSUPPORTED;
}

XrResult XRAPI_CALL CreateSession(XrInstance handle, const XrSessionCreateInfo* info, XrSession* session) {
    if (!active(handle)) {
        return XR_ERROR_HANDLE_INVALID;
    }
    if (info == nullptr || info->type != XR_TYPE_SESSION_CREATE_INFO || session == nullptr) {
        return XR_ERROR_VALIDATION_FAILURE;
    }
    *session = XR_NULL_HANDLE;
    return XR_ERROR_SYSTEM_INVALID;
}

XrResult XRAPI_CALL StringToPath(XrInstance handle, const char* input, XrPath* output) {
    if (input == nullptr || output == nullptr) {
        return XR_ERROR_VALIDATION_FAILURE;
    }
    std::lock_guard lock(instance_mutex);
    auto* instance = find_instance(handle);
    if (instance == nullptr) {
        return XR_ERROR_HANDLE_INVALID;
    }
    const std::string_view text(input, strnlen(input, XR_MAX_PATH_LENGTH));
    if (!valid_path(text)) {
        return XR_ERROR_PATH_FORMAT_INVALID;
    }
    const auto match = std::ranges::find_if(instance->paths, [&](const auto& entry) {
        return entry.second == text;
    });
    if (match != instance->paths.end()) {
        *output = match->first;
        return XR_SUCCESS;
    }
    if (instance->paths.size() == max_paths || next_path == std::numeric_limits<XrPath>::max()) {
        return XR_ERROR_PATH_COUNT_EXCEEDED;
    }
    try {
        instance->paths.emplace_back(next_path, std::string(text));
    } catch (const std::bad_alloc&) {
        return XR_ERROR_OUT_OF_MEMORY;
    }
    *output = next_path++;
    return XR_SUCCESS;
}

XrResult XRAPI_CALL PathToString(XrInstance handle, XrPath path, std::uint32_t capacity,
                                std::uint32_t* count, char* buffer) {
    if (count == nullptr || (capacity != 0 && buffer == nullptr)) {
        return XR_ERROR_VALIDATION_FAILURE;
    }
    std::lock_guard lock(instance_mutex);
    auto* instance = find_instance(handle);
    if (instance == nullptr) {
        return XR_ERROR_HANDLE_INVALID;
    }
    const auto found = std::ranges::find_if(instance->paths, [&](const auto& entry) {
        return entry.first == path;
    });
    if (found == instance->paths.end()) {
        return XR_ERROR_PATH_INVALID;
    }
    *count = static_cast<std::uint32_t>(found->second.size() + 1);
    if (capacity == 0) {
        return XR_SUCCESS;
    }
    if (capacity < *count) {
        return XR_ERROR_SIZE_INSUFFICIENT;
    }
    std::memcpy(buffer, found->second.c_str(), *count);
    return XR_SUCCESS;
}

template <typename Function>
struct Unavailable;

template <typename Handle, typename... Args>
struct Unavailable<XrResult (XRAPI_PTR*)(Handle, Args...)> {
    static XrResult XRAPI_CALL call(Handle handle, Args...) {
        if constexpr (std::is_same_v<Handle, XrInstance>) {
            return active(handle) ? XR_ERROR_FUNCTION_UNSUPPORTED : XR_ERROR_HANDLE_INVALID;
        } else {
            return XR_ERROR_HANDLE_INVALID;
        }
    }
};

template <typename Function>
struct NoSystem;

template <typename... Args>
struct NoSystem<XrResult (XRAPI_PTR*)(XrInstance, XrSystemId, Args...)> {
    static XrResult XRAPI_CALL call(XrInstance handle, XrSystemId, Args...) {
        return active(handle) ? XR_ERROR_SYSTEM_INVALID : XR_ERROR_HANDLE_INVALID;
    }
};

XrResult XRAPI_CALL dispatch_instance(
    XrInstance handle, const char* name, PFN_xrVoidFunction* function) {
    if (function == nullptr) {
        return XR_ERROR_VALIDATION_FAILURE;
    }
    *function = nullptr;
    if (name == nullptr) {
        return XR_ERROR_VALIDATION_FAILURE;
    }
    PFN_xrGetInstanceProcAddr delegated{};
    {
        std::lock_guard lock(loader_mutex);
        loader_started = true;
        delegated = backend.dispatch;
    }
    if (delegated != nullptr) {
        try {
            const auto result = delegated(handle, name, function);
            if (result != XR_SUCCESS) {
                *function = nullptr;
                return result;
            }
            return *function != nullptr ? XR_SUCCESS : XR_ERROR_FUNCTION_UNSUPPORTED;
        } catch (...) {
            *function = nullptr;
            return XR_ERROR_RUNTIME_FAILURE;
        }
    }
    if (handle != XR_NULL_HANDLE && !active(handle)) {
        return XR_ERROR_HANDLE_INVALID;
    }

#define ASVR_RESOLVE(api, implementation) \
    if (std::strcmp(name, "xr" #api) == 0) { \
        PFN_xr##api result = implementation; \
        *function = reinterpret_cast<PFN_xrVoidFunction>(result); \
        return XR_SUCCESS; \
    }
    ASVR_RESOLVE(GetInstanceProcAddr, dispatch_instance)
    ASVR_RESOLVE(EnumerateApiLayerProperties, EnumerateApiLayerProperties)
    ASVR_RESOLVE(EnumerateInstanceExtensionProperties, EnumerateInstanceExtensionProperties)
    ASVR_RESOLVE(CreateInstance, CreateInstance)
    if (handle == XR_NULL_HANDLE) {
        return XR_ERROR_HANDLE_INVALID;
    }

    ASVR_RESOLVE(DestroyInstance, DestroyInstance)
    ASVR_RESOLVE(GetInstanceProperties, GetInstanceProperties)
    ASVR_RESOLVE(PollEvent, PollEvent)
    ASVR_RESOLVE(ResultToString, ResultToString)
    ASVR_RESOLVE(StructureTypeToString, StructureTypeToString)
    ASVR_RESOLVE(GetSystem, GetSystem)
    ASVR_RESOLVE(CreateSession, CreateSession)
    ASVR_RESOLVE(StringToPath, StringToPath)
    ASVR_RESOLVE(PathToString, PathToString)
    ASVR_RESOLVE(GetSystemProperties, NoSystem<PFN_xrGetSystemProperties>::call)
    ASVR_RESOLVE(EnumerateEnvironmentBlendModes, NoSystem<PFN_xrEnumerateEnvironmentBlendModes>::call)
    ASVR_RESOLVE(EnumerateViewConfigurations, NoSystem<PFN_xrEnumerateViewConfigurations>::call)
    ASVR_RESOLVE(GetViewConfigurationProperties, NoSystem<PFN_xrGetViewConfigurationProperties>::call)
    ASVR_RESOLVE(EnumerateViewConfigurationViews, NoSystem<PFN_xrEnumerateViewConfigurationViews>::call)

    // Loader dispatch tables expect the core 1.0 names. Unavailable session,
    // swapchain and action calls must return a failure rather than a null slot.
#define ASVR_UNAVAILABLE(api, version) ASVR_RESOLVE(api, Unavailable<PFN_xr##api>::call)
    XR_LIST_FUNCTIONS_XR_VERSION_1_0(ASVR_UNAVAILABLE)
#undef ASVR_UNAVAILABLE
#undef ASVR_RESOLVE
    return XR_ERROR_FUNCTION_UNSUPPORTED;
}

} // namespace

ASVR_EXPORT XRAPI_ATTR XrResult XRAPI_CALL xrGetInstanceProcAddr(
    XrInstance handle, const char* name, PFN_xrVoidFunction* function) {
    return dispatch_instance(handle, name, function);
}

ASVR_EXPORT XRAPI_ATTR XrResult XRAPI_CALL xrNegotiateLoaderRuntimeInterface(
    const XrNegotiateLoaderInfo* info, XrNegotiateRuntimeRequest* request) {
    std::lock_guard lock(loader_mutex);
    const auto result = steamvr_cloud::abi::negotiate_runtime(
        info, request, backend.minimum, backend.maximum, dispatch_instance);
    if (result == XR_SUCCESS) {
        loader_started = true;
    }
    return result;
}

XrResult XRAPI_CALL ASVR_InstallOpenXRBackend(XrVersion minimum, XrVersion maximum,
                                             PFN_xrGetInstanceProcAddr dispatch) {
    if (dispatch == nullptr || dispatch == xrGetInstanceProcAddr || dispatch == dispatch_instance
        || XR_VERSION_MAJOR(minimum) != 1 || XR_VERSION_MAJOR(maximum) != 1 || maximum < minimum) {
        return XR_ERROR_VALIDATION_FAILURE;
    }
    std::lock_guard lock(loader_mutex);
    if (loader_started || backend.dispatch != nullptr) {
        return XR_ERROR_CALL_ORDER_INVALID;
    }
    backend = {minimum, maximum, dispatch};
    return XR_SUCCESS;
}
