#pragma once
#include "DirectStereoConnection.hpp"
#include "DirectNV12.hpp"
#include "DirectStereoEncoder.hpp"

namespace pico::native_bridge {
// Reserve in original presentation order before composition. Transfer the
// last input copy here. GPU release and compressed output are separate events.
// Use a dedicated converter per connection, and drain output before reuse.
inline bool submitStereoVideo(DirectStereoConnection& connection, Session origin,
        DirectComposedFrame frame, uint64_t cutoff, std::shared_ptr<DirectNV12> converter,
        DirectStereoEncoder::Input input, DirectFrameDispatch::Finish finish){
    if(!input) return false;
    if(!converter || !finish){ input(nullptr,nullptr); return false; }
    // Cancel rejected reservations explicitly, even if another queue retains a copy.
    // Retain a copy in the Metal completion handler until both eyes are ready.
    bool accepted=connection.submit(origin,std::move(frame),cutoff,
        [converter=std::move(converter),input](auto cmd,auto left,auto right){
            return converter->stereo(cmd,left,right,input);
        },[input,finish=std::move(finish)](DirectFrameDispatch::Result result){
            if(result!=DirectFrameDispatch::Result::consumed) input(nullptr,nullptr);
            finish(result);
        });
    if(!accepted) input(nullptr,nullptr);
    return accepted;
}

// One producer per connection. Reserve on the render queue before submitting
// composition. A successful reservation requires one +1 buffer or nullptr.
// Finish runs on the render queue. Encoded samples remain on the codec queue.
class DirectStereoVideo {
    dispatch_queue_t render;
    std::shared_ptr<DirectStereoConnection> connection;
    std::shared_ptr<DirectNV12> converter;
    std::shared_ptr<DirectStereoEncoder> encoder;
    DirectCompositionOrder order;
public:
    DirectStereoVideo(dispatch_queue_t queue,std::shared_ptr<DirectStereoConnection> link,
                      std::shared_ptr<DirectNV12> conversion,std::shared_ptr<DirectStereoEncoder> video)
        :render(queue),connection(std::move(link)),converter(std::move(conversion)),
         encoder(std::move(video)),order(connection->compositionOrder(queue)){}
    DirectStereoVideo(const DirectStereoVideo&)=delete;
    DirectCompositionOrder::Completion reserve(CMTime pts,uint64_t cutoff,
            DirectStereoEncoder::Output output,DirectFrameDispatch::Finish finish){
        dispatch_assert_queue(render);
        if(!finish || !output || !encoder || !converter || connection->closing() ||
           !order.available(cutoff)) return {};
        // Reserve the composition slot first. A refused timestamp must never
        // advance the codec or cancel an unrelated interframe reference.
        auto ticket=std::make_shared<DirectStereoEncoder::Input>();
        auto done=order.reserve(cutoff,[link=connection,conversion=converter,ticket,
                queue=render,finish=std::move(finish)](Session origin,uint64_t deadline,
                                                     std::optional<DirectComposedFrame> frame){
            using Result=DirectFrameDispatch::Result;
            auto input=std::move(*ticket);
            if(!input) return;
            if(!frame){
                input(nullptr,nullptr);
                finish(brokerUptimeNs()>=deadline ? Result::expired : Result::cancelled);
                return;
            }
            auto report=[queue,finish](Result result){dispatch_async(queue,^{finish(result);});};
            if(!submitStereoVideo(*link,origin,std::move(*frame),deadline,conversion,
                                  std::move(input),report)) finish(Result::rejected);
        });
        if(!done) return {};
        *ticket=encoder->reserve(pts,std::move(output));
        if(!*ticket){done(nullptr);return {};}
        return done;
    }
#ifdef DIRECT_CODEC_TEST
    bool waitingForFirst() const {return order.waitingForFirst();}
#endif
    // Drain outstanding callbacks before closing the encoder.
    void close(){order.close();}
};
}
