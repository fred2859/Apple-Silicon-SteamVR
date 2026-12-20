#import <Foundation/Foundation.h>
#import <IOKit/IOReturn.h>

#include <steamvr_cloud/settings_overlay/surface.hpp>

#include <cassert>
#include <cstring>

using namespace steamvr_cloud::settings_overlay;
using steamvr_cloud::settings_ui::OverlayFrame;

namespace {

std::uint32_t pixel(IOSurfaceRef surface, std::size_t x, std::size_t y) {
    assert(IOSurfaceLock(surface, kIOSurfaceLockReadOnly, nullptr) == kIOReturnSuccess);
    const auto* bytes = static_cast<const std::byte*>(IOSurfaceGetBaseAddress(surface));
    std::uint32_t value{};
    std::memcpy(&value, bytes + y * IOSurfaceGetBytesPerRow(surface) + 4 * x, sizeof(value));
    assert(IOSurfaceUnlock(surface, kIOSurfaceLockReadOnly, nullptr) == kIOReturnSuccess);
    return value;
}

} // namespace

int main() {
    @autoreleasepool {
        OverlayFrame frame{640, 300, {{{30, 120, 110, 48}, "Advanced", true, true}}};
        Error error{};
        assert(!Surface::render(frame, {0, 0}, error) && error == Error::invalid_layout);
        auto first = Surface::render(frame, {200, 40}, error);
        assert(first && error == Error::none);
        auto surface = first->get();
        assert(IOSurfaceGetWidth(surface) == 640 && IOSurfaceGetHeight(surface) == 200);
        assert(IOSurfaceGetPixelFormat(surface) == 0x42475241);

        // This pixel is within the control away from its label, even if a
        // consumer chooses a bottom-left texture coordinate convention.
        const auto focused = pixel(surface, 130, 96);
        const auto background = pixel(surface, 3, 3);
        assert(focused != background);

        frame.items.front().focused = false;
        auto second = Surface::render(frame, {200, 40}, error);
        assert(second && IOSurfaceGetID(second->get()) != IOSurfaceGetID(surface));
        assert(pixel(second->get(), 130, 96) != focused);
        assert(pixel(surface, 130, 96) == focused);
    }
}
