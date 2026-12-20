#pragma once

#include <steamvr_cloud/settings_ui/model.hpp>

namespace steamvr_cloud::settings_ui {

struct HitRect {
    int x{};
    int y{};
    int width{};
    int height{};
    [[nodiscard]] bool contains(int px, int py) const noexcept;
};

enum class OverlayAction : std::uint8_t { video, pico, advanced, previous, next, focus_text, press };

struct OverlayItem {
    HitRect rect;
    std::string text;
    bool interactive{};
    bool focused{};
    OverlayAction action{};
    Control control{};
    std::size_t index{};
};

struct OverlayFrame {
    int width{};
    int content_height{};
    std::vector<OverlayItem> items;
};

// The existing overlay host draws the surface and maps its pointer to pixels.
// Route, actions and drafts are shared with the desktop controller.
class Overlay final {
public:
    explicit Overlay(Controller& controller) : controller_(controller) {}
    [[nodiscard]] OverlayFrame frame(int width) const;
    [[nodiscard]] std::optional<Request> click(int width, int x, int y);
    [[nodiscard]] bool replace_text(std::string_view value);
    void blur() noexcept { focused_.reset(); }

private:
    Controller& controller_;
    std::optional<Control> focused_;
};

} // namespace steamvr_cloud::settings_ui
