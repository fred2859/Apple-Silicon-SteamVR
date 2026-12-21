#pragma once
#include "DirectFrameDispatch.hpp"
#include "DirectCompositionOrder.hpp"

namespace pico::native_bridge {
// Owns the Direct008 resources for one established external route. The caller
// supplies the original session from composition, never a replacement on retry.
// Finish and Drained run on the private broker queue and must not block.
class DirectStereoConnection {
    struct State {
        std::unique_ptr<Direct008Broker> broker;
        std::unique_ptr<Direct008Component> component;
        Direct008Component::StereoSets sets{};
        unsigned current=2;
        uint32_t pid,width,height;
        id<MTLDevice> device;
        std::unique_ptr<DirectFrameDispatch> frames;
        std::atomic<bool> closing{false};
    };
    const std::shared_ptr<State> state;
    explicit DirectStereoConnection(std::shared_ptr<State> s):state(std::move(s)){}
public:
    DirectStereoConnection(const DirectStereoConnection&)=delete;
    DirectStereoConnection& operator=(const DirectStereoConnection&)=delete;
    static std::unique_ptr<DirectStereoConnection> open(std::shared_ptr<StereoLeases> leases,
        id<MTLCommandQueue> queue,Route route,Peer producer,Peer consumer,uint32_t pid,
        uint32_t width,uint32_t height){
        if(!pid) return {};
        auto s=std::make_shared<State>();
        s->pid=pid; s->width=width; s->height=height; s->device=queue.device;
        s->broker=Direct008Broker::open(std::move(leases),queue,route,producer,consumer,width,height,2);
        if(!s->broker) return {};
        dispatch_sync(s->broker->queue(),^{
            s->component=std::make_unique<Direct008Component>(*s->broker,pid,width,height);
            auto sets=s->component->createStereoSets();
            if(!sets){
                s->broker->close([](Session){});
                return;
            }
            s->sets=*sets;
            s->frames=std::make_unique<DirectFrameDispatch>(*s->broker,*s->component);
        });
        if(!s->frames) return {};
        return std::unique_ptr<DirectStereoConnection>(new DirectStereoConnection(std::move(s)));
    }
    DirectCompositionOrder compositionOrder(dispatch_queue_t queue) const {
        return {queue,*state->broker,state->device,state->width,state->height};
    }
    bool closing() const {return state->closing.load();}
    Session session() const {return state->broker->session();}
    bool submit(Session origin,DirectComposedFrame frame,uint64_t cutoff,Encode encode,
                DirectFrameDispatch::Finish finish){
        auto s=state;
        return s->frames->submit(origin,std::move(frame),cutoff,
            [owner=s.get()](DirectFrameDispatch::Eyes& eyes,const DirectComposedFrame&){
                return owner->component->nextStereoEyes(owner->sets,owner->current,eyes);
            },std::move(encode),std::move(finish));
    }
    // Retain the resources independently of the caller through the last release.
    bool close(Direct008Broker::Drained drained){
        auto s=state;
        if(!drained || s->closing.exchange(true)) return false;
        s->frames->close();
        dispatch_async(s->broker->queue(),^{
            s->frames->closeAndDrain([s,drained]{
                s->component->DestroyAllSwapTextureSets(s->pid);
                s->broker->close(drained);
            });
        });
        return true;
    }
    ~DirectStereoConnection(){close([](Session){});}
};
}
