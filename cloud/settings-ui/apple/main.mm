#import <AppKit/AppKit.h>

#include <steamvr_cloud/settings_ui/overlay.hpp>
#include <steamvr_cloud/settings_ui/preview.hpp>

#include <algorithm>
#include <memory>
#include <optional>

using steamvr_cloud::Route;
using namespace steamvr_cloud::settings_ui;

namespace {

NSString* ns_text(const std::string& text) {
    return [NSString stringWithUTF8String:text.c_str()] ?: @"";
}

NSTextField* caption(NSString* text, CGFloat size, NSFontWeight weight) {
    NSTextField* label = [NSTextField labelWithString:text];
    label.font = [NSFont systemFontOfSize:size weight:weight];
    return label;
}

NSColor* accent() {
    return [NSColor colorWithSRGBRed:0.34 green:0.30 blue:0.88 alpha:1.0];
}

} // namespace

@interface RCFlippedView : NSView
@end

@implementation RCFlippedView
- (BOOL)isFlipped { return YES; }
@end

@class RCWindow;

@interface RCOverlayView : RCFlippedView
@property(nonatomic, weak) RCWindow* host;
@end

@interface RCWindow : NSObject <NSApplicationDelegate, NSTextFieldDelegate>
- (OverlayFrame)overlayFrame:(int)width;
- (void)overlayPress:(NSPoint)point width:(int)width;
- (void)render;
- (void)send:(std::optional<Request>)request;
- (void)receive:(Reply)reply;
@end

@implementation RCOverlayView
- (void)drawRect:(NSRect)dirty {
    [NSColor.controlBackgroundColor setFill];
    NSRectFill(dirty);
    const auto scene = [self.host overlayFrame:static_cast<int>(NSWidth(self.bounds))];
    for (const auto& item : scene.items) {
        const auto& rect = item.rect;
        const NSRect box = NSMakeRect(rect.x, rect.y, rect.width, rect.height);
        if (!NSIntersectsRect(box, dirty)) {
            continue;
        }
        if (item.interactive) {
            NSColor* background = item.focused ? accent() : NSColor.quaternaryLabelColor;
            [background setFill];
            [[NSBezierPath bezierPathWithRoundedRect:box xRadius:7 yRadius:7] fill];
        }
        NSColor* textColor = item.interactive && item.focused ? NSColor.whiteColor : NSColor.labelColor;
        NSMutableParagraphStyle* paragraph = [[NSMutableParagraphStyle alloc] init];
        paragraph.lineBreakMode = NSLineBreakByTruncatingTail;
        const auto inset = item.interactive ? 9.0 : 0.0;
        const NSRect textBox = NSMakeRect(rect.x + inset, rect.y + 9, rect.width - 2 * inset, rect.height - 10);
        [ns_text(item.text) drawInRect:textBox withAttributes:@{
            NSFontAttributeName : [NSFont systemFontOfSize:14 weight:item.focused ? NSFontWeightSemibold : NSFontWeightRegular],
            NSForegroundColorAttributeName : textColor,
            NSParagraphStyleAttributeName : paragraph,
        }];
    }
}

- (void)mouseDown:(NSEvent*)event {
    const NSPoint point = [self convertPoint:event.locationInWindow fromView:nil];
    [self.host overlayPress:point width:static_cast<int>(NSWidth(self.bounds))];
}
@end

@implementation RCWindow {
    std::unique_ptr<PreviewOwner> _owner;
    Controller _controller;
    std::unique_ptr<Overlay> _overlay;
    RequestCallback _transport;
    NSWindow* _window;
    NSScrollView* _scroll;
    NSTextField* _heading;
    NSTextField* _previewError;
    NSTextField* _status;
    NSButton* _applyStream;
    NSButton* _advanced;
    NSPopUpButton* _routes;
    NSSegmentedControl* _pages;
    NSButton* _previewMode;
    BOOL _showOverlay;
}

