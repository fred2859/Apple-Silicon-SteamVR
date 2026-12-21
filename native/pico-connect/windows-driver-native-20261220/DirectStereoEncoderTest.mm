#import <Foundation/Foundation.h>
#include "DirectStereoEncoder.hpp"
#include <cassert>
#include <cstring>
using namespace pico::native_bridge;
int main(){@autoreleasepool{
    auto enc=DirectStereoEncoder::open(640,720,144,kCMVideoCodecType_HEVC);
    assert(enc);
    CVPixelBufferRef eyes[2]{};
    for(auto &p:eyes){
        NSDictionary *attrs=@{(id)kCVPixelBufferIOSurfacePropertiesKey:@{}};
        assert(!CVPixelBufferCreate(nullptr,640,720,kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange,
            (__bridge CFDictionaryRef)attrs,&p));
        assert(!CVPixelBufferLockBaseAddress(p,0));
        for(int i=0;i<2;i++)memset(CVPixelBufferGetBaseAddressOfPlane(p,i),128,
            CVPixelBufferGetBytesPerRowOfPlane(p,i)*CVPixelBufferGetHeightOfPlane(p,i));
        assert(!CVPixelBufferUnlockBaseAddress(p,0));
    }
    auto signal=dispatch_semaphore_create(0);
    int seen=0;
    auto submit=[&](int n){
        return enc->reserve(CMTimeMake(n,144),[&,n](auto l,auto r){
            assert(seen++==n);
            if(n<4){
                assert(l&&r);
                for(auto s:{l,r})assert(!CMTimeCompare(CMSampleBufferGetPresentationTimeStamp(s),CMTimeMake(n,144)));
            }else assert(!l&&!r);
            dispatch_semaphore_signal(signal);
        });
    };
    auto wait=[&]{assert(!dispatch_semaphore_wait(signal,dispatch_time(DISPATCH_TIME_NOW,5*NSEC_PER_SEC)));};
    auto a=submit(0);
    assert(a&&!submit(0));
    auto b=submit(1),c=submit(2);
    assert(b&&c&&!submit(3));
    c(eyes[0],eyes[1]);b(eyes[0],eyes[1]);
    assert(dispatch_semaphore_wait(signal,dispatch_time(DISPATCH_TIME_NOW,20*NSEC_PER_MSEC)));
    a(eyes[0],eyes[1]);a(nullptr,nullptr);
    wait();wait();wait();
    auto d=submit(3),e=submit(4),f=submit(5);
    assert(d&&e&&f);
    f(eyes[0],eyes[1]);e(eyes[0],nullptr);d(eyes[0],eyes[1]);
    wait();wait();wait();
    assert(seen==6&&!submit(6));
    enc->close();
    for(int mode=0;mode<3;mode++){
        enc=DirectStereoEncoder::open(640,720,144,kCMVideoCodecType_HEVC);
        assert(enc);
        int first=seen;
        auto firstJob=submit(first),second=submit(first+1);
        assert(firstJob&&second);
        second(eyes[0],eyes[1]);
        if(mode==0){
            auto copy=firstJob;
            firstJob={};
            assert(dispatch_semaphore_wait(signal,dispatch_time(DISPATCH_TIME_NOW,20*NSEC_PER_MSEC)));
            copy={};
        }else if(mode==1){
            enc->close();
            firstJob(eyes[0],eyes[1]);
        }else{
            CVPixelBufferRef alias=nullptr;
            assert(!CVPixelBufferCreateWithIOSurface(nullptr,CVPixelBufferGetIOSurface(eyes[0]),nullptr,&alias));
            assert(alias!=eyes[0]);
            firstJob(eyes[0],alias);
            CFRelease(alias);
        }
        wait();wait();
        enc->close();
        assert(seen==first+2&&!submit(seen));
    }
    puts("PASS abandoned copies, ordered close, late callback, IOSurface alias rejection");
    for(auto p:eyes)CFRelease(p);
    puts("PASS reverse completion, duplicate input/PTS, bounded recovery, missing eye and dependent rejection");
}}
