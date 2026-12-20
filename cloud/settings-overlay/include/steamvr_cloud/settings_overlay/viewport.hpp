#pragma once

#include <steamvr_cloud/settings_ui/overlay.hpp>

namespace steamvr_cloud::settings_overlay {

struct Viewport {
    int height{};
    int scroll_y{};
};

struct Point {
    int x{};
    int y{};
    friend bool operator==(const Point&, const Point&) = default;
};

[[nodiscard]] bool valid_layout(const settings_ui::OverlayFrame& frame, Viewport viewport) noexcept;

// Maps a top-left-origin surface coordinate back into Overlay::click space.
[[nodiscard]] std::optional<Point> content_point(int width, Viewport viewport, Point pixel) noexcept;

} // namespace steamvr_cloud::settings_overlay