- (void)applicationDidFinishLaunching:(NSNotification*)notification {
    (void)notification;
    NSArray<NSURL*>* folders = [[NSFileManager defaultManager]
        URLsForDirectory:NSApplicationSupportDirectory inDomains:NSUserDomainMask];
    NSURL* location = [folders.firstObject URLByAppendingPathComponent:@"Route Console Preview" isDirectory:YES];
    if (location.fileSystemRepresentation) {
        _owner = std::make_unique<PreviewOwner>(location.fileSystemRepresentation);
    }
    _overlay = std::make_unique<Overlay>(_controller);
    _transport = [thisOwner = _owner.get()](Request request, ReplyCallback reply) {
        if (thisOwner) {
            dispatch(Peer::settings_ui, *thisOwner, std::move(request), std::move(reply));
        }
    };
    _window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 900, 760)
        styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable
            | NSWindowStyleMaskResizable backing:NSBackingStoreBuffered defer:NO];
    _window.title = @"Route Console";
    _window.minSize = NSMakeSize(742, 580);
    [_window center];
    RCFlippedView* canvas = [[RCFlippedView alloc] initWithFrame:_window.contentView.bounds];
    _window.contentView = canvas;
    const auto width = NSWidth(canvas.bounds);
    const auto height = NSHeight(canvas.bounds);
    NSBox* ribbon = [[NSBox alloc] initWithFrame:NSMakeRect(0, 0, width, 4)];
    ribbon.boxType = NSBoxCustom;
    ribbon.borderType = NSNoBorder;
    ribbon.fillColor = accent();
    ribbon.autoresizingMask = NSViewWidthSizable;
    [canvas addSubview:ribbon];
    _heading = caption(@"Display routes", 29, NSFontWeightSemibold);
    _heading.frame = NSMakeRect(27, 22, width - 300, 37);
    _heading.autoresizingMask = NSViewWidthSizable;
    [canvas addSubview:_heading];
    NSTextField* fixtures = caption(@"Preview route", 13, NSFontWeightMedium);
    fixtures.frame = NSMakeRect(width - 255, 23, 220, 18);
    fixtures.autoresizingMask = NSViewMinXMargin;
    [canvas addSubview:fixtures];
    _routes = [[NSPopUpButton alloc] initWithFrame:NSMakeRect(width - 255, 43, 225, 30) pullsDown:NO];
    [_routes addItemsWithTitles:@[@"Native Index", @"PICO headset", @"Index via PICO", @"Index via PICO · locked"]];
    _routes.autoresizingMask = NSViewMinXMargin;
    _routes.target = self;
    _routes.action = @selector(selectRoute:);
    [canvas addSubview:_routes];
    _previewError = caption(@"", 12, NSFontWeightMedium);
    _previewError.textColor = NSColor.systemRedColor;
    _previewError.frame = NSMakeRect(28, 61, width - 300, 22);
    _previewError.autoresizingMask = NSViewWidthSizable;
    [canvas addSubview:_previewError];
    _pages = [NSSegmentedControl segmentedControlWithLabels:@[@"Per-app Video", @"PICO Connect"]
        trackingMode:NSSegmentSwitchTrackingSelectOne target:self action:@selector(selectPage:)];
    _pages.frame = NSMakeRect(27, 91, 252, 31);
    _pages.selectedSegment = 0;
    [canvas addSubview:_pages];
    _advanced = [NSButton checkboxWithTitle:@"Advanced" target:self action:@selector(toggleAdvanced:)];
    _advanced.frame = NSMakeRect(298, 92, 120, 29);
    [canvas addSubview:_advanced];
    NSButton* reload = [NSButton buttonWithTitle:@"Reload" target:self action:@selector(reloadRoute:)];
    reload.frame = NSMakeRect(421, 92, 94, 29);
    [canvas addSubview:reload];
    _previewMode = [NSButton checkboxWithTitle:@"Overlay preview" target:self action:@selector(toggleOverlay:)];
    _previewMode.frame = NSMakeRect(width - 175, 91, 149, 30);
    _previewMode.autoresizingMask = NSViewMinXMargin;
    [canvas addSubview:_previewMode];
    _scroll = [[NSScrollView alloc] initWithFrame:NSMakeRect(0, 136, width, height - 136)];
    _scroll.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    _scroll.hasVerticalScroller = YES;
    _scroll.autohidesScrollers = YES;
    _scroll.borderType = NSNoBorder;
    _scroll.backgroundColor = NSColor.controlBackgroundColor;
    [canvas addSubview:_scroll];
    [self selectRoute:_routes];
    [_window makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];
}

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication*)sender {
    (void)sender;
    return YES;
}

- (void)selectRoute:(NSPopUpButton*)sender {
    const auto index = sender.indexOfSelectedItem;
    const Route route = index == 0 ? Route::index_native : index == 1 ? Route::pico_physical
        : Route::index_pico_external;
    if (_owner && _owner->select(route, index == 3)) {
        const auto snapshot = _owner->current();
        if (snapshot && _controller.receive_snapshot(Peer::owner, *snapshot)) {
            _previewError.stringValue = @"";
            _overlay->blur();
        }
    } else {
        _previewError.stringValue = @"Could not load the preview preferences.";
    }
    [self render];
}

