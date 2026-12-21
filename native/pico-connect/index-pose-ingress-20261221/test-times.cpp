#include "PoseTimes.hpp"
#include <thread>
#include <cassert>
using namespace index_pico_pose;
int main() {
  mvr_system_info sys{};
  sys.headset=MVR_HEADSET_VALVE_INDEX;
  sys.flags=MVR_SYSTEM_HMD_CONNECTED;
  mvr_tracking_request req{};
  req.time_ns=700;
  uint64_t active=4;
  int count=0;
  auto run=[&](int64_t time,auto &out){
    ++count;
    assert(time==700);
    out.flags=MVR_TRACKING_HMD_CONNECTED | MVR_TRACKING_HEAD_VALID;
    out.controllers[0].flags=MVR_CONTROLLER_CONNECTED;
    out.sample_id=count;
    out.time_ns=time;
    out.result=MVR_OK;
    SourceWindow::observe(0,0.05,true);
    SourceWindow::observe(1,0.07,false);
    std::thread other([]{ SourceWindow::observe(0,1,true); });
    other.join();
    SourceWindow nested;
    SourceWindow::observe(0,5,true);
    SourceWindow::observe(0,6,true);
    SourceWindow::observe(1,NAN,true);
    assert(nested.snapshot()[0].ambiguous && nested.snapshot()[1].ambiguous);
  };
  auto a=evaluate(4,sys,req,run,[&]{return active;});
  assert(count==1 && a.reply.sample && a.reply.sample->response.time_ns==700);
  assert(a.reply.sample->response.controllers[0].flags==MVR_CONTROLLER_CONNECTED);
  assert(a.estimates[0].seconds==0.05 && a.estimates[0].tracked);
  assert(a.estimates[1].seconds==0.07 && !a.estimates[1].tracked);
  assert(!a.estimates[2].seconds);
  auto selected=a.sourceTimesForValidPoses();
  assert(selected && (*selected)[0].seconds==0.05 && !(*selected)[1].seconds);
  for(int device=0;device<3;device++) {
    auto all=a;
    for(auto &hand:all.reply.sample->response.controllers)
      hand.flags=MVR_CONTROLLER_CONNECTED | MVR_CONTROLLER_POSE_VALID;
    all.estimates={PoseTime{1,true},PoseTime{2,true},PoseTime{3,true}};
    auto valid=all.sourceTimesForValidPoses();
    assert(valid && (*valid)[device].seconds==device+1);
    for(auto bad:{PoseTime{},PoseTime{1,false},PoseTime{1,true,true},
                  PoseTime{NAN,true},PoseTime{-1,true},PoseTime{INFINITY,true}}) {
      all.estimates[device]=bad;
      assert(!all.sourceTimesForValidPoses());
    }
  }
  for (const uint64_t next : {uint64_t{5}, uint64_t{0}}) {
    active=4;
    const auto changed=evaluate(4,sys,req,[&](auto time,auto &out){
      run(time,out);
      active=next;
    },[&]{return active;});
    assert(changed.reply.status==(next ? IngressStatus::StaleRouteGeneration
                                      : IngressStatus::RouteInactive));
    assert(!changed.reply.sample && !changed.sourceTimesForValidPoses());
    for (const auto &estimate : changed.estimates)
      assert(!estimate.seconds && !estimate.tracked && !estimate.ambiguous);
  }
  assert(count==3);

  const auto incomplete=evaluate(4,sys,req,[](auto time,auto &out){
    out.flags=MVR_TRACKING_HMD_CONNECTED;
    out.time_ns=time;
    out.sample_id=7;
    SourceWindow::observe(0,0.08,true);
  },[]{return 4;});
  assert(incomplete.reply.status==IngressStatus::NoTrackingReply);
  assert(!incomplete.reply.sample && !incomplete.estimates[0].seconds);

  const auto lost=evaluate(4,sys,req,[&](auto time,auto &out){
    assert(time==700);
    out.flags=MVR_TRACKING_HMD_CONNECTED;
    out.result=MVR_OK;
    out.sample_id=8;
    out.time_ns=time;
    SourceWindow::observe(0,0.09,false);
    req.time_ns=701;
    sys.headset=MVR_HEADSET_VIVE;
  },[]{return 4;});
  assert(lost.sourceTimesForValidPoses() && !(*lost.sourceTimesForValidPoses())[0].seconds);
  assert(lost.reply.sample && lost.reply.sample->request.time_ns==700);
  assert(lost.reply.sample->system.headset==MVR_HEADSET_VALVE_INDEX);
  assert(lost.reply.sample->response.flags==MVR_TRACKING_HMD_CONNECTED);
  assert(lost.estimates[0].seconds==0.09 && !lost.estimates[0].tracked);
  assert(!lost.estimates[1].seconds && !lost.estimates[2].seconds);
}
