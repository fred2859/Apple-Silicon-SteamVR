#pragma once
#include "IndexPoseIngress.hpp"
#include <array>
#include <cmath>
#include <utility>

namespace index_pico_pose {
// Source-local libsurvive OutPose time in seconds, never a display timestamp.
// Missing, ambiguous and untracked reads are distinct. No clock conversion.
struct PoseTime {
  double seconds{};
  bool tracked{};
  bool ambiguous{};
};
using PoseTimes = std::array<PoseTime,3>;
class SourceWindow {
  inline static thread_local SourceWindow *current = nullptr;
  SourceWindow *previous;
  PoseTimes times{};
public:
  SourceWindow() noexcept : previous(current) { current=this; }
  SourceWindow(const SourceWindow&)=delete;
  SourceWindow& operator=(const SourceWindow&)=delete;
  ~SourceWindow() { current=previous; }
  static void observe(int device,double seconds,bool tracked) noexcept {
    if(!current || device<0 || device>=3) return;
    auto &slot=current->times[device];
    if(slot.ambiguous || slot.seconds>0 || !std::isfinite(seconds) || seconds<=0) {
      slot={0,false,true};
      return;
    }
    slot={seconds,tracked,false};
  }
  PoseTimes snapshot() const noexcept { return times; }
};
struct TimedInspection {
  Inspection reply;
  PoseTimes estimates;
  // A loss report remains deliverable without a timestamp. Never substitute
  // evaluation time or the other hand's clock reading for a valid pose.
  std::optional<PoseTimes> sourceTimesForValidPoses() const noexcept {
    if(!reply.sample) return std::nullopt;
    const auto &r=reply.sample->response;
    PoseTimes selected{};
    for(size_t i=0;i<selected.size();++i) {
      const bool valid=i==0 ? (r.flags & MVR_TRACKING_HEAD_VALID)!=0
                            : (r.controllers[i-1].flags & MVR_CONTROLLER_POSE_VALID)!=0;
      if(!valid) continue;
      const auto &t=estimates[i];
      if(t.ambiguous || !t.tracked || !std::isfinite(t.seconds) || t.seconds<=0)
        return std::nullopt;
      selected[i]=t;
    }
    return selected;
  }
};
// Bind the request and identity before the driver call, then read the current
// generation after it. The callback must populate this call's fresh reply.
template<class Evaluate,class Generation>
TimedInspection evaluate(uint64_t generation,mvr_system_info system,
                         mvr_tracking_request request,
                         Evaluate &&evaluateOnce,Generation &&active) {
  mvr_tracking_response response{};
  response.result=MVR_ERR_INTERNAL;
  PoseTimes times;
  {
    SourceWindow scope;
    evaluateOnce(request.time_ns,response);
    times=scope.snapshot();
  }
  auto result=inspect(active(),generation,system,request,response);
  if(!result.sample) times={};
  return {std::move(result),times};
}
}
