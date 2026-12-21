#pragma once
#import <VideoToolbox/VideoToolbox.h>
#import <IOSurface/IOSurface.h>
#include <atomic>
#include <deque>
#include <functional>
#include <memory>

namespace pico::native_bridge {
// Reserve in presentation order on one producer thread. Complete each accepted
// reservation once from any GPU callback, including (nullptr,nullptr) on failure.
// Output samples are borrowed on the private serial queue. Never wait there.
class DirectStereoEncoder : public std::enable_shared_from_this<DirectStereoEncoder> {
public:
    using Output=std::function<void(CMSampleBufferRef,CMSampleBufferRef)>;
    using Input=std::function<void(CVPixelBufferRef,CVPixelBufferRef)>;
private:
    struct Frame {
        CMTime pts;
        Output output;
        std::atomic_bool claimed{false};
        bool ready=false, started=false, done[2]{};
        CVPixelBufferRef input[2]{};
        CMSampleBufferRef sample[2]{};
        ~Frame(){
            for(auto i:input)if(i)CFRelease(i);
            for(auto s:sample)if(s)CFRelease(s);
        }
    };
    using Job=std::shared_ptr<Frame>;
    dispatch_queue_t queue=dispatch_queue_create("vr.pico.stereo.encode",DISPATCH_QUEUE_SERIAL);
    VTCompressionSessionRef sessions[2]{};
    std::deque<Job> pending;
    std::atomic_uint count{0};
    std::atomic_bool failed{false};
    CMTime last=kCMTimeInvalid;
    int w,h,hz;
    CMVideoCodecType codec;
    DirectStereoEncoder(int width,int height,int rate,CMVideoCodecType type)
        :w(width),h(height),hz(rate),codec(type){}
    bool setup(){
        NSDictionary *spec=@{(id)kVTVideoEncoderSpecification_RequireHardwareAcceleratedVideoEncoder:@YES};
        NSDictionary *attrs=@{(id)kCVPixelBufferPixelFormatTypeKey:@(kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange),
                              (id)kCVPixelBufferIOSurfacePropertiesKey:@{}};
        for(auto &s:sessions){
            if(VTCompressionSessionCreate(nullptr,w,h,codec,(__bridge CFDictionaryRef)spec,
                (__bridge CFDictionaryRef)attrs,nullptr,nullptr,nullptr,&s)||
               VTSessionSetProperty(s,kVTCompressionPropertyKey_AllowFrameReordering,kCFBooleanFalse)||
               VTSessionSetProperty(s,kVTCompressionPropertyKey_RealTime,kCFBooleanTrue)||
               VTSessionSetProperty(s,kVTCompressionPropertyKey_ExpectedFrameRate,(__bridge CFNumberRef)@(hz))||
               VTCompressionSessionPrepareToEncodeFrames(s))return false;
        }
        return true;
    }
    bool valid(CVPixelBufferRef i){
        return i&&CVPixelBufferGetWidth(i)==size_t(w)&&CVPixelBufferGetHeight(i)==size_t(h)&&
            CVPixelBufferGetPixelFormatType(i)==kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange;
    }
    bool validSample(CMSampleBufferRef s,CMTime t){
        if(!s||!CMSampleBufferDataIsReady(s)||CMSampleBufferGetNumSamples(s)!=1||
           !CMSampleBufferGetTotalSampleSize(s)||CMTimeCompare(CMSampleBufferGetPresentationTimeStamp(s),t))return false;
        auto fmt=CMSampleBufferGetFormatDescription(s);
        if(!fmt||CMFormatDescriptionGetMediaType(fmt)!=kCMMediaType_Video||
           CMFormatDescriptionGetMediaSubType(fmt)!=codec)return false;
        auto dim=CMVideoFormatDescriptionGetDimensions(fmt);
        return dim.width==w&&dim.height==h;
    }
    void encode(Job f,int eye){
        auto self=shared_from_this();
        VTEncodeInfoFlags info=0;
        auto err=VTCompressionSessionEncodeFrameWithOutputHandler(sessions[eye],f->input[eye],
            f->pts,CMTimeMake(1,hz),nullptr,&info,^(OSStatus status,VTEncodeInfoFlags flags,CMSampleBufferRef s){
                auto hold=(!status&&!(flags&kVTEncodeInfo_FrameDropped)&&s)?(CMSampleBufferRef)CFRetain(s):nullptr;
                dispatch_async(self->queue,^{
                    if(!f->done[eye]){
                        if(self->validSample(hold,f->pts))f->sample[eye]=(CMSampleBufferRef)CFRetain(hold);
                        f->done[eye]=true;
                        self->advance();
                    }
                    if(hold)CFRelease(hold);
                });
            });
        if(err||(info&kVTEncodeInfo_FrameDropped))f->done[eye]=true;
    }
    bool distinct(const Job& f){
        if(!valid(f->input[0])||!valid(f->input[1]))return false;
        auto a=CVPixelBufferGetIOSurface(f->input[0]),b=CVPixelBufferGetIOSurface(f->input[1]);
        return a&&b&&IOSurfaceGetID(a)!=IOSurfaceGetID(b);
    }
    void advance(){
        dispatch_assert_queue(queue);
        for(auto &f:pending){
            if(!f->ready)break;
            if(f->started)continue;
            f->started=true;
            if(!failed&&distinct(f)){
                encode(f,0);encode(f,1);
            }else f->done[0]=f->done[1]=true;
            for(auto &i:f->input)if(i){CFRelease(i);i=nullptr;}
        }
        while(!pending.empty()){
            auto f=pending.front();
            if(!f->done[0]||!f->done[1])break;
            pending.pop_front();
            // A missing interframe reference invalidates later pairs until reopen.
            if(!f->sample[0]||!f->sample[1])failed=true;
            --count;
            auto deliver=std::move(f->output);
            if(failed)deliver(nullptr,nullptr);
            else deliver(f->sample[0],f->sample[1]);
            for(auto &s:f->sample)if(s){CFRelease(s);s=nullptr;}
        }
    }
public:
    ~DirectStereoEncoder(){
        for(auto s:sessions)if(s){VTCompressionSessionInvalidate(s);CFRelease(s);}
    }
    static std::shared_ptr<DirectStereoEncoder> open(int w,int h,int hz,CMVideoCodecType codec){
        if(w<2||h<2||w>8192||h>8192||w*h>16777216||w%2||h%2||
           (hz!=72&&hz!=80&&hz!=90&&hz!=120&&hz!=144)||
           (codec!=kCMVideoCodecType_HEVC&&codec!=kCMVideoCodecType_H264))return {};
        auto p=std::shared_ptr<DirectStereoEncoder>(new DirectStereoEncoder(w,h,hz,codec));
        return p->setup()?p:nullptr;
    }
    // Producer thread only. Cancel unfinished pairs in order. VT handlers only
    // enqueue results, so invalidation never waits on a blocked callback queue.
    void close(){
        dispatch_assert_queue_not(queue);
        auto self=shared_from_this();
        dispatch_sync(queue,^{
            self->failed=true;
            for(auto &f:self->pending){
                f->claimed=true;
                f->ready=true;
                f->done[0]=f->done[1]=true;
            }
            self->advance();
        });
        for(auto &s:sessions)if(s){VTCompressionSessionInvalidate(s);CFRelease(s);s=nullptr;}
        dispatch_sync(queue,^{});
    }
    Input reserve(CMTime pts,Output out){
        if(!out||failed||count>=3||!CMTIME_IS_NUMERIC(pts)||
           (CMTIME_IS_VALID(last)&&CMTimeCompare(pts,last)<=0))return {};
        ++count;last=pts;
        auto f=std::make_shared<Frame>();
        f->pts=pts;f->output=std::move(out);
        auto self=shared_from_this();
        dispatch_async(queue,^{ self->pending.push_back(f); });
        Input submit=[self,f](CVPixelBufferRef a,CVPixelBufferRef b){
            if(f->claimed.exchange(true))return;
            auto l=CVPixelBufferRetain(a),r=CVPixelBufferRetain(b);
            dispatch_async(self->queue,^{
                if(f->done[0]&&f->done[1]){
                    CVPixelBufferRelease(l);CVPixelBufferRelease(r);return;
                }
                f->input[0]=l;f->input[1]=r;f->ready=true;
                self->advance();
            });
        };
        // Copies can live on separate queues. Only the last abandoned copy cancels.
        struct Ticket {
            Input submit;
            ~Ticket(){submit(nullptr,nullptr);}
        };
        auto ticket=std::make_shared<Ticket>();
        ticket->submit=std::move(submit);
        return [ticket](auto a,auto b){ticket->submit(a,b);};
    }
};
}
