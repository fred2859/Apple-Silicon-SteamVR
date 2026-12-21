#include <steamvr_cloud/settings_ui/overlay.hpp>

#include <algorithm>

namespace steamvr_cloud::settings_ui {

bool HitRect::contains(int px, int py) const noexcept {
    return px >= x && py >= y && px - x < width && py - y < height;
}

OverlayFrame Overlay::frame(int width) const {
    constexpr int inset = 24;
    constexpr int line = 42;
    constexpr int arrow = 38;
    width = std::clamp(width, 560, 1600);
    const auto form = controller_.form();
    OverlayFrame result{width, 0, {}};
    const auto add = [&](HitRect rect, std::string text, bool interactive = false,
                         bool focused = false, OverlayAction action = {}, Control control = {},
                         std::size_t index = 0) {
        result.items.push_back({rect, std::move(text), interactive, focused, action, control, index});
    };
    add({inset, inset, width - 2 * inset, line}, form.route);
    int y = inset + line;
    add({inset, y, 118, line}, "Per-app Video", true, form.page == Page::video, OverlayAction::video);
    add({inset + 126, y, 132, line}, "PICO Connect", true, form.page == Page::pico_connect, OverlayAction::pico);
    if (form.page == Page::video) {
        add({width - inset - 132, y, 132, line}, "Advanced", true, form.advanced, OverlayAction::advanced);
    }
    y += line + 12;
    if (!form.state.empty()) {
        add({inset, y, width - 2 * inset, line}, form.state);
        y += line;
    }
    const int value_x = width / 2;
    const int value_width = width - value_x - inset;
    for (const auto& field : form.fields) {
        if (field.widget == Widget::button) {
            add({value_x, y, value_width, line - 4}, field.label, field.enabled, false,
                OverlayAction::press, field.control);
        } else {
            add({inset, y, value_x - inset - 8, line - 4}, field.label);
            if (field.widget == Widget::number || field.widget == Widget::readback) {
                add({value_x, y, value_width, line - 4}, field.value,
                    field.widget == Widget::number && field.enabled, focused_ == field.control,
                    OverlayAction::focus_text, field.control);
            } else if (field.options.empty()) {
                add({value_x, y, value_width, line - 4}, "Awaiting capabilities");
            } else {
                const auto count = field.options.size();
                const auto previous = field.selected ? (*field.selected + count - 1) % count : 0;
                const auto next = field.selected ? (*field.selected + 1) % count : 0;
                add({value_x, y, arrow, line - 4}, "‹", field.enabled, false,
                    OverlayAction::previous, field.control, previous);
                add({value_x + arrow + 6, y, value_width - 2 * arrow - 12, line - 4},
                    field.selected ? field.options[*field.selected] : "Choose a value");
                add({width - inset - arrow, y, arrow, line - 4}, "›", field.enabled, false,
                    OverlayAction::next, field.control, next);
            }
        }
        y += line;
    }
    result.content_height = y + inset;
    return result;
}

std::optional<Request> Overlay::click(int width, int x, int y) {
    const auto current = frame(width);
    const auto item = std::find_if(current.items.begin(), current.items.end(), [&](const auto& button) {
        return button.interactive && button.rect.contains(x, y);
    });
    blur();
    if (item == current.items.end()) {
        return std::nullopt;
    }
    switch (item->action) {
    case OverlayAction::video:
        controller_.set_page(Page::video);
        break;
    case OverlayAction::pico:
        controller_.set_page(Page::pico_connect);
        break;
    case OverlayAction::advanced:
        controller_.set_advanced(!controller_.form().advanced);
        break;
    case OverlayAction::previous:
    case OverlayAction::next:
        return controller_.choose(item->control, item->index);
    case OverlayAction::focus_text:
        focused_ = item->control;
        break;
    case OverlayAction::press:
        return controller_.press(item->control);
    }
    return std::nullopt;
}

bool Overlay::replace_text(std::string_view value) {
    return focused_ && controller_.edit(*focused_, value);
}

} // namespace steamvr_cloud::settings_ui
