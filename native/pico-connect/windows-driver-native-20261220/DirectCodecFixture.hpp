#pragma once
#include "DirectCompositionOrder.hpp"
#include "DirectCompositionPool.hpp"
#include "DirectNV12.hpp"
#include <future>
#include <thread>
#include "Direct008Component.hpp"
#include "DirectStereoEncoder.hpp"
#include <algorithm>
#include <cmath>
#include "DirectStereoVideo.hpp"

namespace fixture {
using namespace pico::native_bridge;
inline void check(bool ok,const char* name) {
    if(!ok){fprintf(stderr,"Direct codec fixture failed %s\n",name);std::abort();}
}


// The renderer queue owns composition order. The broker receives completed
// frames in that order and holds its own lease through stereo consumption.
class DirectCodecFixture {
    id<MTLDevice> device=MTLCreateSystemDefaultDevice();
    DirectCompositionPool renderer{device};
    std::unique_ptr<Direct008Component> component;
    DirectNV12 converter;
    std::unique_ptr<Direct008Broker> broker;
    Session closedSession{};
    Direct008Component::StereoSets sets{};
    SwapHandles &l=sets[0], &r=sets[1];
    int w,h,hz;
    CMVideoCodecType videoCodec;
    template<class F> void serial(F task){dispatch_sync(broker->queue(), ^{task();});}
    template<class T> static T await(std::promise<T>& signal,int line=__builtin_LINE()){
        auto f=signal.get_future();
        if(f.wait_for(std::chrono::seconds(10))!=std::future_status::ready){fprintf(stderr,"Timeout at line %d\n",line);std::abort();}
        return f.get();
    }
    std::shared_ptr<DirectStereoEncoder> encoder;
    std::unique_ptr<DirectCompositionOrder> order;
    using Dispatch=DirectFrameDispatch;
    std::unique_ptr<Dispatch> frames;
    bool probe=true;
    unsigned current=2;
    bool replaceOnRelease=true;
    dispatch_queue_t renderQueue=dispatch_queue_create("direct.codec.compose",DISPATCH_QUEUE_SERIAL);
    dispatch_group_t drain=dispatch_group_create();
public:
    DirectCodecFixture(int width,int height,int rate,CMVideoCodecType codec):
        w(width),h(height),hz(rate),videoCodec(codec),encoder(DirectStereoEncoder::open(w,h,rate,codec)){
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
        order=std::make_unique<DirectCompositionOrder>(renderQueue,*broker,device,w,h);
        check(broker->session().generation>closedSession.generation,"reopened broker generation");
        serial([&]{
            component=std::make_unique<Direct008Component>(*broker,10,w,h);
            frames=std::make_unique<Dispatch>(*broker,*component);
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
            api.CreateSwapTextureSet(10,&d,&out);
            auto existing=out.rSharedTextureHandles[0];
            check(existing && !component->createStereoSets(),"partial allocation");
            api.CreateSwapTextureSet(10,&d,&out);
            check(out.rSharedTextureHandles[0],"partial rollback recovered slot");
            vr::SharedTextureHandle_t pair[2]{existing,out.rSharedTextureHandles[0]};
            uint32_t kept[2]{};
            api.GetNextSwapTextureSetIndex(pair,&kept);
            check(kept[0]==1 && kept[1]==1,"partial rollback preserved existing set");
            api.DestroyAllSwapTextureSets(10);
            auto allocated=component->createStereoSets();
            check(bool(allocated),"allocate stereo");
            sets=*allocated;
            auto staleSets=sets;
            staleSets[0][0]=existing;
            Dispatch::Eyes unused{};
            check(!component->nextStereoEyes(staleSets,current,unused) && current==2 &&
                  !unused[0].hTexture && !unused[1].hTexture,"stale set must not advance");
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
        auto* ordered=order.get();
        dispatch_sync(renderQueue, ^{ordered->close();});
        std::promise<void> done;
        serial([&]{
            check(frames->closeAndDrain([this,&done]{
                frames.reset();
                component->DestroyAllSwapTextureSets(10);
                component.reset();
                check(broker->close([&done](auto){done.set_value();}),"close");
            }),"close dispatcher");
        });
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
        auto done=order->reserve(cutoff,[this,input,swap](Session session,uint64_t deadline,
                                                     std::optional<DirectComposedFrame> frame){
            if(frame) present(session,std::move(*frame),input,swap,deadline);
            else {
                input(nullptr,nullptr);
                dispatch_group_leave(drain);
            }
        });
        if(!done){
            input(nullptr,nullptr);
            dispatch_group_leave(drain);
        } else if(!renderer.submit(scene,done)) done(nullptr);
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
    void probeDispatch(const DirectComposedFrame& frame){
        using Result=Dispatch::Result;
        Dispatch cancelled(*broker,*component);
        std::promise<void> done,closed;
        unsigned index=0;
        bool cancelledFinished=false;
        auto session=broker->session();
        auto cutoff=brokerUptimeNs()+5000000000ULL;
        auto fail=[](auto,auto,auto){return false;};
        auto reject=[](auto&,const auto&){return false;};
        auto unexpected=[](Result){std::abort();};
        serial([&]{
            // Admission runs before any of the queued blocks can execute.
            check(!frames->submit(closedSession,frame,cutoff,reject,fail,unexpected),"stale dispatch");
            check(!frames->submit(session,frame,brokerUptimeNs(),reject,fail,unexpected),"expired dispatch");
            check(frames->submit(session,frame,cutoff,[this](auto& eyes,const auto&){
                eyes[0].hTexture=l[2];eyes[1].hTexture=r[2];
                for(auto& eye:eyes)eye.bounds.uMax=eye.bounds.vMax=1;
                return true;
            },fail,[&](Result result){
                check(index++==0 && result==Result::consumerFailed,"failed consumer releases first");
            }),"consumer failure admission");
            for(unsigned n=1;n<3;n++){
                check(frames->submit(session,frame,cutoff,reject,fail,[&,n](Result result){
                    check(index++==n && result==Result::rejected,"FIFO rejection");
                    if(n==2)done.set_value();
                }),"queue admission");
            }
            check(!frames->submit(session,frame,cutoff,reject,fail,unexpected),"queue bounded");
            check(cancelled.submit(session,frame,cutoff,reject,fail,[&](Result result){
                check(result==Result::cancelled,"cancel pending");
                cancelledFinished=true;
            }),"close admission");
            check(!cancelled.closeAndDrain({}),"empty drain");
            check(cancelled.closeAndDrain([&]{
                check(cancelledFinished,"drain after queued cancellation");
                closed.set_value();
            }),"register drain");
            check(!cancelled.closeAndDrain([]{std::abort();}),"duplicate drain");
            check(!cancelled.submit(session,frame,cutoff,reject,fail,unexpected),"closed dispatch");
        });
        await(done);
        await(closed);
        Dispatch retiring(*broker,*component);
        std::promise<void> retired;
        unsigned completions=0;
        serial([&]{
            check(retiring.submit(session,frame,cutoff,[this](auto& eyes,const auto&){
                eyes[0].hTexture=l[2];eyes[1].hTexture=r[2];
                for(auto& eye:eyes)eye.bounds.uMax=eye.bounds.vMax=1;
                return true;
            },fail,[&](Result result){
                check(completions++==0 && result==Result::consumerFailed,"release active on close");
            },[&](auto,const auto&){
                check(retiring.closeAndDrain([&]{
                    check(completions==2,"drain after both callbacks");
                    retired.set_value();
                }),"active close");
            }),"retire admission");
            check(retiring.submit(session,frame,cutoff,reject,fail,[&](Result result){
                check(completions++==1 && result==Result::cancelled,"cancel behind active");
            }),"retire queued");
        });
        await(retired);
        std::promise<void> expired;
        serial([&]{
            auto deadline=brokerUptimeNs()+10000000ULL;
            check(frames->submit(session,frame,deadline,[](auto&,const auto&)->bool{std::abort();},fail,[&](Result result){
                check(result==Result::expired,"queued deadline before slot selection");
                expired.set_value();
            }),"queued expiry admission");
            // Test only. Hold the serial queue until the admitted frame expires.
            std::this_thread::sleep_for(std::chrono::milliseconds(12));
        });
        await(expired);
        serial([]{});
        auto leases=std::make_shared<StereoLeases>([device newCommandQueue],1);
        Session previous{};
        for(auto route:{Route::physicalPico,Route::indexViaPico}){
            std::shared_ptr<DirectStereoConnection> connection=DirectStereoConnection::open(leases,[device newCommandQueue],route,10,20,10,w,h);
            check(bool(connection),"open stereo connection");
            auto active=connection->session();
            check(active.generation>previous.generation,"fresh generation");
            check(!connection->submit(previous,frame,cutoff,fail,unexpected),"stale connection");
            std::promise<Session> drained;
            auto video=DirectStereoEncoder::open(w,h,hz,videoCodec);
            auto conversion=std::make_shared<DirectNV12>();
            check(video && conversion->setup(device,w,h),"connection codec");
            auto q=dispatch_queue_create("direct.fixture.order",DISPATCH_QUEUE_SERIAL);
            DirectStereoVideo stream(q,connection,conversion,video);
            std::promise<bool> encoded,consumed;
            unsigned samples=0,finishes=0;
            auto output=[&](auto left,auto right){
                auto pts=CMTimeMake(++samples,hz);
                check(left && right && left!=right &&
                      !CMTimeCompare(CMSampleBufferGetPresentationTimeStamp(left),pts) &&
                      !CMTimeCompare(CMSampleBufferGetPresentationTimeStamp(right),pts),"ordered timestamps");
                if(samples==2)encoded.set_value(true);
            };
            auto finish=[&](Result r){
                dispatch_assert_queue(q);
                check(r==Result::consumed,"ordered consumption");
                if(++finishes==2)consumed.set_value(true);
            };
            DirectCompositionOrder::Completion first;
            auto run=[&]{
                check(!stream.reserve(CMTimeMake(1,hz),0,output,finish),"expired admission");
                first=stream.reserve(CMTimeMake(1,hz),cutoff,output,finish);
                auto second=stream.reserve(CMTimeMake(2,hz),cutoff,output,finish);
                check(first && second,"reserve ordered pair");
                second(frame.retainForTest());
            };
            dispatch_sync(q,^{run();});
            auto resumeFirst=[&]{
                check(stream.waitingForFirst(),"completed second held until first");
                first(frame.retainForTest());
            };
            dispatch_sync(q,^{resumeFirst();});
            check(await(consumed) && await(encoded),"reverse callbacks");
            auto stop=[&]{
                stream.close();
                check(!stream.reserve(CMTimeMake(3,hz),cutoff,output,finish),"closed reservation");
            };
            dispatch_sync(q,^{stop();});
            std::promise<bool> lastEncoded;
            auto ticket=video->reserve(CMTimeMake(3,hz),[&](auto a,auto b){lastEncoded.set_value(a && b);});
            check(submitStereoVideo(*connection,active,frame,cutoff,conversion,std::move(ticket),[&](Result r){
                check(r==Result::consumed,"connection consumed");
                check(connection->close([&](Session ended){drained.set_value(ended);}),"close from finish");
            }),"connection admission");
            check(await(drained)==active,"drained generation");
            check(!connection->close([](Session){std::abort();}),"duplicate connection close");
            check(!connection->submit(active,frame,cutoff,fail,unexpected),"closed connection");
            check(await(lastEncoded),"stereo output through connection drain");
            std::promise<bool> rejected;
            auto late=video->reserve(CMTimeMake(4,hz),[&](auto a,auto b){ rejected.set_value(!a && !b); });
            auto retained=late; // Cancellation must not wait for the last copy.
            check(bool(retained),"late reservation");
            check(!submitStereoVideo(*connection,active,frame,cutoff,std::make_shared<DirectNV12>(),
                                     std::move(late),unexpected),"late ticket rejected");
            check(await(rejected),"late ticket cancelled");
            video->close();
            previous=active;
        }
        // Test-only gate holds the encoder while the public owner disappears.
        auto dropping=DirectStereoConnection::open(leases,[device newCommandQueue],Route::indexViaPico,10,20,10,w,h);
        check(bool(dropping),"reopen");
        auto live=dropping->session();
        auto entered=std::make_shared<std::promise<void>>();
        std::promise<void> resume;
        auto gate=resume.get_future().share();
        auto released=std::make_shared<std::promise<Result>>();
        auto cancelledFrame=std::make_shared<std::promise<Result>>();
        auto stall=[entered,gate](auto,auto,auto){
            entered->set_value();
            check(gate.wait_for(std::chrono::seconds(5))==std::future_status::ready,"encoder gate");
            return false;
        };
        check(dropping->submit(live,frame,cutoff,stall,[released](Result r){released->set_value(r);}),
              "active admission");
        await(*entered);
        check(dropping->submit(live,frame,cutoff,fail,[cancelledFrame](Result r){cancelledFrame->set_value(r);}),
              "queued admission");
        dropping.reset();
        resume.set_value();
        check(await(*released)==Result::consumerFailed,"owner dropped in flight");
        check(await(*cancelledFrame)==Result::cancelled,"queued after owner dropped");
    }
    void present(Session session,DirectComposedFrame composed,DirectStereoEncoder::Input input,bool swap,uint64_t cutoff){
        if(probe){probe=false;probeDispatch(composed);}
        auto prepare=[this,session,cutoff](Dispatch::Eyes& eyes,const DirectComposedFrame& composed){
            vr::IVRDriverDirectModeComponent& api=*component;
            auto expected=(current+1)%3;
            if(!component->nextStereoEyes(sets,current,eyes)) return false;
            auto slot=current;
            check(slot==expected && eyes[0].hTexture==l[slot] && eyes[1].hTexture==r[slot],"live rotation");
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
            return true;
        };
        auto encode=[this,input,swap](auto cmd,auto a,auto b){
            if(replaceOnRelease){
                component->DestroySwapTextureSet(l[current]);
                check(!createLeft(),"busy set must stay pinned");
            }
            return converter.stereo(cmd,a,b,[input,swap](auto x,auto y){
                if(swap)std::swap(x,y);
                input(x,y);
            });
        };
        auto finish=[this](Dispatch::Result result){
            check(result==Dispatch::Result::consumed,"release");
            if(replaceOnRelease){
                check(createLeft(),"replace retired set");
                replaceOnRelease=false;
            }
            dispatch_group_leave(drain);
        };
        auto started=[this](auto token,const Dispatch::Eyes& eyes){
            vr::IVRDriverDirectModeComponent& api=*component;
            auto slot=current;
            api.SubmitLayer(eyes);
            api.Present(token);
            check(!component->accepted(),"in-flight replay");
            vr::SharedTextureHandle_t previous[2]{l[(slot+2)%3],r[(slot+2)%3]};
            uint32_t indices[2]{};
            api.GetNextSwapTextureSetIndex(previous,&indices);
            check(indices[0]==(slot+1)%3 && indices[1]==(slot+1)%3,"in-flight slots protected");
        };
        if(!frames->submit(session,std::move(composed),cutoff,prepare,encode,finish,started)){
            input(nullptr,nullptr);
            dispatch_group_leave(drain);
        }
    }
};
}
