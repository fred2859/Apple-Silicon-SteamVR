#import <Foundation/Foundation.h>
#import <IOSurface/IOSurface.h>

#include "StereoLeases.hpp"
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <utility>
#include <vector>

using namespace pico::native_bridge;
using namespace std::chrono_literals;

namespace {
unsigned checks = 0;
void check(bool condition, const char* label) {
    ++checks;
    if (!condition) {
        std::fprintf(stderr, "FAIL %s\n", label);
        std::exit(1);
    }
}

struct Pair {
    std::array<IOSurfaceRef, 2> surfaces{};
    std::array<mach_port_t, 2> ports{};

    explicit Pair(size_t width) {
        const size_t row = IOSurfaceAlignProperty(kIOSurfaceBytesPerRow, width * 4);
        for (size_t eye = 0; eye < surfaces.size(); ++eye) {
            NSDictionary* properties = @{
                (__bridge NSString*)kIOSurfaceWidth : @(width),
                (__bridge NSString*)kIOSurfaceHeight : @4,
                (__bridge NSString*)kIOSurfaceBytesPerElement : @4,
                (__bridge NSString*)kIOSurfaceBytesPerRow : @(row),
                (__bridge NSString*)kIOSurfaceAllocSize : @(row * 4),
                (__bridge NSString*)kIOSurfacePixelFormat : @0x42475241,
            };
            surfaces[eye] = IOSurfaceCreate((__bridge CFDictionaryRef)properties);
            check(surfaces[eye] != nullptr, "private IOSurface");
            check(IOSurfaceLock(surfaces[eye], 0, nullptr) == kIOReturnSuccess, "initialize eye lock");
            auto* bytes = static_cast<uint8_t*>(IOSurfaceGetBaseAddress(surfaces[eye]));
            for (size_t y = 0; y < 4; ++y) {
                auto* pixels = reinterpret_cast<uint32_t*>(bytes + y * row);
                for (size_t x = 0; x < width; ++x) pixels[x] = color(eye, x, y);
            }
            check(IOSurfaceUnlock(surfaces[eye], 0, nullptr) == kIOReturnSuccess, "initialize eye unlock");
            ports[eye] = IOSurfaceCreateMachPort(surfaces[eye]);
            check(MACH_PORT_VALID(ports[eye]), "private IOSurface send right");
        }
    }

    ~Pair() { clear(); }
    Pair(const Pair&) = delete;
    Pair& operator=(const Pair&) = delete;

    void clear() {
        for (auto& port : ports) {
            if (MACH_PORT_VALID(port)) mach_port_deallocate(mach_task_self(), port);
            port = MACH_PORT_NULL;
        }
        for (auto& surface : surfaces) {
            if (surface) CFRelease(surface);
            surface = nullptr;
        }
    }

    static uint32_t color(size_t eye, size_t x, size_t y) {
        return 0xff100000u | (eye << 16) | (x << 8) | y;
    }
};

struct Receipts {
    std::mutex mutex;
    std::condition_variable changed;
    std::vector<std::pair<FrameTicket, ReleaseReason>> values;

    Release callback() {
        return [&](FrameTicket ticket, ReleaseReason reason) {
            {
                std::lock_guard lock(mutex);
                values.emplace_back(ticket, reason);
            }
            changed.notify_all();
        };
    }

    void expect(size_t index, FrameTicket ticket, ReleaseReason reason) {
        std::unique_lock lock(mutex);
        check(changed.wait_for(lock, 10s, [&] { return values.size() > index; }), "release deadline");
        check(values[index] == std::make_pair(ticket, reason), "scoped release identity and reason");
    }

    void count(size_t expected) {
        std::lock_guard lock(mutex);
        check(values.size() == expected, "exact release count");
    }
};

void copyEye(id<MTLBlitCommandEncoder> blit, id<MTLTexture> eye, id<MTLBuffer> target,
             size_t offset) {
    [blit copyFromTexture:eye sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0)
              sourceSize:MTLSizeMake(16, 4, 1) toBuffer:target destinationOffset:offset
      destinationBytesPerRow:64 destinationBytesPerImage:256];
}
} // namespace

