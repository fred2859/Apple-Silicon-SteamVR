#pragma once
#include "Direct008Component.hpp"
#include <atomic>
#include <deque>
#include <utility>

namespace pico::native_bridge {
// One dispatcher per connection. Submit in render order. Keep the dispatcher,
// component and broker alive through the last callback and broker queue drain.
// Callbacks run on the broker queue and must not block, throw or destroy owners.
class DirectFrameDispatch {
public:
    using Eyes = Direct008Host::Eye[2];
    using Prepare = std::function<bool(Eyes&,const DirectComposedFrame&)>;
    using Started = std::function<void(vr::SharedTextureHandle_t,const Eyes&)>;
    enum class Result { consumed, consumerFailed, rejected, expired, cancelled, failed };
    using Finish = std::function<void(Result)>;
private:
    struct Request {
        DirectComposedFrame frame;
        uint64_t cutoff;
        Prepare prepare;
        Encode encode;
        Finish finish;
        Started started;
    };
    Direct008Broker& broker;
    Direct008Component& component;
    const Session session;
    // Count queued GCD blocks as well as pending and active frames. Closing
    // and reserving a slot share a single atomic linearization point.
    static constexpr unsigned closed = 4;
    std::atomic<unsigned> admission{0};
    std::deque<std::shared_ptr<Request>> pending;

    bool drainRequested=false;
    std::function<void()> onDrain;
    void notifyIfDrained(){
        if(!onDrain || admission.load()!=closed) return;
        auto callback=std::exchange(onDrain,{});
        // Leave the release callback stack before permitting destruction.
        dispatch_async(broker.queue(),^{callback();});
    }
    void complete(Result result){
        dispatch_assert_queue(broker.queue());
        auto finish=std::move(pending.front()->finish);
        pending.pop_front();
        admission.fetch_sub(1);
        finish(result);
        if(!pending.empty()) start();
        else notifyIfDrained();
    }
    void start(){
        dispatch_assert_queue(broker.queue());
        auto& req=*pending.front();
        if(admission.load() & closed) return complete(Result::cancelled);
        if(brokerUptimeNs()>=req.cutoff) return complete(Result::expired);
        Eyes eyes{};
        if(!req.prepare(eyes,req.frame)) return complete(Result::rejected);
        if(brokerUptimeNs()>=req.cutoff) return complete(Result::expired);
        auto token=component.presentCompleted(session,eyes,req.frame,req.cutoff,
            [this](auto,auto outcome){
                using Outcome=Direct008Broker::Outcome;
                if(!outcome.layer){
                    return complete(outcome.outcome==Outcome::expired ? Result::expired :
                                    outcome.outcome==Outcome::cancelled ? Result::cancelled : Result::failed);
                }
                // Even a synchronous encode failure gets a deferred release.
                // Only this receipt permits reuse of the published swap pair.
                broker.consume(outcome.layer->ticket,pending.front()->encode);
            },[this](auto,ReleaseReason reason){
                complete(reason==ReleaseReason::consumed ? Result::consumed :
                         reason==ReleaseReason::consumerFailed ? Result::consumerFailed : Result::cancelled);
            });
        if(!token) return complete(brokerUptimeNs()>=req.cutoff ? Result::expired : Result::rejected);
        if(req.started) req.started(token,eyes);
    }
public:
    DirectFrameDispatch(Direct008Broker& b,Direct008Component& c)
        :broker(b),component(c),session(b.session()){}
    // False means no callback. Every admission produces exactly one Finish.
    bool submit(Session origin,DirectComposedFrame frame,uint64_t cutoff,
                Prepare prepare,Encode encode,Finish finish,Started started={}){
        if(origin!=session || !prepare || !encode || !finish || brokerUptimeNs()>=cutoff) return false;
        auto request=std::make_shared<Request>(Request{std::move(frame),cutoff,std::move(prepare),
            std::move(encode),std::move(finish),std::move(started)});
        auto count=admission.load();
        do {
            if(count>=3) return false;
        } while(!admission.compare_exchange_weak(count,count+1));
        auto owner=this;
        dispatch_async(broker.queue(),^{
            owner->pending.push_back(request);
            if(owner->pending.size()==1) owner->start();
        });
        return true;
    }
    // The active transfer finishes normally. Cancel waiting work in FIFO order.
    void close(){admission.fetch_or(closed);}
    // Stop submitters before destroying the owner. The callback runs once on
    // the broker queue after every admitted request has returned from Finish.
    bool closeAndDrain(std::function<void()> callback){
        dispatch_assert_queue(broker.queue());
        if(!callback || drainRequested) return false;
        drainRequested=true;
        close();
        onDrain=std::move(callback);
        notifyIfDrained();
        return true;
    }
};
}
