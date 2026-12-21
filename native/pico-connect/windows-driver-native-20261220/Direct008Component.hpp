#pragma once
#include "DirectComposedFrame.hpp"
#include <atomic>

namespace pico::native_bridge {

// Private Mac compositor contract. One component per broker and verified process,
// exclusively on broker.queue(). PID is a consistency check, never authentication.
// The sync argument identifies a bound producer operation, not a Windows handle.
class Direct008Component final : public vr::IVRDriverDirectModeComponent {
    using Handle = vr::SharedTextureHandle_t;
    using Pair = std::array<Handle,2>;
    struct Set { SwapHandles ids{}; bool retiring=false; };
    struct Binding {
        Handle token;
        Direct008Host::EncodeEye left,right;
        uint64_t cutoff;
        Direct008Broker::Complete complete;
        Release release;
    };
    Direct008Broker& broker;
    const uint32_t pid,width,height;
    Set sets[2]{};
    Pair submitted{};
    bool rejected=false, admitted=false;
    std::optional<Binding> pending;
    Set* findSet(Handle id) {
        if(id) for(auto& set:sets) if(!set.retiring)
            for(auto member:set.ids) if(member==id) return &set;
        return nullptr;
    }
    bool stereo(Pair pair) {
        auto a=findSet(pair[0]),b=findSet(pair[1]);
        return a && b && a!=b;
    }
    void reap() {
        for(auto& set:sets)
            if(set.retiring && broker.destroySet(set.ids[0])) set={};
    }
    void cancel() {
        pending.reset();
        submitted={};
        broker.abortUnstarted();
        rejected=true;
    }
    std::optional<SwapHandles> allocate() {
        struct Ports {
            std::array<mach_port_t,3> rights{};
            ~Ports(){for(auto p:rights) if(MACH_PORT_VALID(p)) mach_port_deallocate(mach_task_self(),p);}
        } ports;
        size_t row=IOSurfaceAlignProperty(kIOSurfaceBytesPerRow,size_t(width)*4);
        if(!row || !height || row>SIZE_MAX/height) return {};
        size_t bytes=IOSurfaceAlignProperty(kIOSurfaceAllocSize,row*height);
        if(bytes<row*height) return {};
        NSDictionary* props=@{
            (__bridge NSString*)kIOSurfaceWidth:@(width), (__bridge NSString*)kIOSurfaceHeight:@(height),
            (__bridge NSString*)kIOSurfaceBytesPerElement:@4, (__bridge NSString*)kIOSurfaceBytesPerRow:@(row),
            (__bridge NSString*)kIOSurfaceAllocSize:@(bytes), (__bridge NSString*)kIOSurfacePixelFormat:@0x42475241
        };
        for(auto& p:ports.rights){
            auto surface=IOSurfaceCreate((__bridge CFDictionaryRef)props);
            if(!surface) return {};
            p=IOSurfaceCreateMachPort(surface);
            CFRelease(surface);
            if(!MACH_PORT_VALID(p)) return {};
        }
        return broker.registerSet(ports.rights);
    }
public:
    Direct008Component(Direct008Broker& b,uint32_t process,uint32_t w,uint32_t h)
        :broker(b),pid(process),width(w),height(h){}
    Direct008Component(const Direct008Component&)=delete;
    void CreateSwapTextureSet(uint32_t process,const SwapTextureSetDesc_t* d,SwapTextureSet_t* out) noexcept override {
        dispatch_assert_queue(broker.queue());
        if(!out) return;
        *out={};
        if(!pid || process!=pid || !d || d->nWidth!=width || d->nHeight!=height ||
           d->nFormat!=MTLPixelFormatBGRA8Unorm || d->nSampleCount!=1) return;
        try {
            reap();
            for(auto& set:sets) if(!set.ids[0]){
                if(auto ids=allocate()){
                    set.ids=*ids;
                    std::copy(ids->begin(),ids->end(),out->rSharedTextureHandles);
                }
                return;
            }
        } catch(...) {}
    }
    void DestroySwapTextureSet(Handle member) noexcept override {
        dispatch_assert_queue(broker.queue());
        if(auto set=findSet(member)){
            if(submitted[0]) cancel();
            set->retiring=true;
            reap();
        }
    }
    void DestroyAllSwapTextureSets(uint32_t process) noexcept override {
        dispatch_assert_queue(broker.queue());
        if(process!=pid) return;
        for(auto& set:sets) DestroySwapTextureSet(set.ids[0]);
        reap();
    }
    void GetNextSwapTextureSetIndex(Handle members[2],uint32_t (*indices)[2]) noexcept override {
        dispatch_assert_queue(broker.queue());
        if(!indices) return;
        (*indices)[0]=(*indices)[1]=UINT32_MAX;
        if(!members || !stereo({members[0],members[1]})) return;
        auto a=broker.nextIndex(members[0]),b=broker.nextIndex(members[1]);
        if(a && b){(*indices)[0]=*a; (*indices)[1]=*b;}
    }
    // Private compositor helpers. Keep the public Direct008 vtable unchanged.
    using StereoSets=std::array<SwapHandles,2>;
    std::optional<StereoSets> createStereoSets() noexcept {
        dispatch_assert_queue(broker.queue());
        SwapTextureSetDesc_t desc{width,height,MTLPixelFormatBGRA8Unorm,1};
        StereoSets result{};
        for(auto& handles:result){
            SwapTextureSet_t out{};
            CreateSwapTextureSet(pid,&desc,&out);
            if(!out.rSharedTextureHandles[0]){
                // Roll back only the new set. Another client set may be live.
                if(result[0][0]) DestroySwapTextureSet(result[0][0]);
                return {};
            }
            std::copy_n(out.rSharedTextureHandles,handles.size(),handles.begin());
        }
        return result;
    }
    bool nextStereoEyes(const StereoSets& handles,unsigned& current,
                        SubmitLayerPerEye_t (&eyes)[2]) noexcept {
        dispatch_assert_queue(broker.queue());
        if(current>=handles[0].size()) return false;
        Handle members[2]{handles[0][current],handles[1][current]};
        for(unsigned i=0;i<2;++i){
            auto set=findSet(members[i]);
            if(!set || set->ids!=handles[i]) return false;
        }
        uint32_t next[2]{};
        GetNextSwapTextureSetIndex(members,&next);
        if(next[0]>=handles[0].size() || next[0]!=next[1]) return false;
        current=next[0];
        for(unsigned i=0;i<2;++i){
            eyes[i]={};
            eyes[i].hTexture=handles[i][current];
            eyes[i].bounds.uMax=eyes[i].bounds.vMax=1;
        }
        return true;
    }
    void SubmitLayer(const SubmitLayerPerEye_t (&eyes)[2]) noexcept override {
        dispatch_assert_queue(broker.queue());
        admitted=false;
        Pair pair{eyes[0].hTexture,eyes[1].hTexture};
        try {
            if(!rejected && !submitted[0] && stereo(pair) && broker.submitLayer(eyes)){
                submitted=pair;
                return;
            }
        } catch(...) {}
        cancel();
    }
    Handle bind(Pair pair,Direct008Host::EncodeEye left,Direct008Host::EncodeEye right,
                uint64_t cutoff,Direct008Broker::Complete complete,Release release){
        dispatch_assert_queue(broker.queue());
        if(rejected || pending || !submitted[0] || pair!=submitted || !left || !right ||
           !complete || !release || cutoff<=brokerUptimeNs()){cancel();return 0;}
        static std::atomic<uint64_t> next{1ULL<<63};
        auto token=next.load();
        do {if(token==UINT64_MAX){cancel();return 0;}} while(!next.compare_exchange_weak(token,token+1));
        pending.emplace(Binding{token,std::move(left),std::move(right),cutoff,std::move(complete),std::move(release)});
        return token;
    }
    void Present(Handle token) noexcept override {
        dispatch_assert_queue(broker.queue());
        admitted=false;
        auto op=std::exchange(pending,std::nullopt);
        try {
            if(!rejected && op && token==op->token && op->cutoff>brokerUptimeNs())
                admitted=bool(broker.beginPresent(op->left,op->right,op->cutoff,
                    std::move(op->complete),std::move(op->release)));
        } catch(...) {}
        if(!admitted) broker.abortUnstarted();
        submitted={};
        rejected=false;
    }
    // Receive an already completed render on the broker queue. An asynchronous
    // completion belongs to the session captured before rendering and cannot
    // replace an ABI caller's open transaction.
    Handle presentCompleted(Session renderSession, const SubmitLayerPerEye_t (&eyes)[2],
                            const DirectComposedFrame& frame,
                            uint64_t cutoff, Direct008Broker::Complete complete, Release release) {
        dispatch_assert_queue(broker.queue());
        Pair pair{eyes[0].hTexture,eyes[1].hTexture};
        if(renderSession!=broker.session() || rejected || submitted[0] || pending || !complete || !release ||
           cutoff<=brokerUptimeNs() || !stereo(pair)) return 0;

        auto left=frame.eye(0),right=frame.eye(1);
        SubmitLayer(eyes);
        auto token=bind(pair,std::move(left),std::move(right),cutoff,std::move(complete),std::move(release));
        Present(token);
        return admitted ? token : 0;
    }
    bool accepted() const {dispatch_assert_queue(broker.queue());return admitted;}
};
}
