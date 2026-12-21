#pragma once

#include <steamvr_cloud/settings_overlay/viewport.hpp>

#if !defined(__APPLE__) || !defined(__aarch64__)
#error The IOSurface overlay renderer requires macOS on Apple silicon.
#endif

#include <IOSurface/IOSurface.h>

namespace steamvr_cloud::settings_overlay {

enum class Error { none, invalid_layout, allocation, lock, draw, unlock };

// Owns an immutable render snapshot. Hold it until the compositor has
// acknowledged that it no longer reads the corresponding surface.
class Surface {
public:
    ~Surface();
    Surface(Surface&& other) noexcept;
    Surface& operator=(Surface&&) = delete;
    Surface(const Surface&) = delete;
    Surface& operator=(const Surface&) = delete;

    [[nodiscard]] static std::optional<Surface> render(
        const settings_ui::OverlayFrame& frame, Viewport viewport, Error& error);
    [[nodiscard]] IOSurfaceRef get() const noexcept { return surface_; }

private:
    explicit Surface(IOSurfaceRef surface) noexcept : surface_(surface) {}
    IOSurfaceRef surface_;
};

} // namespace steamvr_cloud::settings_overlay
