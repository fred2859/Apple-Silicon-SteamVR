#pragma once

#if defined(__APPLE__) && defined(__MACH__)

#include <IOSurface/IOSurface.h>
#include <mach/mach.h>

namespace steamvr_cloud::core {

// Owns one local reference to an IOSurface Mach send right.
class IOSurfaceSendRight {
public:
    IOSurfaceSendRight() noexcept = default;
    ~IOSurfaceSendRight();
    IOSurfaceSendRight(IOSurfaceSendRight&& other) noexcept;
    IOSurfaceSendRight& operator=(IOSurfaceSendRight&& other) noexcept;
    IOSurfaceSendRight(const IOSurfaceSendRight&) = delete;
    IOSurfaceSendRight& operator=(const IOSurfaceSendRight&) = delete;

    [[nodiscard]] static IOSurfaceSendRight export_surface(IOSurfaceRef surface) noexcept;
    // Use only for a send right already owned by this task.
    [[nodiscard]] static IOSurfaceSendRight adopt(mach_port_t right) noexcept;
    // The returned surface reference is separately owned. Release it with CFRelease.
    [[nodiscard]] IOSurfaceRef lookup_surface() const noexcept;
    [[nodiscard]] mach_port_t get() const noexcept { return port_; }
    [[nodiscard]] explicit operator bool() const noexcept { return MACH_PORT_VALID(port_); }
    [[nodiscard]] mach_port_t release() noexcept;

private:
    explicit IOSurfaceSendRight(mach_port_t right) noexcept : port_(right) {}
    void reset() noexcept;

    mach_port_t port_{MACH_PORT_NULL};
};

} // namespace steamvr_cloud::core

#endif
