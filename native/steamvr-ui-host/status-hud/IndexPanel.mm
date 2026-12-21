#import <Foundation/Foundation.h>
#import <CoreGraphics/CoreGraphics.h>
#import <IOKit/IOKitLib.h>

#include "display_contract.h"
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <set>

namespace {
constexpr std::array<int, 4> rates{80, 90, 120, 144};
using mvr_display_preflight::Observation;
using mvr_display_preflight::Result;

int supportedRate(double nativeHz) {
    for (int hz : rates) {
        if (std::abs(nativeHz - hz) < 0.10) return hz;
    }
    return 0;
}

int requestedRate(const char* argument) {
    for (int hz : rates) {
        char text[4]{};
        std::snprintf(text, sizeof(text), "%d", hz);
        if (std::strcmp(argument, text) == 0) return hz;
    }
    return 0;
}

id property(io_registry_entry_t entry, NSString* name) {
    return CFBridgingRelease(IORegistryEntryCreateCFProperty(
        entry, (__bridge CFStringRef)name, kCFAllocatorDefault, 0));
}

// The display controller can identify the headset while CoreGraphics hides it.
// Neither the timing ID nor the advertised rates grant mode-switch authority.
NSDictionary* registryDictionary(id value) {
    return [value isKindOfClass:NSDictionary.class] ? value : nil;
}
NSDictionary* indexTiming(NSDictionary* product, id timings, id selected) {
    if (![product[@"ManufacturerID"] isEqual:@"VLV"] ||
        ![product[@"LegacyManufacturerID"] isEqual:@0x5996] ||
        ![product[@"ProductID"] isEqual:@0x91a8] ||
        ![product[@"ProductName"] isEqual:@"Index HMD"]) return nil;
    NSMutableIndexSet *seen = [NSMutableIndexSet indexSet];
    NSMutableArray *reported = [NSMutableArray array];
    int matches = 0, nominal = 0;
    if ([timings isKindOfClass:NSArray.class]) for (id item in timings) {
        NSDictionary *t = registryDictionary(item);
        NSDictionary *h = registryDictionary(t[@"HorizontalAttributes"]);
        NSDictionary *v = registryDictionary(t[@"VerticalAttributes"]);
        id precise = v[@"PreciseSyncRate"];
        bool current = [selected isKindOfClass:NSNumber.class] && [selected isEqual:t[@"ID"]];
        if (current) ++matches;
        if (![h[@"Active"] isEqual:@2880] || ![v[@"Active"] isEqual:@1600] ||
            ![t[@"IsVirtual"] isEqual:@NO] || ![t[@"IsInterlaced"] isEqual:@NO] ||
            ![precise isKindOfClass:NSNumber.class]) continue;
        int rate = supportedRate([precise doubleValue] / 65536.0);
        if (rate) [seen addIndex:rate];
        if (current) nominal = rate;
    }
    for (int rate : rates) if ([seen containsIndex:rate]) [reported addObject:@(rate)];
    return @{@"nominalHz": @(matches == 1 ? nominal : 0), @"advertisedHz": reported};
}
NSDictionary* displayController() {
    io_iterator_t iterator = IO_OBJECT_NULL;
    if (IOServiceGetMatchingServices(kIOMainPortDefault, IOServiceMatching("AppleCLCD2"),
                                    &iterator) != KERN_SUCCESS) return nil;
    NSDictionary *found = nil;
    unsigned count = 0;
    while (io_registry_entry_t entry = IOIteratorNext(iterator)) {
        NSDictionary *attrs = registryDictionary(property(entry, @"DisplayAttributes"));
        NSDictionary *result = indexTiming(registryDictionary(attrs[@"ProductAttributes"]),
            property(entry, @"TimingElements"), property(entry, @"DPTimingModeId"));
        if (result) { found = result; ++count; }
        IOObjectRelease(entry);
    }
    bool valid = IOIteratorIsValid(iterator);
    IOObjectRelease(iterator);
    return valid && count == 1 ? found : nil;
}

bool scanUSB(Observation& observation) {
    io_iterator_t iterator = IO_OBJECT_NULL;
    if (IOServiceGetMatchingServices(kIOMainPortDefault, IOServiceMatching("IOUSBHostDevice"),
                                     &iterator) != KERN_SUCCESS) return false;
    while (io_registry_entry_t entry = IOIteratorNext(iterator)) {
        id name = property(entry, @"USB Product Name");
        id vendor = property(entry, @"idVendor");
        id product = property(entry, @"idProduct");
        if ([name isKindOfClass:NSString.class] && [name isEqualToString:@"Index HMD"] &&
            [vendor isKindOfClass:NSNumber.class] && [vendor unsignedIntValue] == 0x28de &&
            [product isKindOfClass:NSNumber.class] && [product unsignedIntValue] == 0x2300) {
            ++observation.indexUsb;
        }
        IOObjectRelease(entry);
    }
    bool valid = IOIteratorIsValid(iterator);
    IOObjectRelease(iterator);
    return valid;
}

bool scanDisplays(Observation& observation, CGDirectDisplayID& target) {
    CGDirectDisplayID online[64]{}, active[64]{};
    uint32_t onlineCount = 0, activeCount = 0;
    if (CGGetOnlineDisplayList(64, online, &onlineCount) != kCGErrorSuccess ||
        CGGetActiveDisplayList(64, active, &activeCount) != kCGErrorSuccess ||
        onlineCount >= 64 || activeCount >= 64) return false;

    std::set<CGDirectDisplayID> unique(online, online + onlineCount);
    unique.insert(active, active + activeCount);
    for (auto display : unique) {
        if (!mvr_display_preflight::exactIndexDisplay(CGDisplayVendorNumber(display),
                CGDisplayModelNumber(display), CGDisplayIsBuiltin(display))) continue;
        ++observation.matchingDisplays;
        if (CGDisplayIsOnline(display) && CGDisplayIsActive(display) &&
            !CGDisplayIsMain(display) && !CGDisplayIsAsleep(display) &&
            !CGDisplayIsInMirrorSet(display) && !CGDisplayIsInHWMirrorSet(display)) {
            ++observation.usableDisplays;
            target = display;
        }
    }
    return true;
}

struct Mode {
    size_t width, height, pixelWidth, pixelHeight;
    int hz;
    int32_t id;