int main() {
    @autoreleasepool {
        id<MTLDevice> device = MTLCreateSystemDefaultDevice();
        id<MTLCommandQueue> queue = [device newCommandQueue];
        check(queue != nil, "native Metal queue");

        Receipts receipts;
        StereoLeases leases(queue, 2);
        const auto original = leases.open(Route::physicalPico, 10, 20, 16, 4);
        check(original.has_value(), "open PICO generation");
        check(!leases.open(Route::indexViaPico, 30, 40, 16, 4), "only one route active");

        Pair first(16);
        Pair second(16);
        Pair third(16);
        Pair wrongSize(8);
        const FrameTicket running{*original, 1};
        const FrameTicket pending{*original, 2};
        const FrameTicket next{*original, 3};
        const FrameTicket wrongRoute{{Route::indexViaPico, original->generation,
                                      original->brokerInstance}, 1};

        check(!leases.publish(wrongRoute, 10, first.ports, receipts.callback()), "wrong route");
        check(!leases.publish(running, 20, first.ports, receipts.callback()), "wrong producer");
        check(!leases.publish(running, 10, wrongSize.ports, receipts.callback()), "wrong dimensions");
        check(!leases.publish(running, 10, {first.ports[0], first.ports[0]}, receipts.callback()),
              "same private surface for both fixture eyes");
        check(!leases.publish(running, 10, {first.ports[0], MACH_PORT_NULL}, receipts.callback()),
              "missing right");
        check(leases.publish(running, 10, first.ports, receipts.callback()), "publish stereo pair");
        check(!leases.publish(running, 10, second.ports, receipts.callback()), "duplicate generation");
        check(!leases.publish(pending, 10, {first.ports[1], second.ports[0]}, receipts.callback()),
              "surface cannot overlap a live lease");

        id<MTLSharedEvent> barrier = [device newSharedEvent];
        id<MTLBuffer> output = [device newBufferWithLength:512 options:MTLResourceStorageModeShared];
        check(barrier && output, "GPU barrier and readback");
        const Encode encode = [&](id<MTLCommandBuffer> cmd, id<MTLTexture> left, id<MTLTexture> right) {
            [cmd encodeWaitForEvent:barrier value:1];
            id<MTLBlitCommandEncoder> blit = [cmd blitCommandEncoder];
            if (!blit) return false;
            copyEye(blit, left, output, 0);
            copyEye(blit, right, output, 256);
            [blit endEncoding];
            return true;
        };
        check(!leases.consume(running, 10, encode), "wrong consumer");
        check(leases.consume(running, 20, encode), "consume using real queued Metal work");
        check(!leases.consume(running, 20, encode), "duplicate consume");
        check(!leases.publish(pending, 10, first.ports, receipts.callback()), "in-flight reuse");
        first.clear();
        check(leases.publish(pending, 10, second.ports, receipts.callback()), "queue pending pair");
        check(!leases.publish(next, 10, third.ports, receipts.callback()), "bounded queue");
        receipts.count(0);
        check(leases.close(*original), "close while queued GPU work remains");
        check(!leases.close(*original), "duplicate close");
        receipts.expect(0, pending, ReleaseReason::cancelled);
        receipts.count(1);
        check(!leases.open(Route::indexViaPico, 30, 40, 16, 4), "cannot restart before drain");
        barrier.signaledValue = 1;
        receipts.expect(1, running, ReleaseReason::cancelled);
        auto* pixels = static_cast<const uint32_t*>(output.contents);
        for (size_t eye = 0; eye < 2; ++eye)
            for (size_t y = 0; y < 4; ++y)
                for (size_t x = 0; x < 16; ++x)
                    check(pixels[eye * 64 + y * 16 + x] == Pair::color(eye, x, y),
                          "bit-exact eye pixels after producer drops rights and references");

        const auto restarted = leases.open(Route::indexViaPico, 30, 40, 16, 4);
        check(restarted && restarted->generation > original->generation, "new route generation");
        const FrameTicket again{*restarted, 1};
        check(!leases.publish(running, 10, third.ports, receipts.callback()), "stale publication");
        check(leases.publish(again, 30, second.ports, receipts.callback()), "retired surface is reusable");
        check(!leases.consume(running, 40, encode), "stale frame cannot act on reused frame number");
        check(!leases.consume(again, 20, encode), "retired consumer");
        check(leases.consume(again, 40, encode), "valid new-generation frame");
        receipts.expect(2, again, ReleaseReason::consumed);
        check(!leases.consume(again, 40, encode), "retired frame cannot emit second receipt");
        const FrameTicket failed{*restarted, 2};
        check(leases.publish(failed, 30, second.ports, receipts.callback()), "successful pair is reusable");
        check(!leases.consume(failed, 40, [](auto, auto, auto) { return false; }), "encoding failure");
        receipts.expect(3, failed, ReleaseReason::consumerFailed);
        check(leases.close(*restarted), "close restarted generation");
        std::optional<FrameTicket> freshFrame;
        {
            StereoLeases newBroker(queue, 2);
            const auto fresh = newBroker.open(Route::physicalPico, 10, 20, 16, 4);
            check(fresh && fresh->generation == original->generation && *fresh != *original,
                  "broker restart changes instance identity even at the same generation");
            check(!newBroker.publish(running, 10, third.ports, receipts.callback()),
                  "publication from past broker instance is stale");
            freshFrame = FrameTicket{*fresh, 1};
            check(newBroker.publish(*freshFrame, 10, third.ports, receipts.callback()),
                  "new broker publishes its own frame");
            check(!newBroker.consume(running, 20, encode), "consume from past broker instance is stale");
            // Destruction without an explicit close cancels the unacquired frame.
        }
        receipts.expect(4, *freshFrame, ReleaseReason::cancelled);
        receipts.count(5);
        std::printf("PASS macOS ARM64 native Metal stereo leases checks=%u releases=5 pixels=128\n", checks);
    }
}
