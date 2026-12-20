#define XR_EXTENSION_PROTOTYPES
#include "openxr_negotiation.hpp"

#include <cassert>
#include <type_traits>

using steamvr_cloud::abi::negotiate_runtime;

static_assert(std::is_same_v<PFN_xrNegotiateLoaderRuntimeInterface,
                            decltype(&xrNegotiateLoaderRuntimeInterface)>);
static_assert(std::is_same_v<PFN_xrNegotiateLoaderApiLayerInterface,
                            decltype(&xrNegotiateLoaderApiLayerInterface)>);
static_assert(std::is_same_v<PFN_xrCreateApiLayerInstance, decltype(&xrCreateApiLayerInstance)>);

namespace {

XrResult XRAPI_CALL test_dispatch(XrInstance instance, const char*, PFN_xrVoidFunction* function) {
    assert(instance == XR_NULL_HANDLE);
    *function = nullptr;
    return XR_ERROR_FUNCTION_UNSUPPORTED;
}

constexpr XrVersion v1_0 = XR_MAKE_VERSION(1, 0, 0);
constexpr XrVersion v1_1 = XR_MAKE_VERSION(1, 1, 0);
constexpr XrVersion v1_1_patch = XR_MAKE_VERSION(1, 1, 9);
constexpr XrVersion v2_0 = XR_MAKE_VERSION(2, 0, 0);

constexpr XrNegotiateLoaderInfo loader() {
    return {XR_LOADER_INTERFACE_STRUCT_LOADER_INFO, XR_LOADER_INFO_STRUCT_VERSION,
            sizeof(XrNegotiateLoaderInfo), 1, 1, v1_0, v1_1};
}

constexpr XrNegotiateRuntimeRequest request() {
    return {XR_LOADER_INTERFACE_STRUCT_RUNTIME_REQUEST, XR_RUNTIME_INFO_STRUCT_VERSION,
            sizeof(XrNegotiateRuntimeRequest), 0, 0, nullptr};
}

void expect_failure(const XrNegotiateLoaderInfo* info, XrNegotiateRuntimeRequest* output,
                    XrVersion minimum = v1_0, XrVersion maximum = v1_1_patch,
                    PFN_xrGetInstanceProcAddr dispatch = test_dispatch) {
    const auto old = output == nullptr ? request() : *output;
    assert(negotiate_runtime(info, output, minimum, maximum, dispatch)
           == XR_ERROR_INITIALIZATION_FAILED);
    if (output != nullptr) {
        assert(output->runtimeInterfaceVersion == old.runtimeInterfaceVersion);
        assert(output->runtimeApiVersion == old.runtimeApiVersion);
        assert(output->getInstanceProcAddr == old.getInstanceProcAddr);
    }
}

} // namespace

int main() {
    auto info = loader();
    auto output = request();
    assert(negotiate_runtime(&info, &output, v1_0, v1_1_patch, test_dispatch) == XR_SUCCESS);
    assert(output.runtimeInterfaceVersion == XR_CURRENT_LOADER_RUNTIME_VERSION);
    assert(output.runtimeApiVersion == v1_1);
    PFN_xrVoidFunction function{};
    assert(output.getInstanceProcAddr(XR_NULL_HANDLE, "test", &function)
           == XR_ERROR_FUNCTION_UNSUPPORTED);
    assert(function == nullptr);

    info.maxApiVersion = v2_0;
    assert(negotiate_runtime(&info, &output, v1_0, v1_1_patch, test_dispatch) == XR_SUCCESS);
    assert(output.runtimeApiVersion == v1_1_patch);
    info.minApiVersion = v2_0;
    expect_failure(&info, &output);

    info = loader();
    expect_failure(&info, &output, v1_1, v1_0);
    expect_failure(&info, &output, 0, v1_1);
    expect_failure(&info, &output, v1_0, v1_1, nullptr);
    expect_failure(&info, nullptr);
    expect_failure(nullptr, &output);

    info.structType = XR_LOADER_INTERFACE_STRUCT_API_LAYER_REQUEST;
    expect_failure(&info, &output);
    info = loader();
    --info.structSize;
    expect_failure(&info, &output);
    info = loader();
    info.minInterfaceVersion = 2;
    expect_failure(&info, &output);
    info = loader();
    info.maxInterfaceVersion = 0;
    expect_failure(&info, &output);
    info = loader();
    info.structVersion += 1;
    expect_failure(&info, &output);

    info = loader();
    output.structVersion += 1;
    expect_failure(&info, &output);
    output = request();
    ++output.structSize;
    expect_failure(&info, &output);
    output = request();
    output.structType = XR_LOADER_INTERFACE_STRUCT_API_LAYER_REQUEST;
    expect_failure(&info, &output);
}
