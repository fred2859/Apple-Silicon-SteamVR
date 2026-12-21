#pragma once
#include "DirectComposedFrame.hpp"
#include "DirectCompositionPool.hpp"
#include "DirectNV12.hpp"
#include <future>
#include "Direct008Component.hpp"
#include "DirectStereoEncoder.hpp"
#include <algorithm>
#include <cmath>
#include <deque>

namespace fixture {
using namespace pico::native_bridge;
inline void check(bool ok,const char* name) {
    if(!ok){fprintf(stderr,"Direct codec fixture failed %s\n",name);std::abort();}
}


// The renderer queue owns composition order. The broker receives completed
// frames in that order and holds its own lease through stereo consumption.
class DirectCodecFixture {
    struct Composition {
        Session session;
        DirectStereoEncoder::Input input;
        bool swap;
        uint64_t cutoff;
        bool ready = false;
        std::optional<DirectComposedFrame> frame;
    };
    id<MTLDevice> device=MTLCreateSystemDefaultDevice();
    DirectCompositionPool renderer{device};
    std::unique_ptr<Direct008Component> component;
    DirectNV12 converter;
    std::unique_ptr<Direct008Broker> broker;
    Session closedSession{};
    SwapHandles l{},r{};
    int w,h;
    template<class F> void serial(F task){dispatch_sync(broker->queue(), ^{task();});}
    template<class T> static T await(std::promise<T>& signal){
        auto f=signal.get_future();
        check(f.wait_for(std::chrono::seconds(10))==std::future_status::ready,"callback timeout");
        return f.get();
    }
    std::shared_ptr<DirectStereoEncoder> encoder;
    std::deque<std::shared_ptr<Composition>> compositions;
    std::deque<std::function<void()>> tasks;
    unsigned current=2;
    bool replaceOnRelease=true;
    dispatch_queue_t renderQueue=dispatch_queue_create("direct.codec.compose",DISPATCH_QUEUE_SERIAL);
    dispatch_group_t drain=dispatch_group_create();
    void advance(){
        tasks.pop_front();
        if(!tasks.empty())tasks.front()();
        dispatch_group_leave(drain);
    }
public:
    DirectCodecFixture(int width,int height,int rate,CMVideoCodecType codec):
        w(width),h(height),encoder(DirectStereoEncoder::open(w,h,rate,codec)){
        check(bool(encoder),"encoder");
        check(renderer.configure(2*w,h)&&converter.setup(device,w,h),"Metal setup");
        auto leases=std::make_shared<StereoLeases>([device newCommandQueue],1);
        {
            auto old=Direct008Broker::open(leases,[device newCommandQueue],Route::indexViaPico,10,20,w,h,2);
            check(bool(old),"open previous session");
            auto* previous=old.get();
            auto* closed=&closedSession;
            dispatch_sync(previous->queue(),^{
                check(previous->close([closed](Session session){*closed=session;}),"close previous session");
            });
            check(closedSession==previous->session(),"previous session drained");
        }
        broker=Direct008Broker::open(leases,[device newCommandQueue],Route::indexViaPico,10,20,w,h,2);
        check(bool(broker),"open");
        check(broker->session().generation>closedSession.generation,"reopened broker generation");
        serial([&]{
            component=std::make_unique<Direct008Component>(*broker,10,w,h);
            vr::IVRDriverDirectModeComponent& api=*component;
            using API=vr::IVRDriverDirectModeComponent;
            API::SwapTextureSetDesc_t d{uint32_t(w),uint32_t(h),MTLPixelFormatBGRA8Unorm,1};
            API::SwapTextureSet_t out{};
            api.CreateSwapTextureSet(11,&d,&out);
            check(!out.rSharedTextureHandles[0],"wrong owner");
            d.nSampleCount=2;
            api.CreateSwapTextureSet(10,&d,&out);
            check(!out.rSharedTextureHandles[0],"sample count");
            d.nSampleCount=1;
            for(auto dst:{&l,&r}){
                api.CreateSwapTextureSet(10,&d,&out);
                check(out.rSharedTextureHandles[0],"create");
                std::copy_n(out.rSharedTextureHandles,3,dst->begin());
            }
            api.DestroyAllSwapTextureSets(11);
            vr::SharedTextureHandle_t members[2]{l[0],r[1]};
            uint32_t indices[2]{};
            api.GetNextSwapTextureSetIndex(members,&indices);
            check(indices[0]==1 && indices[1]==2,"rotation");
            Direct008Host::Eye eyes[2]{};
            eyes[0].hTexture=l[0]; eyes[1].hTexture=r[0];
            for(auto& eye:eyes)eye.bounds.uMax=eye.bounds.vMax=1;
            auto bindTest=[&](auto a,auto b){
                auto unexpected=[](auto,auto)->bool{std::abort();};
                return component->bind({a,b},unexpected,unexpected,brokerUptimeNs()+5000000000ULL,
                    [](auto,auto){std::abort();},[](auto,auto){std::abort();});
            };
            api.SubmitLayer(eyes);
            auto stale=bindTest(l[0],r[0]);
            check(stale,"initial bind");
            api.Present(stale+42);
            check(!component->accepted(),"wrong token");
            api.SubmitLayer(eyes);
            auto fresh=bindTest(l[0],r[0]);
            check(fresh && fresh!=stale,"rebind");
            api.Present(stale);
            check(!component->accepted(),"replay");
            api.SubmitLayer(eyes);
            check(!bindTest(r[0],l[0]),"wrong eyes");
            api.Present(0);
            api.SubmitLayer(eyes);
            api.SubmitLayer(eyes);
            check(!bindTest(l[0],r[0]),"multiple layers");
            api.Present(0);
            eyes[0].bounds.uMax=.5f;
            api.SubmitLayer(eyes);
            check(!bindTest(l[0],r[0]),"partial bounds");
            api.Present(0);
            eyes[0].bounds.uMax=1;
            auto unexpected=[](auto,auto){std::abort();};
            api.SubmitLayer(eyes);
            auto fail=[](auto,auto){return false;};
            check(!component->bind({l[0],r[0]},fail,fail,brokerUptimeNs(),unexpected,unexpected),"expired");
            api.Present(0);
            api.SubmitLayer(eyes);
            bool attempted=false;
            auto partial=component->bind({l[0],r[0]},[](auto,auto){return true;},
                [&](auto,auto){attempted=true;return false;},brokerUptimeNs()+5000000000ULL,unexpected,unexpected);
            check(partial,"partial producer bind");
            api.Present(partial);
            check(attempted && !component->accepted(),"second eye failure");
            attempted=false;
            api.SubmitLayer(eyes);
            auto refused=component->bind({l[0],r[0]},[&](auto,auto){attempted=true;return false;},
                [](auto,auto)->bool{std::abort();},brokerUptimeNs()+5000000000ULL,unexpected,unexpected);
            check(refused,"bind failure case");
            api.Present(refused);
            check(attempted && !component->accepted(),"producer failure");
            vr::SharedTextureHandle_t previous[2]{l[2],r[2]};
            api.GetNextSwapTextureSetIndex(previous,&indices);
            check(!indices[0] && !indices[1],"uncommitted pair reusable");
            api.DestroySwapTextureSet(l[2]);
            api.GetNextSwapTextureSetIndex(members,&indices);
            check(indices[0]==UINT32_MAX && indices[1]==UINT32_MAX,"destroy");
            api.CreateSwapTextureSet(10,&d,&out);
            check(out.rSharedTextureHandles[0] && out.rSharedTextureHandles[0]!=l[0],"replace");
            std::copy_n(out.rSharedTextureHandles,3,l.begin());
        });
    }
    ~DirectCodecFixture(){
        check(!dispatch_group_wait(drain,dispatch_time(DISPATCH_TIME_NOW,10*NSEC_PER_SEC)),"producer drain");
        std::promise<void> done;
        serial([&]{component->DestroyAllSwapTextureSets(10);component.reset();check(broker->close([&](auto){done.set_value();}),"close");});
        await(done);
        encoder->close();
    }
    void frame(const int* markers,CMTime pts,bool swap,DirectStereoEncoder::Output output){
        const auto cutoff=brokerUptimeNs()+5000000000ULL;
        metalvr::ComposeFrame scene;
        metalvr::ComposeLayer projection;
        projection.type=MVR_LAYER_PROJECTION;
        std::vector<uint32_t> pixels(w*h);
        for(int i=0;i<2;i++){
            auto desc=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                width:w height:h mipmapped:NO];
            desc.storageMode=MTLStorageModeShared;
            auto tex=[device newTextureWithDescriptor:desc];
            check(tex!=nil,"projection");
            for(int half=0;half<2;half++){
                double y=(markers[i]+(half?0:20)-16)*255./219.,u=i?12:-12,v=-u;
                auto byte=[](double a){return uint32_t(std::clamp(std::lround(a),0L,255L));};
                uint32_t bgra=0xff000000u|(byte(y+1.793*v)<<16)|(byte(y-.213*u-.533*v)<<8)|byte(y+2.112*u);
                std::fill_n(pixels.begin()+half*w*h/2,w*h/2,bgra);
            }
            [tex replaceRegion:MTLRegionMake2D(0,0,w,h) mipmapLevel:0 withBytes:pixels.data() bytesPerRow:4*w];
            projection.views[i].texture=tex;
            projection.views[i].rect={0,0,w,h};
        }
        scene.layers.push_back(projection);
        auto input=encoder->reserve(pts,std::move(output));
        check(bool(input),"encoder capacity");
        dispatch_group_enter(drain);
        auto owner=this;
        dispatch_group_async(drain,renderQueue,^{
            @autoreleasepool { owner->submit(scene,input,swap,cutoff); }
        });
    }
private:
    void submit(const metalvr::ComposeFrame& scene,DirectStereoEncoder::Input input,bool swap,uint64_t cutoff){
        auto pending=std::make_shared<Composition>();
        pending->session=broker->session();
        pending->input=std::move(input);
        pending->swap=swap;
        pending->cutoff=cutoff;
        compositions.push_back(pending);
        auto owner=this;
        if (!renderer.submit(scene,[owner,pending](CVPixelBufferRef buffer){
            dispatch_group_async(owner->drain,owner->renderQueue,^{
                @autoreleasepool { owner->completed(pending,buffer); }
            });
        })) completed(pending,nullptr);
    }

