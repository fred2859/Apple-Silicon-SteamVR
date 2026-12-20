#include <steamvr_cloud/core/iosurface_right.hpp>

#if defined(__APPLE__) && defined(__MACH__)

#include <utility>

namespace steamvr_cloud::core {

IOSurfaceSendRight::~IOSurfaceSendRight() {
    reset();
}

IOSurfaceSendRight::IOSurfaceSendRight(IOSurfaceSendRight&& other) noexcept
    : port_(other.release()) {}

IOSurfaceSendRight& IOSurfaceSendRight::operator=(IOSurfaceSendRight&& other) noexcept {
    if (this != &other) {
        reset();
        port_ = other.release();
    }
    return *this;
}

IOSurfaceSendRight IOSurfaceSendRight::export_surface(IOSurfaceRef surface) noexcept {
    if (surface == nullptr) {
        return {};
    }
    return adopt(IOSurfaceCreateMachPort(surface));
}

IOSurfaceSendRight IOSurfaceSendRight::adopt(mach_port_t right) noexcept {
    return IOSurfaceSendRight(right);
}

IOSurfaceRef IOSurfaceSendRight::lookup_surface() const noexcept {
    if (!MACH_PORT_VALID(port_)) {
        return nullptr;
    }
    return IOSurfaceLookupFromMachPort(port_);
}

mach_port_t IOSurfaceSendRight::release() noexcept {
    return std::exchange(port_, MACH_PORT_NULL);
}

void IOSurfaceSendRight::reset() noexcept {
    const auto right = release();
    // A send right that became a dead-name reference still needs deallocation.
    // The MACH_PORT_DEAD constant itself is not a task-local reference.
    if (MACH_PORT_VALID(right)) {
        (void)mach_port_deallocate(mach_task_self(), right);
    }
}

} // namespace steamvr_cloud::core

#endif
