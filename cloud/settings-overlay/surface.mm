#import <Foundation/Foundation.h>
#import <CoreGraphics/CoreGraphics.h>
#import <CoreText/CoreText.h>
#import <IOKit/IOReturn.h>

#include <steamvr_cloud/settings_overlay/surface.hpp>

#include <utility>

namespace steamvr_cloud::settings_overlay {
namespace {

constexpr std::uint32_t bgra = 0x42475241;

IOSurfaceRef create_surface(int width, int height) {
    const auto row_bytes = IOSurfaceAlignProperty(kIOSurfaceBytesPerRow, std::size_t{4} * width);
    NSDictionary* properties = @{
        (__bridge NSString*)kIOSurfaceWidth: @(width),
        (__bridge NSString*)kIOSurfaceHeight: @(height),
        (__bridge NSString*)kIOSurfaceBytesPerElement: @4,
        (__bridge NSString*)kIOSurfaceBytesPerRow: @(row_bytes),
        (__bridge NSString*)kIOSurfacePixelFormat: @(bgra),
    };
    return IOSurfaceCreate((__bridge CFDictionaryRef)properties);
}

bool draw(IOSurfaceRef surface, const settings_ui::OverlayFrame& frame, Viewport viewport) {
    const auto colorspace = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    if (colorspace == nullptr) {
        return false;
    }
    const auto bitmap = CGBitmapContextCreate(IOSurfaceGetBaseAddress(surface),
        frame.width, viewport.height, 8, IOSurfaceGetBytesPerRow(surface), colorspace,
        static_cast<CGBitmapInfo>(kCGImageAlphaPremultipliedFirst) | kCGBitmapByteOrder32Little);
    CGColorSpaceRelease(colorspace);
    if (bitmap == nullptr) {
        return false;
    }
    const auto font = CTFontCreateWithName(CFSTR("Helvetica"), 16, nullptr);
    if (font == nullptr) {
        CGContextRelease(bitmap);
        return false;
    }
    NSDictionary* style = @{
        (__bridge NSString*)kCTFontAttributeName: (__bridge id)font,
        (__bridge NSString*)kCTForegroundColorFromContextAttributeName: @YES,
    };
    CGContextSetRGBFillColor(bitmap, 0.067, 0.085, 0.124, 1.0);
    CGContextFillRect(bitmap, CGRectMake(0, 0, frame.width, viewport.height));
    for (const auto& item : frame.items) {
        const auto& field = item.rect;
        const auto y = field.y - viewport.scroll_y;
        if (y >= viewport.height || y + field.height <= 0) {
            continue;
        }
        const auto rect = CGRectMake(field.x, viewport.height - y - field.height,
                                     field.width, field.height);
        if (item.interactive) {
            if (item.focused) {
                CGContextSetRGBFillColor(bitmap, 0.35, 0.27, 0.82, 1.0);
            } else {
                CGContextSetRGBFillColor(bitmap, 0.15, 0.19, 0.27, 1.0);
            }
            CGContextFillRect(bitmap, rect);
        }
        auto* text = [[NSString alloc] initWithBytes:item.text.data() length:item.text.size()
                                           encoding:NSUTF8StringEncoding];
        if (!text || text.length == 0) {
            continue;
        }
        const auto attributed = [[NSAttributedString alloc] initWithString:text attributes:style];
        const auto line = CTLineCreateWithAttributedString((__bridge CFAttributedStringRef)attributed);
        if (line == nullptr) {
            continue;
        }
        const auto inset = item.interactive ? 8.0 : 0.0;
        const auto baseline = CGRectGetMidY(rect) - (CTFontGetAscent(font) - CTFontGetDescent(font)) / 2;
        CGContextSaveGState(bitmap);
        CGContextClipToRect(bitmap, rect);
        CGContextSetRGBFillColor(bitmap, 0.93, 0.95, 1.0, 1.0);
        CGContextSetTextMatrix(bitmap, CGAffineTransformIdentity);
        CGContextSetTextPosition(bitmap, CGRectGetMinX(rect) + inset, baseline);
        CTLineDraw(line, bitmap);
        CGContextRestoreGState(bitmap);
        CFRelease(line);
    }
    CGContextFlush(bitmap);
    CFRelease(font);
    CGContextRelease(bitmap);
    return true;
}

} // namespace

Surface::~Surface() {
    if (surface_ != nullptr) {
        CFRelease(surface_);
    }
}

Surface::Surface(Surface&& other) noexcept : surface_(std::exchange(other.surface_, nullptr)) {}

std::optional<Surface> Surface::render(
    const settings_ui::OverlayFrame& frame, Viewport viewport, Error& error) {
    error = Error::none;
    if (!valid_layout(frame, viewport)) {
        error = Error::invalid_layout;
        return std::nullopt;
    }
    Surface output(create_surface(frame.width, viewport.height));
    if (output.surface_ == nullptr) {
        error = Error::allocation;
        return std::nullopt;
    }
    if (IOSurfaceLock(output.surface_, 0, nullptr) != kIOReturnSuccess) {
        error = Error::lock;
        return std::nullopt;
    }
    bool drew;
    @autoreleasepool {
        drew = draw(output.surface_, frame, viewport);
    }
    if (IOSurfaceUnlock(output.surface_, 0, nullptr) != kIOReturnSuccess) {
        error = Error::unlock;
        return std::nullopt;
    }
    if (!drew) {
        error = Error::draw;
        return std::nullopt;
    }
    return output;
}

} // namespace steamvr_cloud::settings_overlay
