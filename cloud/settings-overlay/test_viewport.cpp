#include <steamvr_cloud/settings_overlay/viewport.hpp>

#include <cassert>
#include <limits>

using namespace steamvr_cloud::settings_overlay;
using steamvr_cloud::settings_ui::OverlayFrame;

int main() {
    OverlayFrame frame{640, 800, {{{20, 20, 220, 42}, "Advanced"},
                                  {{20, 700, 220, 42}, "Physics rate"}}};
    const Viewport viewport{480, 300};
    assert(valid_layout(frame, viewport));
    assert((content_point(frame.width, viewport, {24, 405}) == Point{24, 705}));
    assert(!content_point(frame.width, viewport, {640, 400}));
    assert(!content_point(frame.width, viewport, {0, 480}));
    assert(!content_point(frame.width, viewport, {0, -1}));
    assert(!valid_layout(frame, {480, 321}));
    assert(!valid_layout(frame, {480, -1}));
    assert(!valid_layout(frame, {4200, 0}));
    assert(valid_layout(frame, {900, 0}));

    frame.items[0].rect.width = std::numeric_limits<int>::max();
    assert(!valid_layout(frame, viewport));
    frame.items[0].rect.width = 220;
    frame.items[0].text = std::string(1025, 'X');
    assert(!valid_layout(frame, viewport));
    frame.items[0].text = std::string("x\0y", 3);
    assert(!valid_layout(frame, viewport));
    frame.items.clear();
    assert(valid_layout(frame, viewport));
}
