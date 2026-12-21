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
}