    static Mode read(CGDisplayModeRef mode) {
        return {CGDisplayModeGetWidth(mode), CGDisplayModeGetHeight(mode),
                CGDisplayModeGetPixelWidth(mode), CGDisplayModeGetPixelHeight(mode),
                supportedRate(CGDisplayModeGetRefreshRate(mode)),
                CGDisplayModeGetIODisplayModeID(mode)};
    }
    bool sameResolution(const Mode& other) const {
        return width == other.width && height == other.height &&
               pixelWidth == other.pixelWidth && pixelHeight == other.pixelHeight;
    }
};

struct Snapshot {
    Observation observation;
    CGDirectDisplayID display = kCGNullDirectDisplay;
    bool usbOK = scanUSB(observation);
    CGDisplayModeRef current = nullptr;
    CFArrayRef available = nullptr;
    Mode actual{};
    std::array<CGDisplayModeRef, rates.size()> choices{};

    Snapshot() {
        observation.queryOK = usbOK && scanDisplays(observation, display);
        if (mvr_display_preflight::classify(observation) != Result::PublicTargetCandidate) {
            display = kCGNullDirectDisplay;
            return;
        }
        current = CGDisplayCopyDisplayMode(display);
        if (!current) return;
        actual = Mode::read(current);
        if (!actual.hz || !CGDisplayModeIsUsableForDesktopGUI(current)) return;
        available = CGDisplayCopyAllDisplayModes(display, nullptr);
        if (!available || CFArrayGetCount(available) > 1024) return;

        std::array<bool, rates.size()> ambiguous{};
        for (CFIndex i = 0; i < CFArrayGetCount(available); ++i) {
            auto ref = static_cast<CGDisplayModeRef>(const_cast<void*>(CFArrayGetValueAtIndex(available, i)));
            const auto candidate = Mode::read(ref);
            if (!actual.sameResolution(candidate) || !CGDisplayModeIsUsableForDesktopGUI(ref)) continue;
            for (size_t j = 0; j < rates.size(); ++j) {
                if (candidate.hz != rates[j]) continue;
                if (choices[j] && CGDisplayModeGetIODisplayModeID(choices[j]) != candidate.id) {
                    ambiguous[j] = true;
                }
                choices[j] = ref;
            }
        }
        for (size_t j = 0; j < rates.size(); ++j) {
            if (ambiguous[j]) choices[j] = nullptr;
            if (actual.hz == rates[j]) choices[j] = current;
        }
    }
    Snapshot(const Snapshot&) = delete;
    Snapshot& operator=(const Snapshot&) = delete;
    ~Snapshot() {
        if (current) CGDisplayModeRelease(current);
        if (available) CFRelease(available);
    }

