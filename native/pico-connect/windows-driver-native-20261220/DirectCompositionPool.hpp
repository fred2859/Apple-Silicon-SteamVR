#pragma once
#include "compositor.h"
#include <array>
#include <atomic>
#include <memory>

namespace pico::native_bridge {
// One serial submitter. Match DirectStereoEncoder's three reservations without
// sharing mutable compositor state across outstanding Metal command buffers.
class DirectCompositionPool {
    struct Slot {
        std::unique_ptr<metalvr::Compositor> renderer;
        std::shared_ptr<std::atomic_bool> busy = std::make_shared<std::atomic_bool>(false);
    };
    std::array<Slot, 3> slots;
    bool configured = false;
public:
    explicit DirectCompositionPool(id<MTLDevice> device) {
        for (auto& slot : slots)
            slot.renderer = std::make_unique<metalvr::Compositor>(device);
    }
    bool configure(uint32_t width, uint32_t height) {
        if (configured) return false;
        for (auto& slot : slots)
            if (!slot.renderer->configure(width, height)) return false;
        configured = true;
        return true;
    }
    bool submit(const metalvr::ComposeFrame& scene, std::function<void(CVPixelBufferRef)> done) {
        if (!configured || !done) return false;
        for (auto& slot : slots) {
            auto busy = slot.busy;
            if (busy->exchange(true)) continue;
            if (slot.renderer->submit(scene, [busy, done = std::move(done)](CVPixelBufferRef buffer) {
                busy->store(false);
                done(buffer);
            })) return true;
            busy->store(false);
            return false;
        }
        return false;
    }
};
}
