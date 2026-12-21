#pragma once
#import <Foundation/Foundation.h>
#include <atomic>

// The callback threads only signal. The main thread owns the display session.
// Invalidation severs the timer's block before the owner can be destroyed.
struct PresentationWake {
    std::atomic<unsigned> arrived{0};
    static constexpr unsigned gpuDone=1, displayed=2;
    void signal(unsigned bit, NSTimer *timer) {
        unsigned before=arrived.fetch_or(bit);
        if ((before&bit) || (before|bit)!=3) return;
        dispatch_async(dispatch_get_main_queue(), ^{
            if(timer.valid) [timer fire];
        });
    }
};