- (void)selectPage:(NSSegmentedControl*)sender {
    _controller.set_page(sender.selectedSegment == 0 ? Page::video : Page::pico_connect);
    _overlay->blur();
    [self render];
}

- (void)reloadRoute:(NSButton*)sender {
    (void)sender;
    [self selectRoute:_routes];
}

- (void)toggleAdvanced:(NSButton*)sender {
    _controller.set_advanced(sender.state == NSControlStateValueOn);
    [self render];
}

- (void)toggleOverlay:(NSButton*)sender {
    _showOverlay = sender.state == NSControlStateValueOn;
    _overlay->blur();
    [self render];
}

- (void)selectValue:(NSPopUpButton*)sender {
    const NSInteger selected = sender.indexOfSelectedItem - (sender.menu.itemArray.firstObject.tag < 0 ? 1 : 0);
    if (selected >= 0) {
        [self send:_controller.choose(static_cast<Control>(sender.tag), static_cast<std::size_t>(selected))];
    }
    [self render];
}

- (void)pressButton:(NSButton*)sender {
    [self send:_controller.press(static_cast<Control>(sender.tag))];
    [self render];
}

- (void)controlTextDidChange:(NSNotification*)notification {
    if (![notification.object isKindOfClass:NSTextField.class]) {
        return;
    }
    NSTextField* field = notification.object;
    const auto* text = field.stringValue.UTF8String;
    const auto control = static_cast<Control>(field.tag);
    const bool accepted = text && _controller.edit(control, text);
    const auto form = _controller.form();
    for (const auto& item : form.fields) {
        if (item.control == Control::apply_stream) {
            _applyStream.enabled = item.enabled;
        }
        if (!accepted && item.widget == Widget::number && item.control == control) {
            field.stringValue = ns_text(item.value);
        }
    }
    _status.stringValue = ns_text(form.state);
}

- (void)send:(std::optional<Request>)request {
    if (!request) {
        return;
    }
    if (!_transport || !_owner) {
        (void)_controller.transport_unavailable(request->receipt);
        return;
    }
    __weak RCWindow* weakSelf = self;
    _transport(std::move(*request), [weakSelf](Reply reply) {
        dispatch_async(dispatch_get_main_queue(), ^{
            RCWindow* window = weakSelf;
            if (window) {
                [window receive:reply];
            }
        });
    });
}

- (void)receive:(Reply)reply {
    (void)_controller.receive_reply(Peer::owner, std::move(reply));
    [self render];
}

- (OverlayFrame)overlayFrame:(int)width {
    return _overlay->frame(width);
}

- (void)overlayPress:(NSPoint)point width:(int)width {
    [self send:_overlay->click(width, static_cast<int>(point.x), static_cast<int>(point.y))];
    const auto scene = _overlay->frame(width);
    for (const auto& widget : scene.items) {
        if (widget.interactive && widget.focused && widget.action == OverlayAction::focus_text) {
            NSAlert* keyboard = [[NSAlert alloc] init];
            keyboard.messageText = @"Stream dimension";
            [keyboard addButtonWithTitle:@"Update"];
            [keyboard addButtonWithTitle:@"Cancel"];
            NSTextField* text = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 0, 206, 24)];
            text.stringValue = ns_text(widget.text);
            keyboard.accessoryView = text;
            keyboard.window.initialFirstResponder = text;
            [keyboard beginSheetModalForWindow:_window completionHandler:^(NSModalResponse response) {
                if (response == NSAlertFirstButtonReturn && text.stringValue.UTF8String) {
                    (void)_overlay->replace_text(text.stringValue.UTF8String);
                }
                _overlay->blur();
                [self render];
            }];
            break;
        }
    }
    [self render];
}