    CGDisplayModeRef modeFor(int hz) const {
        for (size_t j = 0; j < rates.size(); ++j) {
            if (rates[j] == hz) return choices[j];
        }
        return nullptr;
    }
};

bool emit(const Snapshot& state, bool applied) {
    NSMutableArray* modes = [NSMutableArray arrayWithCapacity:rates.size()];
    for (int hz : rates) {
        if (state.modeFor(hz)) [modes addObject:@(hz)];
    }
    NSData* report = [NSJSONSerialization dataWithJSONObject:@{
        @"controller": displayController() ?: [NSNull null],
        @"index": @(state.usbOK && state.observation.indexUsb == 1),
        @"hz": @(state.actual.hz),
        @"measuredHz": @(state.current ? CGDisplayModeGetRefreshRate(state.current) : 0),
        @"modes": modes,
        @"applied": @(applied)
    } options:NSJSONWritingSortedKeys error:nil];
    return report && fwrite(report.bytes, 1, report.length, stdout) == report.length &&
           putchar('\n') != EOF;
}

bool switchMode(CGDirectDisplayID display, CGDisplayModeRef candidate) {
    CGDisplayConfigRef transaction = nullptr;
    if (CGBeginDisplayConfiguration(&transaction) != kCGErrorSuccess) return false;
    if (CGConfigureDisplayWithDisplayMode(transaction, display, candidate, nullptr) != kCGErrorSuccess) {
        CGCancelDisplayConfiguration(transaction);
        return false;
    }
    return CGCompleteDisplayConfiguration(transaction, kCGConfigureForSession) == kCGErrorSuccess;
}

bool selfTest() {
    Observation one{true, 1, 1, 1};
    Observation duplicateDisplay{true, 1, 2, 1};
    Observation duplicateUSB{true, 2, 1, 1};
    Observation unusable{true, 1, 1, 0};
    Mode a{1440, 1600, 1440, 1600, 90, 5};
    Mode b{1440, 1600, 1440, 1600, 120, 6};
    Mode scaled{1440, 1600, 2880, 3200, 120, 7};
    NSDictionary *p = @{@"ManufacturerID":@"VLV", @"LegacyManufacturerID":@0x5996,
                        @"ProductID":@0x91a8, @"ProductName":@"Index HMD"};
    NSDictionary *t = @{@"ID":@40, @"HorizontalAttributes":@{@"Active":@2880},
        @"VerticalAttributes":@{@"Active":@1600, @"PreciseSyncRate":@9437199},
        @"IsVirtual":@NO, @"IsInterlaced":@NO};
    if (indexTiming(@{}, @[t], @40) ||
        ![indexTiming(p, @[t], @40)[@"nominalHz"] isEqual:@144] ||
        ![indexTiming(p, @[t,t], @40)[@"nominalHz"] isEqual:@0] ||
        ![indexTiming(p, @[t], @39)[@"nominalHz"] isEqual:@0] ||
        ![indexTiming(p, @[@42], @40)[@"advertisedHz"] isEqual:@[]]) return false;
    return requestedRate("80") == 80 && requestedRate("90") == 90 &&
           requestedRate("120") == 120 && requestedRate("144") == 144 &&
           !requestedRate("072") && !requestedRate("72") && !requestedRate("90 ") &&
           !requestedRate("+90") && !requestedRate("120.0") &&
           supportedRate(143.98) == 144 && supportedRate(89.95) == 90 &&
           !supportedRate(72) && !supportedRate(119.5) && !supportedRate(NAN) &&
           mvr_display_preflight::exactIndexDisplay(0x5996, 0x91a8, false) &&
           !mvr_display_preflight::exactIndexDisplay(0x5996, 0x91a8, true) &&
           !mvr_display_preflight::exactIndexDisplay(0x5996, 0x91a9, false) &&
           mvr_display_preflight::classify(one) == Result::PublicTargetCandidate &&
           mvr_display_preflight::classify(duplicateDisplay) == Result::AmbiguousDisplay &&
           mvr_display_preflight::classify(duplicateUSB) == Result::AmbiguousUsb &&
           mvr_display_preflight::classify(unusable) == Result::TargetNotUsable &&
           a.sameResolution(b) && !a.sameResolution(scaled);
}
}