    void completed(const std::shared_ptr<Composition>& pending,CVPixelBufferRef buffer){
        pending->frame=DirectComposedFrame::adopt(buffer,device,w,h);
        pending->ready=true;
        while (!compositions.empty() && compositions.front()->ready) {
            auto next=std::move(compositions.front());
            compositions.pop_front();
            if (next->frame) {
                present(next->session,std::move(*next->frame),std::move(next->input),next->swap,next->cutoff);
            } else {
                next->input(nullptr,nullptr);
                dispatch_group_leave(drain);
            }
        }
    }

    bool createLeft(){
        using API=vr::IVRDriverDirectModeComponent;
        API::SwapTextureSetDesc_t d{uint32_t(w),uint32_t(h),MTLPixelFormatBGRA8Unorm,1};
        API::SwapTextureSet_t out{};
        component->CreateSwapTextureSet(10,&d,&out);
        if(!out.rSharedTextureHandles[0])return false;
        check(out.rSharedTextureHandles[0]!=l[0],"retired handle reused");
        std::copy_n(out.rSharedTextureHandles,3,l.begin());
        return true;
    }
    void present(Session session,DirectComposedFrame composed,DirectStereoEncoder::Input input,bool swap,uint64_t cutoff){
        auto task=[this,session,composed,input,swap,cutoff]{
            vr::IVRDriverDirectModeComponent& api=*component;
            vr::SharedTextureHandle_t members[2]{l[current],r[current]};
            uint32_t next[2]{};
            api.GetNextSwapTextureSetIndex(members,&next);
            check(next[0]==(current+1)%3 && next[0]==next[1],"live rotation");
            auto slot=current=next[0];
            Direct008Host::Eye eyes[2]{};
            eyes[0].hTexture=l[slot];eyes[1].hTexture=r[slot];
            for(auto& eye:eyes)eye.bounds.uMax=eye.bounds.vMax=1;
            if(replaceOnRelease){
                auto unexpected=[](auto,auto){std::abort();};
                check(!component->presentCompleted(closedSession,eyes,composed,cutoff,unexpected,unexpected),
                      "old session completion with valid current eye handles");
                check(!component->presentCompleted(session,eyes,composed,brokerUptimeNs(),unexpected,unexpected),
                      "expired composition");
                api.SubmitLayer(eyes);
                check(!component->presentCompleted(session,eyes,composed,cutoff,unexpected,unexpected),
                      "completion cannot replace a submitted layer");
                auto open=component->bind({l[slot],r[slot]},composed.eye(0),composed.eye(1),cutoff,
                                          unexpected,unexpected);
                check(open!=0,"submitted layer survived completion");
                check(!component->presentCompleted(session,eyes,composed,cutoff,unexpected,unexpected),
                      "completion cannot replace bound Present");
                api.Present(open+1);
                check(!component->accepted(),"cancel probe");
            }
            auto token=component->presentCompleted(session,eyes,composed,cutoff,
                [this,input,swap](auto,auto outcome){
                    check(bool(outcome.layer),"publish");
                    if(replaceOnRelease){
                        component->DestroySwapTextureSet(l[current]);
                        check(!createLeft(),"busy set must stay pinned");
                    }
                    check(broker->consume(outcome.layer->ticket,[this,input,swap](auto cmd,auto a,auto b){
                        return converter.stereo(cmd,a,b,[input,swap](auto x,auto y){
                            if(swap)std::swap(x,y);
                            input(x,y);
                        });
                    }),"consume");
                },[this](auto,auto reason){
                    check(reason==ReleaseReason::consumed,"release");
                    if(replaceOnRelease){
                        check(createLeft(),"replace retired set");
                        replaceOnRelease=false;
                    }
                    advance();
                });
            check(token!=0,"present");
            api.SubmitLayer(eyes);
            api.Present(token);
            check(!component->accepted(),"in-flight replay");
            vr::SharedTextureHandle_t previous[2]{l[(slot+2)%3],r[(slot+2)%3]};
            uint32_t indices[2]{};
            api.GetNextSwapTextureSetIndex(previous,&indices);
            check(indices[0]==(slot+1)%3 && indices[1]==(slot+1)%3,"in-flight slots protected");
        };
        auto owner=this;
        dispatch_async(broker->queue(),^{
            owner->tasks.emplace_back(task);
            if(owner->tasks.size()==1)owner->tasks.front()();
        });
    }
};
}