- (void)render {
    const auto form = _controller.form();
    _heading.stringValue = ns_text(form.route);
    _advanced.hidden = form.page != Page::video;
    _advanced.state = form.advanced ? NSControlStateValueOn : NSControlStateValueOff;
    _pages.selectedSegment = form.page == Page::video ? 0 : 1;
    const auto previous = _scroll.contentView.bounds.origin;
    const CGFloat width = _scroll.contentSize.width;
    _applyStream = nil;
    if (_showOverlay) {
        const auto scene = _overlay->frame(static_cast<int>(width));
        RCOverlayView* view = [[RCOverlayView alloc] initWithFrame:NSMakeRect(0, 0, width, scene.content_height)];
        view.host = self;
        view.autoresizingMask = NSViewWidthSizable;
        _scroll.documentView = view;
    } else {
        const CGFloat height = 76 + 43 * static_cast<CGFloat>(form.fields.size());
        RCFlippedView* formView = [[RCFlippedView alloc] initWithFrame:NSMakeRect(0, 0, width, height)];
        formView.autoresizingMask = NSViewWidthSizable;
        _status = caption(ns_text(form.state), 13, NSFontWeightMedium);
        _status.textColor = NSColor.secondaryLabelColor;
        _status.frame = NSMakeRect(27, 21, width - 54, 30);
        _status.autoresizingMask = NSViewWidthSizable;
        [formView addSubview:_status];
        CGFloat y = 60;
        for (const auto& field : form.fields) {
            const CGFloat leading = 27;
            const CGFloat fieldX = 301;
            const CGFloat fieldWidth = width - fieldX - leading;
            if (field.widget != Widget::button) {
                NSTextField* name = caption(ns_text(field.label), 14, NSFontWeightMedium);
                name.frame = NSMakeRect(leading, y + 5, fieldX - leading - 11, 26);
                [formView addSubview:name];
            }
            NSView* value = nil;
            const auto frame = NSMakeRect(fieldX, y, fieldWidth, 28);
            switch (field.widget) {
            case Widget::choice: {
                NSPopUpButton* popup = [[NSPopUpButton alloc] initWithFrame:frame pullsDown:NO];
                if (!field.selected) {
                    [popup addItemWithTitle:field.options.empty() ? @"Awaiting capabilities" : @"Choose a value"];
                    popup.menu.itemArray.firstObject.tag = -1;
                }
                for (const auto& option : field.options) {
                    [popup addItemWithTitle:ns_text(option)];
                }
                if (field.selected) {
                    [popup selectItemAtIndex:static_cast<NSInteger>(*field.selected)];
                }
                popup.tag = static_cast<NSInteger>(field.control);
                popup.enabled = field.enabled;
                popup.target = self;
                popup.action = @selector(selectValue:);
                value = popup;
                break;
            }
            case Widget::number: {
                NSTextField* number = [[NSTextField alloc] initWithFrame:frame];
                number.stringValue = ns_text(field.value);
                number.placeholderString = @"Pixels";
                number.delegate = self;
                number.tag = static_cast<NSInteger>(field.control);
                number.enabled = field.enabled;
                value = number;
                break;
            }
            case Widget::button: {
                NSButton* button = [NSButton buttonWithTitle:ns_text(field.label) target:self action:@selector(pressButton:)];
                button.frame = frame;
                button.tag = static_cast<NSInteger>(field.control);
                button.enabled = field.enabled;
                if (field.control == Control::apply_stream) {
                    _applyStream = button;
                }
                value = button;
                break;
            }
            case Widget::readback: {
                NSTextField* text = caption(ns_text(field.value), 14, NSFontWeightSemibold);
                text.frame = NSOffsetRect(frame, 0, 5);
                text.textColor = NSColor.secondaryLabelColor;
                value = text;
                break;
            }
            }
            value.autoresizingMask = NSViewWidthSizable;
            [formView addSubview:value];
            y += 43;
        }
        _scroll.documentView = formView;
    }
    const auto limit = std::max<CGFloat>(0, NSHeight(_scroll.documentView.frame) - _scroll.contentSize.height);
    [_scroll.contentView scrollToPoint:NSMakePoint(0, std::clamp<CGFloat>(previous.y, 0, limit))];
    [_scroll reflectScrolledClipView:_scroll.contentView];
}
@end

int main() {
    @autoreleasepool {
        NSApplication* app = [NSApplication sharedApplication];
        [app setActivationPolicy:NSApplicationActivationPolicyRegular];
        NSMenu* mainMenu = [[NSMenu alloc] init];
        NSMenuItem* appItem = [[NSMenuItem alloc] init];
        [mainMenu addItem:appItem];
        NSMenu* appMenu = [[NSMenu alloc] initWithTitle:@"Route Console"];
        [appMenu addItemWithTitle:@"Quit Route Console" action:@selector(terminate:) keyEquivalent:@"q"];
        appItem.submenu = appMenu;
        app.mainMenu = mainMenu;
        RCWindow* host = [[RCWindow alloc] init];
        app.delegate = host;
        [app run];
        (void)host;
    }
    return 0;
}
