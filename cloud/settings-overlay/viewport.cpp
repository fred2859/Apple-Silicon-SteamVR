#include <steamvr_cloud/settings_overlay/viewport.hpp>

#include <algorithm>

namespace steamvr_cloud::settings_overlay {
namespace {

constexpr int max_width = 4096;
constexpr int max_surface_height = 4096;
constexpr int max_content_height = 16'384;
constexpr std::size_t max_items = 512;
constexpr std::size_t max_text = 1024;

bool valid_viewport(int width, Viewport viewport) noexcept {
    return width > 0 && width <= max_width && viewport.height > 0
        && viewport.height <= max_surface_height && viewport.scroll_y >= 0
        && viewport.scroll_y < max_content_height;
}

} // namespace

bool valid_layout(const settings_ui::OverlayFrame& frame, Viewport viewport) noexcept {
    if (!valid_viewport(frame.width, viewport) || frame.content_height <= 0
        || frame.content_height > max_content_height
        || viewport.scroll_y > std::max(0, frame.content_height - viewport.height)
        || frame.items.size() > max_items) {
        return false;
    }

    return std::ranges::all_of(frame.items, [&](const auto& item) {
        const auto& rect = item.rect;
        return rect.x >= 0 && rect.y >= 0 && rect.width > 0 && rect.height > 0
            && rect.x <= frame.width && rect.width <= frame.width - rect.x
            && rect.y <= frame.content_height && rect.height <= frame.content_height - rect.y
            && item.text.size() <= max_text && item.text.find('\0') == std::string::npos;
    });
}

std::optional<Point> content_point(int width, Viewport viewport, Point pixel) noexcept {
    if (!valid_viewport(width, viewport) || pixel.x < 0 || pixel.x >= width
        || pixel.y < 0 || pixel.y >= viewport.height) {
        return std::nullopt;
    }
    return Point{pixel.x, viewport.scroll_y + pixel.y};
}

} // namespace steamvr_cloud::settings_overlay