#ifndef HUD_PANEL
int main(int argc, const char* argv[]) {
    @autoreleasepool {
        if (argc == 2 && std::strcmp(argv[1], "--self-test") == 0) {
            if (!selfTest()) return 1;
            puts("PASS offline Index identity, rate parsing, and mode compatibility");
            return 0;
        }
        const int requested = argc == 2 ? requestedRate(argv[1]) : 0;
        if (argc > 1 && !requested) return 64;

        Snapshot initial;
        if (argc == 1) return emit(initial, false) && initial.observation.queryOK ? 0 : 1;
        if (!initial.modeFor(requested)) {
            emit(initial, false);
            return 1;
        }
        // Wait for main-process route revalidation before final display checks.
        if (putchar(' ') == EOF || fflush(stdout) != 0 || getchar() != 'Y') return 1;
        Snapshot ready;
        auto candidate = ready.modeFor(requested);
        if (!candidate || initial.display != ready.display ||
            initial.actual.id != ready.actual.id || initial.actual.hz != ready.actual.hz ||
            !initial.actual.sameResolution(ready.actual)) {
            emit(ready, false);
            return 1;
        }
        if (ready.actual.hz == requested) return emit(ready, true) ? 0 : 1;

        const bool configured = switchMode(ready.display, candidate);
        Snapshot confirmed;
        const bool applied = configured && confirmed.display == ready.display &&
            confirmed.actual.hz == requested && confirmed.actual.sameResolution(ready.actual);
        return emit(confirmed, applied) && applied ? 0 : 1;
    }
}

#endif
#ifdef HUD_PANEL
#import <AppKit/AppKit.h>
#include "DirectPanel.h"
static DirectState describe(const Snapshot &s) {
    if (!s.display || !s.current || !s.modeFor(s.actual.hz)) return {};
    unsigned mask = 0;
    for (unsigned i=0; i<rates.size(); ++i)
        if (s.modeFor(rates[i])) mask |= 1u << i;
    return {s.display, s.actual.id, CGDisplayModeGetRefreshRate(s.current), mask};
}
DirectState directRead(void) {
    @autoreleasepool { return describe(Snapshot{}); }
}
int directApply(DirectState expected, int hz) {
    @autoreleasepool {
        Snapshot ready;
        DirectState now = describe(ready);
        auto candidate = ready.modeFor(hz);
        if (!candidate || !now.display || now.display != expected.display ||
            now.mode != expected.mode || now.mask != expected.mask || now.rate != expected.rate ||
            !ready.actual.sameResolution(Mode::read(candidate))) return 0;
        if ([NSRunningApplication runningApplicationsWithBundleIdentifier:
              @"com.bytedance.StreamingAssistant.desktop"].count) return 0;
        if (!switchMode(now.display, candidate)) return 0;
        Snapshot confirmed;
        return describe(confirmed).display == now.display &&
               confirmed.actual.hz == hz && confirmed.actual.sameResolution(ready.actual);
    }
}
#endif
