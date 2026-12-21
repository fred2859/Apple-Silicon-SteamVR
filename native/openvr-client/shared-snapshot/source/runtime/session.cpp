// Sessions: lifecycle, reference spaces, swapchains, the frame loop and view location.
#include "api.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstdio>
#ifdef __APPLE__
#include <pthread.h>
#include <pthread/qos.h>
#endif

namespace metalvr {

// ---- session state -------------------------------------------------------------------------------------------

void Session::submitFrame(PendingFrame frame) {
  {
    std::unique_lock<std::mutex> lock(submit_mutex);
    submit_cv.wait(lock, [&] { return !submit_has_frame; });
    submit_frame = std::move(frame);
    submit_has_frame = true;
  }
  submit_cv.notify_all();
  if (submitter.joinable())
    return;
  submitter = std::thread([this] {
    for (;;) {
      PendingFrame frame;
      {
        std::unique_lock<std::mutex> lock(submit_mutex);
        submit_cv.wait(lock, [&] { return submit_has_frame || submit_stop; });
        if (!submit_has_frame)
          return;
        frame = std::move(submit_frame);
      }
      // what was rendered into the released images must be on the GPU's side of the mark before the server reads it
      if (!gfx->waitMark(frame.mark, 500))
        logLine("the GPU did not finish the frame within 500 ms; it is submitted as it is");
      mvr_result_response response{};
      if (!submit_lost.load()) {
        const bool sent =
            instance->connection.call(MVR_MSG_FRAME_END, &frame.request, sizeof(frame.request), &response,
                                      sizeof(response), frame.layers.data(), frame.layers.size() * sizeof(mvr_layer));
        if (!sent)
          submit_lost = true;
        else if (response.result != MVR_OK)
          logLine("xrEndFrame: the server rejected the frame (%u)", response.result);
      }
      {
        std::lock_guard<std::mutex> lock(submit_mutex);
        submit_has_frame = false;
      }
      submit_cv.notify_all();
    }
  });
}

void Session::drainFrames() {
  std::unique_lock<std::mutex> lock(submit_mutex);
  submit_cv.wait(lock, [&] { return !submit_has_frame; });
}

void Session::stopSubmitter() {
  if (!submitter.joinable())
    return;
  {
    std::lock_guard<std::mutex> lock(submit_mutex);
    submit_stop = true;
  }
  submit_cv.notify_all();
  submitter.join();
}

void Session::applyAsyncReply(const mvr_frame_end_request& request,const std::vector<mvr_layer>& layers,
                              const mvr_async_frame_response& reply) {
  async_retired=std::max(async_retired,reply.retired_frame_id);
  if(reply.accepted){
    ++async_accepted;
    for(const auto& layer:layers){
      const unsigned count=layer.type==MVR_LAYER_PROJECTION?2:1;
      for(unsigned v=0;v<count;++v){
        const auto& view=layer.views[v];
        for(auto& sc:swapchains)if(sc->id==view.swapchain_id)
          sc->leased_until[view.image_index]=std::max(sc->leased_until[view.image_index],request.frame_id);
      }
    }
  }else ++async_dropped;
}

bool Session::enqueueProducer(mvr_frame_end_request request,std::vector<mvr_layer> layers) {
  auto job=std::make_unique<ProducerJob>();
  job->request=request;job->layers=std::move(layers);job->queued_ns=localNowNs();
  if(!job->layers.empty()){
    const auto value=producer_event?request.frame_id:0;
    if(value)job->request.reserved=MVR_FRAME_PRODUCER_EVENT;
    job->fence=gfx->markProducer(value);
    if(!job->fence)return false;
  }
  std::lock_guard<std::mutex> lock(producer_mutex);
  if(producer_job||producer_stop)return false;
  if(!producer_worker.joinable()){
    try {
      producer_worker=std::thread([this]{
        // This thread only owns the producer marker and sends a completed
        // frame. It never acquires instance->mutex, including on failure.
#ifdef __APPLE__
        if(const char* v=std::getenv("MVR_PRODUCER_WORKER_QOS");v&&v[0]=='1'){
          const int rc=pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE,0);
          qos_class_t qos=QOS_CLASS_UNSPECIFIED;pthread_get_qos_class_np(pthread_self(),&qos,nullptr);
          logLine("producer worker QoS result=%d effective=%u",rc,(unsigned)qos);
        }
#endif
        const auto trace=std::getenv("MVR_PRODUCER_MARKER_TRACE");
        const char* probe=std::getenv("MVR_PRODUCER_TERMINAL_PROBE_MS");
        const char* delay=std::getenv("MVR_TEST_PRODUCER_NOTIFY_STALL_MS");
        const char* watchdog=std::getenv("MVR_PRODUCER_WATCHDOG_MS");
        const bool measure=(trace&&trace[0]=='1')||(probe&&std::atoi(probe)>0)||(delay&&std::atoi(delay)>0)||(watchdog&&std::atoi(watchdog)>0);
        int stall=0,stallEvery=120,failAt=0;
        if(const char* v=std::getenv("MVR_PRODUCER_STALL_MS"))stall=std::clamp(std::atoi(v),0,150);
        if(const char* v=std::getenv("MVR_PRODUCER_STALL_EVERY"))stallEvery=std::clamp(std::atoi(v),1,100000);
        if(const char* v=std::getenv("MVR_PRODUCER_FAIL_AT"))failAt=std::clamp(std::atoi(v),0,100000);
        uint64_t ordinal=0;
        std::unique_lock<std::mutex> guard(producer_mutex);
        for(;;){
          producer_cv.wait(guard,[&]{return producer_stop||(producer_job&&!producer_done);});
          if(producer_stop)return;
          auto* work=producer_job.get(); // stable until producer_done is set
          guard.unlock();
          ProducerReply result{};
          result.timing.frame_id=work->request.frame_id;
          result.timing.queued_ns=work->queued_ns;
          result.timing.started_ns=localNowNs();
          result.timing.completed=!work->fence||work->fence->wait(500);
          result.timing.ready_ns=localNowNs();
          if(measure&&work->fence)result.timing.fence_timing=work->fence->timing();
          ++ordinal;
          if(stall&&ordinal%(uint64_t)stallEvery==0){
            logLine("producer injected stall: frame=%llu ms=%d",(unsigned long long)work->request.frame_id,stall);
            std::this_thread::sleep_for(std::chrono::milliseconds(stall));
          }
          if(failAt&&ordinal==(uint64_t)failAt){
            logLine("producer injected failure: frame=%llu",(unsigned long long)work->request.frame_id);
            result.timing.completed=false;
          }
          if(result.timing.completed){
            result.sent=instance->connection.call(MVR_MSG_ASYNC_FRAME_END,&work->request,sizeof(work->request),
              &result.response,sizeof(result.response),work->layers.data(),work->layers.size()*sizeof(mvr_layer));
          }
          result.timing.replied_ns=localNowNs();
          result.timing.accepted=result.sent&&result.response.result==MVR_OK&&result.response.accepted;
          guard.lock();
          producer_reply=result;producer_done=true;
          producer_cv.notify_all();
        }
      });
    } catch(...) {return false;}
  }
  producer_job=std::move(job);producer_done=false;++producer_queued;
  producer_cv.notify_all();return true;
}

XrResult Session::collectProducer(XrDuration timeout,const Swapchain* image_chain,uint32_t image_index) {
  if(!async_producer)return XR_SUCCESS;
  std::unique_lock<std::mutex> lock(producer_mutex);
  if(!producer_job)return instance->lost?XR_ERROR_INSTANCE_LOST:XR_SUCCESS;
  if(!producer_done){
    if(image_chain){
      bool referenced=false;
      for(const auto& layer:producer_job->layers){
        const unsigned count=layer.type==MVR_LAYER_PROJECTION?2:1;
        for(unsigned v=0;v<count;++v)
          referenced|=layer.views[v].swapchain_id==image_chain->id&&layer.views[v].image_index==image_index;
      }
      if(!referenced)return XR_SUCCESS; // unrelated images need not wait
      ++producer_image_waits;
    }
    if(timeout==0)return XR_TIMEOUT_EXPIRED;
    ++producer_waits;
    if(timeout==XR_INFINITE_DURATION)producer_cv.wait(lock,[&]{return producer_done;});
    else if(!producer_cv.wait_for(lock,std::chrono::nanoseconds(std::max<XrDuration>(0,timeout)),[&]{return producer_done;}))
      return XR_TIMEOUT_EXPIRED;
  }
  auto job=std::move(producer_job);
  auto result=producer_reply;producer_done=false;
  lock.unlock();
  result.timing.collected_ns=localNowNs();
  if(producer_timings.size()<100000)producer_timings.push_back(result.timing);
  ++producer_collected;
  if(!result.timing.completed||!result.sent||result.response.result!=MVR_OK){
    ++producer_failures;
    logLine("producer completion failed; frame was not published after a failed marker");
    // Force server cleanup of retained image leases. No subsequent wait
    // may grant write access to this lost instance's swapchains.
    instance->connection.close();instance->markLost();
    return XR_ERROR_INSTANCE_LOST;
  }
  applyAsyncReply(job->request,job->layers,result.response);
  return instance->lost?XR_ERROR_INSTANCE_LOST:XR_SUCCESS;
}

void Session::stopProducer(){
  if(!producer_worker.joinable())return;
  collectProducer();
  {
    std::lock_guard<std::mutex> lock(producer_mutex);
    producer_stop=true;
  }
  producer_cv.notify_all();producer_worker.join();
  logLine("producer completion: queued=%llu collected=%llu failed=%llu waits=%llu image_waits=%llu",
    (unsigned long long)producer_queued,(unsigned long long)producer_collected,(unsigned long long)producer_failures,
    (unsigned long long)producer_waits,(unsigned long long)producer_image_waits);
  if(const char* path=std::getenv("MVR_PRODUCER_TRACE");path&&*path){
    if(FILE* f=std::fopen(path,"w")){
      std::fprintf(f,"frame,queued_ns,started_ns,ready_ns,replied_ns,collected_ns,completed,accepted,marker_gpu_start_ns,marker_gpu_end_ns,marker_callback_ns,marker_notification_ns,marker_verified_ns,marker_probe_wait_ns,marker_terminal_path,marker_notify_stall_ms\n");
      for(const auto& t:producer_timings)std::fprintf(f,"%llu,%lld,%lld,%lld,%lld,%lld,%d,%d,%lld,%lld,%lld,%lld,%lld,%lld,%u,%u\n",
        (unsigned long long)t.frame_id,(long long)t.queued_ns,(long long)t.started_ns,(long long)t.ready_ns,
        (long long)t.replied_ns,(long long)t.collected_ns,t.completed,t.accepted,
        (long long)t.fence_timing.gpu_start_ns,(long long)t.fence_timing.gpu_end_ns,(long long)t.fence_timing.callback_ns,
        (long long)t.fence_timing.notification_ns,(long long)t.fence_timing.verified_ns,(long long)t.fence_timing.probe_wait_ns,
        t.fence_timing.terminal_path,t.fence_timing.notify_stall_ms);
      std::fclose(f);
    }
  }
}

Session::~Session() {
  stopProducer();
  stopSubmitter();
  if(app_wait_qos_started||app_wait_qos_start_errors||app_wait_qos_end_errors)
    logLine("app wait QoS overrides: started=%llu ended=%llu start_errors=%llu end_errors=%llu",
      (unsigned long long)app_wait_qos_started,(unsigned long long)app_wait_qos_ended,
      (unsigned long long)app_wait_qos_start_errors,(unsigned long long)app_wait_qos_end_errors);
  if(timed_wait||!wait_timings.empty())logLine("frame reservations: calls=%llu abandoned=%llu",
    (unsigned long long)wait_calls,(unsigned long long)abandoned_waits);
  if(const char* path=std::getenv("MVR_WAIT_TRACE");path&&*path){
    if(FILE* f=std::fopen(path,"w")){
      std::fprintf(f,"frame,call_ns,rpc_start_ns,rpc_done_ns,wake_ns,cutoff_ns,predicted_ns,timer_return_ns,lock_ns,presence_ns,return_ns,rejected,render,admission_state,admission_ns,admission_error,admission_submitted,admission_terminal\n");
      for(const auto& v:wait_timings)std::fprintf(f,"%llu,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%d,%d,%u,%lld,%d,%llu,%llu\n",
        (unsigned long long)v.frame,(long long)v.call_ns,(long long)v.rpc_start_ns,(long long)v.rpc_done_ns,(long long)v.wake_ns,
        (long long)v.cutoff_ns,(long long)v.predicted_ns,(long long)v.timer_return_ns,(long long)v.lock_ns,(long long)v.presence_ns,(long long)v.return_ns,v.rejected,v.render,
        v.admission_state,(long long)v.admission_ns,v.admission_error,
        (unsigned long long)v.admission_submitted,(unsigned long long)v.admission_terminal);
      std::fclose(f);
    }
  }
  if(async_layer)
    logLine("async leases: accepted=%llu dropped=%llu polls=%llu timeouts=%llu",
      (unsigned long long)async_accepted,(unsigned long long)async_dropped,
      (unsigned long long)async_lease_polls,(unsigned long long)async_lease_timeouts);
  if (!instance->lost) {
    for (auto &swapchain : swapchains) {
      if (!swapchain->composited)
        continue;
      mvr_swapchain_destroy_request request{swapchain->id};
      mvr_result_response response{};
      instance->connection.call(MVR_MSG_SWAPCHAIN_DESTROY, request, response);
    }
    if (running) {
      mvr_result_response response{};
      instance->connection.call(MVR_MSG_SESSION_END, response);
    }
  }
  swapchains.clear();
  spaces.clear();
  gfx.reset();
}

void Session::setState(XrSessionState next) {
  if (state == next)
    return;
  state = next;
  XrEventDataSessionStateChanged event{XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED};
  event.session = reinterpret_cast<XrSession>(this);
  event.state = next;
  event.time = instance->now();
  instance->pushEvent(event);
  logLine("session state -> %d", static_cast<int>(next));
}

void Session::updatePresence(uint32_t flags) {
  last_presence_check_ns = localNowNs();
  if (state == XR_SESSION_STATE_LOSS_PENDING || state == XR_SESSION_STATE_EXITING)
    return;
  const bool connected = (flags & MVR_TRACKING_HMD_CONNECTED) != 0;
  const bool presenting = connected && (flags & MVR_TRACKING_PRESENTING) != 0;
  if (!running) {
    if (state == XR_SESSION_STATE_IDLE && connected && !exit_requested)
      setState(XR_SESSION_STATE_READY);
    return;
  }
  if (state == XR_SESSION_STATE_STOPPING)
    return;
  if (!connected || exit_requested) {
    // the headset went, or the application asked to leave: walk down to STOPPING, which asks for xrEndSession
    if (state == XR_SESSION_STATE_FOCUSED)
      setState(XR_SESSION_STATE_VISIBLE);
    if (state == XR_SESSION_STATE_VISIBLE || state == XR_SESSION_STATE_READY)
      setState(XR_SESSION_STATE_SYNCHRONIZED);
    setState(XR_SESSION_STATE_STOPPING);
    return;
  }
  if (!synchronized)
    return;
  if (state == XR_SESSION_STATE_READY)
    setState(XR_SESSION_STATE_SYNCHRONIZED);
  if (presenting) {
    if (state == XR_SESSION_STATE_SYNCHRONIZED)
      setState(XR_SESSION_STATE_VISIBLE);
    if (state == XR_SESSION_STATE_VISIBLE)
      setState(XR_SESSION_STATE_FOCUSED);
  } else {
    if (state == XR_SESSION_STATE_FOCUSED)
      setState(XR_SESSION_STATE_VISIBLE);
    if (state == XR_SESSION_STATE_VISIBLE)
      setState(XR_SESSION_STATE_SYNCHRONIZED);
  }
}

bool Session::tracking(int64_t time, mvr_tracking_response &out) {
  if (instance->lost)
    return false;
  if (time != 0) {
    // one answer per time: every space located for a frame comes from the same sample
    for (size_t i = 0; i < tracking_cache_times.size(); ++i)
      if (tracking_cache_times[i] == time) {
        out = tracking_cache[i];
        return true;
      }
  }
  mvr_tracking_request request{time};
  if (!instance->connection.call(MVR_MSG_TRACKING, request, out) || out.result != MVR_OK) {
    instance->markLost();
    return false;
  }
  if (time != 0) {
    tracking_cache.push_back(out);
    tracking_cache_times.push_back(time);
    if (tracking_cache.size() > 8) {
      tracking_cache.pop_front();
      tracking_cache_times.pop_front();
    }
  }
  if (!local_origin_set && (out.flags & MVR_TRACKING_HEAD_VALID) && quatIsValid(out.head.orientation)) {
    local_origin = {quatYawOnly(out.head.orientation), out.head.position};
    local_origin_set = true;
  }
  return true;
}

Located Session::locate(const Space &space, const mvr_tracking_response &sample) {
  Located result;
  if (space.is_action) {
    result = locateActionSpace(*this, space, sample);
  } else {
    switch (space.reference) {
    case XR_REFERENCE_SPACE_TYPE_VIEW:
      result.pose = sample.head;
      result.orientation_valid = result.position_valid = result.tracked =
          (sample.flags & MVR_TRACKING_HEAD_VALID) != 0;
      result.has_velocity = result.tracked;
      result.linear_velocity = sample.head_linear_velocity;
      result.angular_velocity = sample.head_angular_velocity;
      break;
    case XR_REFERENCE_SPACE_TYPE_LOCAL:
    case XR_REFERENCE_SPACE_TYPE_LOCAL_FLOOR:
      // before the head has been seen there is no origin to give; a seated eye height stands in and is not kept
      result.pose = local_origin_set ? local_origin : mvr_pose{quatIdentity(), {0, 1.6f, 0}};
      if (space.reference == XR_REFERENCE_SPACE_TYPE_LOCAL_FLOOR)
        result.pose.position.y = 0;
      result.orientation_valid = result.position_valid = result.tracked = true;
      result.is_static = true;
      break;
    default: // STAGE is the tracking space itself
      result.orientation_valid = result.position_valid = result.tracked = true;
      result.is_static = true;
      break;
    }
  }
  result.pose = poseMul(result.pose, space.offset);
  return result;
}

namespace {

bool poseValid(const XrPosef &pose) {
  return quatIsValid({pose.orientation.x, pose.orientation.y, pose.orientation.z, pose.orientation.w}) &&
         std::isfinite(pose.position.x) && std::isfinite(pose.position.y) && std::isfinite(pose.position.z);
}

bool referenceSpaceSupported(const Instance &instance, XrReferenceSpaceType type) {
  switch (type) {
  case XR_REFERENCE_SPACE_TYPE_VIEW:
  case XR_REFERENCE_SPACE_TYPE_LOCAL:
  case XR_REFERENCE_SPACE_TYPE_STAGE:
    return true;
  case XR_REFERENCE_SPACE_TYPE_LOCAL_FLOOR:
    return XR_VERSION_MINOR(instance.api_version) >= 1 || instance.hasExtension(XR_EXT_LOCAL_FLOOR_EXTENSION_NAME);
  default:
    return false;
  }
}

struct Relation {
  XrSpaceLocationFlags flags = 0;
  XrPosef pose{{0, 0, 0, 1}, {0, 0, 0}};
  XrSpaceVelocityFlags velocity_flags = 0;
  XrVector3f linear{0, 0, 0};
  XrVector3f angular{0, 0, 0};
};

// `space` as seen from `base`
Relation relate(Session &session, const Space &space, const Space &base, const mvr_tracking_response &sample) {
  const Located a = session.locate(space, sample);
  const Located b = session.locate(base, sample);
  Relation r;
  if (a.orientation_valid && b.orientation_valid)
    r.flags |= XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
  if (a.position_valid && b.position_valid && a.orientation_valid && b.orientation_valid)
    r.flags |= XR_SPACE_LOCATION_POSITION_VALID_BIT;
  if (a.tracked && b.tracked) {
    if (r.flags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT)
      r.flags |= XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT;
    if (r.flags & XR_SPACE_LOCATION_POSITION_VALID_BIT)
      r.flags |= XR_SPACE_LOCATION_POSITION_TRACKED_BIT;
  }
  if (r.flags)
    r.pose = toXr(poseMul(poseInverse(b.pose), a.pose));
  // a velocity is only reported against a base that does not move
  if (b.is_static && r.flags) {
    const mvr_quat to_base = quatConj(b.pose.orientation);
    if (a.has_velocity) {
      r.linear = toXr(quatRotate(to_base, a.linear_velocity));
      r.angular = toXr(quatRotate(to_base, a.angular_velocity));
      r.velocity_flags = XR_SPACE_VELOCITY_LINEAR_VALID_BIT | XR_SPACE_VELOCITY_ANGULAR_VALID_BIT;
    } else if (a.is_static) {
      r.velocity_flags = XR_SPACE_VELOCITY_LINEAR_VALID_BIT | XR_SPACE_VELOCITY_ANGULAR_VALID_BIT;
    }
  }
  return r;
}

template <typename T> T *findInChain(void *next, XrStructureType type) {
  for (auto *base = static_cast<XrBaseOutStructure *>(next); base; base = base->next)
    if (base->type == type)
      return reinterpret_cast<T *>(base);
  return nullptr;
}

template <typename T> const T *findInChain(const void *next, XrStructureType type) {
  for (auto *base = static_cast<const XrBaseInStructure *>(next); base; base = base->next)
    if (base->type == type)
      return reinterpret_cast<const T *>(base);
  return nullptr;
}

Swapchain *findSwapchain(Session &session, XrSwapchain handle) {
  Swapchain *swapchain = lookup<Swapchain>(handle);
  return swapchain && swapchain->session == &session ? swapchain : nullptr;
}

} // namespace

namespace api {

// ---- lifecycle -----------------------------------------------------------------------------------------------

MVR_API xrCreateSession(XrInstance handle, const XrSessionCreateInfo *info, XrSession *out) {
  MVR_INSTANCE(handle);
  if (!info || !out || info->type != XR_TYPE_SESSION_CREATE_INFO)
    return XR_ERROR_VALIDATION_FAILURE;
  if (info->systemId != kSystemId)
    return XR_ERROR_SYSTEM_INVALID;
  MVR_ALIVE();
  if (instance->session)
    return XR_ERROR_LIMIT_REACHED;
  if (!instance->graphics_requirements_queried)
    return XR_ERROR_GRAPHICS_REQUIREMENTS_CALL_MISSING;

  auto session = std::make_unique<Session>();
  session->instance = instance;
  const XrResult result = createGraphicsBackend(info, session->gfx);
  if (XR_FAILED(result))
    return result;

  instance->session = std::move(session);
  Session *created = instance->session.get();
  created->setState(XR_SESSION_STATE_IDLE);
  mvr_tracking_response sample{};
  if (created->tracking(0, sample))
    created->updatePresence(sample.flags);
  *out = reinterpret_cast<XrSession>(created);
  return XR_SUCCESS;
}

MVR_API xrDestroySession(XrSession handle) {
  MVR_SESSION(handle);
  session->stopSubmitter();
  {
    // a frame wait in another thread ends with the session
    std::lock_guard<std::mutex> lock(session->frame_mutex);
    session->running = false;
    session->wait_pending = false;
  }
  session->frame_cv.notify_all();
  // an event about this session means nothing once it is gone, and names a handle that may be reused
  auto &events = instance->events;
  events.erase(std::remove_if(events.begin(), events.end(),
                              [&](const XrEventDataBuffer &event) {
                                switch (event.type) {
                                case XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED:
                                  return reinterpret_cast<const XrEventDataSessionStateChanged *>(&event)->session ==
                                         handle;
                                case XR_TYPE_EVENT_DATA_INTERACTION_PROFILE_CHANGED:
                                  return reinterpret_cast<const XrEventDataInteractionProfileChanged *>(&event)
                                             ->session == handle;
                                default:
                                  return false;
                                }
                              }),
               events.end());
  // actions bound to this session are free to be attached to the next one
  for (ActionSet *set : session->attached_sets) {
    set->attached = false;
    for (auto &action : set->actions)
      action->bindings.clear();
  }
  instance->session.reset();
  return XR_SUCCESS;
}

MVR_API xrBeginSession(XrSession handle, const XrSessionBeginInfo *info) {
  MVR_SESSION(handle);
  if (!info || info->type != XR_TYPE_SESSION_BEGIN_INFO)
    return XR_ERROR_VALIDATION_FAILURE;
  if (info->primaryViewConfigurationType != XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO)
    return XR_ERROR_VIEW_CONFIGURATION_TYPE_UNSUPPORTED;
  if (session->running)
    return XR_ERROR_SESSION_RUNNING;
  if (session->state != XR_SESSION_STATE_READY)
    return XR_ERROR_SESSION_NOT_READY;
  MVR_ALIVE();
  mvr_result_response response{};
  if (!instance->connection.call(MVR_MSG_SESSION_BEGIN, response)) {
    instance->markLost();
    return XR_ERROR_INSTANCE_LOST;
  }
  if (response.result != MVR_OK) {
    // another application holds the headset
    logLine("xrBeginSession: the server refused the session (%u)", response.result);
    return XR_ERROR_RUNTIME_FAILURE;
  }
  const char* async=std::getenv("MVR_SIM_ASYNC_LAYER");
  session->async_layer=async&&std::strcmp(async,"1")==0&&session->gfx->api()==MVR_GFX_METAL&&
    (instance->system.flags&MVR_SYSTEM_ASYNC_LAYER);
  if(session->async_layer)logLine("async layer submission negotiated");
  session->async_detach=session->async_layer&&(instance->system.flags&MVR_SYSTEM_ASYNC_DETACH);
  if(session->async_detach)logLine("on-demand projection retirement negotiated");
  const char* producer=std::getenv("MVR_ASYNC_PRODUCER");
  session->async_producer=session->async_layer&&producer&&std::strcmp(producer,"1")==0;
  if(session->async_producer)logLine("Metal producer completion worker negotiated");
  session->producer_event=false;session->gfx->disableProducerEvent();
  if(const char* event=std::getenv("MVR_SIM_PRODUCER_EVENT");event&&event[0]=='1'){
    mvr_producer_event_bind_response binding{};
    if(!session->async_producer||!(instance->system.flags&MVR_SYSTEM_PRODUCER_EVENT)||
       !instance->connection.call(MVR_MSG_PRODUCER_EVENT_BIND,binding)||binding.result!=MVR_OK||
       !session->gfx->enableProducerEvent(binding)){
      mvr_result_response cleanup{};
      instance->connection.call(MVR_MSG_SESSION_END,cleanup);
      logLine("checked producer event binding failed");return XR_ERROR_RUNTIME_FAILURE;
    }
    session->producer_event=true;logLine("checked cross-process producer event negotiated");
  }
  const char* timed=std::getenv("MVR_SIM_TIMED_WAIT");
  session->timed_wait=timed&&std::strcmp(timed,"1")==0&&session->gfx->api()==MVR_GFX_METAL&&
    (instance->system.flags&MVR_SYSTEM_TIMED_FRAME_WAIT);
  if(session->timed_wait)logLine("deadline-aware frame reservations negotiated");
#ifdef MVR_HAS_ADMISSION_HINT
  session->admission_hint.reset();session->admission_wait_ns=0;
  if(const char* path=std::getenv("MVR_SIM_ADMISSION_HINT");path&&*path&&session->timed_wait&&session->async_producer&&
     (instance->system.flags&MVR_SYSTEM_SIMULATED)){
    session->admission_hint=AdmissionHint::openLocal(path,false);
    if(const char* v=std::getenv("MVR_APP_ADMISSION_WAIT_US"))
      session->admission_wait_ns=std::clamp(std::atoi(v),0,1500)*1000LL;
    logLine("app admission hint: mapped=%d budget_us=%lld",bool(session->admission_hint),(long long)session->admission_wait_ns/1000);
  }
#endif
  const char* requested=std::getenv("MVR_LIVE_FRAMES");
  const size_t traceCapacity=requested?size_t(std::clamp(std::atoi(requested)+4096,8192,100000)):8192;
  if(const char* trace=std::getenv("MVR_WAIT_TRACE");trace&&*trace)session->wait_timings.reserve(traceCapacity);
  if(const char* trace=std::getenv("MVR_PRODUCER_TRACE");trace&&*trace)session->producer_timings.reserve(traceCapacity);
  session->running = true;
  session->synchronized = false;
  session->wait_pending = false;
  session->frame_begun = false;
  return XR_SUCCESS;
}

MVR_API xrEndSession(XrSession handle) {
  MVR_SESSION(handle);
  if (!session->running)
    return XR_ERROR_SESSION_NOT_RUNNING;
  if (session->state != XR_SESSION_STATE_STOPPING)
    return XR_ERROR_SESSION_NOT_STOPPING;
  session->drainFrames();
  session->collectProducer();
  session->producer_event=false;session->gfx->disableProducerEvent();
  if (!instance->lost) {
    mvr_result_response response{};
    if (!instance->connection.call(MVR_MSG_SESSION_END, response))
      instance->markLost();
  }
  {
    std::lock_guard<std::mutex> lock(session->frame_mutex);
    session->running = false;
    session->wait_pending = false;
    session->frame_begun = false;
  }
  session->frame_cv.notify_all();
  if (session->state != XR_SESSION_STATE_LOSS_PENDING) {
    session->setState(XR_SESSION_STATE_IDLE);
    if (session->exit_requested)
      session->setState(XR_SESSION_STATE_EXITING);
  }
  return XR_SUCCESS;
}

MVR_API xrRequestExitSession(XrSession handle) {
  MVR_SESSION(handle);
  if (!session->running)
    return XR_ERROR_SESSION_NOT_RUNNING;
  session->exit_requested = true;
  session->updatePresence(MVR_TRACKING_HMD_CONNECTED);
  return XR_SUCCESS;
}

// ---- spaces --------------------------------------------------------------------------------------------------

MVR_API xrEnumerateReferenceSpaces(XrSession handle, uint32_t capacity, uint32_t *count,
                                   XrReferenceSpaceType *spaces) {
  MVR_SESSION(handle);
  std::vector<XrReferenceSpaceType> types{XR_REFERENCE_SPACE_TYPE_VIEW, XR_REFERENCE_SPACE_TYPE_LOCAL,
                                          XR_REFERENCE_SPACE_TYPE_STAGE};
  if (referenceSpaceSupported(*instance, XR_REFERENCE_SPACE_TYPE_LOCAL_FLOOR))
    types.push_back(XR_REFERENCE_SPACE_TYPE_LOCAL_FLOOR);
  return fillArray(capacity, count, spaces, types);
}

MVR_API xrCreateReferenceSpace(XrSession handle, const XrReferenceSpaceCreateInfo *info, XrSpace *out) {
  MVR_SESSION(handle);
  if (!info || !out || info->type != XR_TYPE_REFERENCE_SPACE_CREATE_INFO)
    return XR_ERROR_VALIDATION_FAILURE;
  if (!referenceSpaceSupported(*instance, info->referenceSpaceType))
    return XR_ERROR_REFERENCE_SPACE_UNSUPPORTED;
  if (!poseValid(info->poseInReferenceSpace))
    return XR_ERROR_POSE_INVALID;
  auto space = std::make_unique<Space>();
  space->session = session;
  space->reference = info->referenceSpaceType;
  space->offset = fromXr(info->poseInReferenceSpace);
  *out = reinterpret_cast<XrSpace>(space.get());
  session->spaces.push_back(std::move(space));
  return XR_SUCCESS;
}

MVR_API xrGetReferenceSpaceBoundsRect(XrSession handle, XrReferenceSpaceType type, XrExtent2Df *bounds) {
  MVR_SESSION(handle);
  if (!bounds)
    return XR_ERROR_VALIDATION_FAILURE;
  if (!referenceSpaceSupported(*instance, type))
    return XR_ERROR_REFERENCE_SPACE_UNSUPPORTED;
  // the play area the headset's own boundary encloses, when it has one and has said; it is centered on the
  // tracking space's origin, which is where STAGE is
  if (type == XR_REFERENCE_SPACE_TYPE_STAGE && instance->system.play_area_width > 0 &&
      instance->system.play_area_depth > 0) {
    bounds->width = instance->system.play_area_width;
    bounds->height = instance->system.play_area_depth;
    return XR_SUCCESS;
  }
  bounds->width = 0;
  bounds->height = 0;
  return XR_SPACE_BOUNDS_UNAVAILABLE;
}

MVR_API xrCreateActionSpace(XrSession handle, const XrActionSpaceCreateInfo *info, XrSpace *out) {
  MVR_SESSION(handle);
  if (!info || !out || info->type != XR_TYPE_ACTION_SPACE_CREATE_INFO)
    return XR_ERROR_VALIDATION_FAILURE;
  Action *action = lookup<Action>(info->action);
  if (!action)
    return XR_ERROR_HANDLE_INVALID;
  if (action->action_type != XR_ACTION_TYPE_POSE_INPUT)
    return XR_ERROR_ACTION_TYPE_MISMATCH;
  if (info->subactionPath != XR_NULL_PATH &&
      std::find(action->subaction_paths.begin(), action->subaction_paths.end(), info->subactionPath) ==
          action->subaction_paths.end())
    return XR_ERROR_PATH_UNSUPPORTED;
  if (!poseValid(info->poseInActionSpace))
    return XR_ERROR_POSE_INVALID;
  auto space = std::make_unique<Space>();
  space->session = session;
  space->is_action = true;
  space->action = action;
  space->subaction = info->subactionPath;
  space->offset = fromXr(info->poseInActionSpace);
  *out = reinterpret_cast<XrSpace>(space.get());
  session->spaces.push_back(std::move(space));
  return XR_SUCCESS;
}

MVR_API xrLocateSpace(XrSpace space_handle, XrSpace base_handle, XrTime time, XrSpaceLocation *location) {
  Space *space = lookup<Space>(space_handle);
  Space *base = lookup<Space>(base_handle);
  if (!space || !base)
    return XR_ERROR_HANDLE_INVALID;
  Session *session = space->session;
  Instance *instance = session->instance;
  std::lock_guard<std::recursive_mutex> instance_lock(instance->mutex);
  if (!location || location->type != XR_TYPE_SPACE_LOCATION)
    return XR_ERROR_VALIDATION_FAILURE;
  if (time <= 0)
    return XR_ERROR_TIME_INVALID;
  mvr_tracking_response sample{};
  if (!session->tracking(time, sample))
    return XR_ERROR_INSTANCE_LOST;
  const Relation relation = relate(*session, *space, *base, sample);
  location->locationFlags = relation.flags;
  location->pose = relation.pose;
  if (auto *velocity = findInChain<XrSpaceVelocity>(location->next, XR_TYPE_SPACE_VELOCITY)) {
    velocity->velocityFlags = relation.velocity_flags;
    velocity->linearVelocity = relation.linear;
    velocity->angularVelocity = relation.angular;
  }
  return XR_SUCCESS;
}

MVR_API xrLocateSpaces(XrSession handle, const XrSpacesLocateInfo *info, XrSpaceLocations *locations) {
  MVR_SESSION(handle);
  if (!info || !locations || info->type != XR_TYPE_SPACES_LOCATE_INFO || locations->type != XR_TYPE_SPACE_LOCATIONS ||
      !info->spaces || !locations->locations || locations->locationCount != info->spaceCount)
    return XR_ERROR_VALIDATION_FAILURE;
  if (info->time <= 0)
    return XR_ERROR_TIME_INVALID;
  Space *base = lookup<Space>(info->baseSpace);
  if (!base)
    return XR_ERROR_HANDLE_INVALID;
  mvr_tracking_response sample{};
  if (!session->tracking(info->time, sample))
    return XR_ERROR_INSTANCE_LOST;
  auto *velocities = findInChain<XrSpaceVelocities>(locations->next, XR_TYPE_SPACE_VELOCITIES);
  if (velocities && (velocities->velocityCount != info->spaceCount || !velocities->velocities))
    return XR_ERROR_VALIDATION_FAILURE;
  for (uint32_t i = 0; i < info->spaceCount; ++i) {
    Space *space = lookup<Space>(info->spaces[i]);
    if (!space)
      return XR_ERROR_HANDLE_INVALID;
    const Relation relation = relate(*session, *space, *base, sample);
    locations->locations[i].locationFlags = relation.flags;
    locations->locations[i].pose = relation.pose;
    if (velocities) {
      velocities->velocities[i].velocityFlags = relation.velocity_flags;
      velocities->velocities[i].linearVelocity = relation.linear;
      velocities->velocities[i].angularVelocity = relation.angular;
    }
  }
  return XR_SUCCESS;
}

MVR_API xrDestroySpace(XrSpace handle) {
  Space *space = lookup<Space>(handle);
  if (!space)
    return XR_ERROR_HANDLE_INVALID;
  Session *session = space->session;
  std::lock_guard<std::recursive_mutex> instance_lock(session->instance->mutex);
  auto &spaces = session->spaces;
  spaces.erase(std::remove_if(spaces.begin(), spaces.end(), [&](const auto &owned) { return owned.get() == space; }),
               spaces.end());
  return XR_SUCCESS;
}

// ---- swapchains ----------------------------------------------------------------------------------------------

MVR_API xrEnumerateSwapchainFormats(XrSession handle, uint32_t capacity, uint32_t *count, int64_t *formats) {
  MVR_SESSION(handle);
  return fillArray(capacity, count, formats, session->gfx->formats());
}

MVR_API xrCreateSwapchain(XrSession handle, const XrSwapchainCreateInfo *info, XrSwapchain *out) {
  MVR_SESSION(handle);
  if (!info || !out || info->type != XR_TYPE_SWAPCHAIN_CREATE_INFO)
    return XR_ERROR_VALIDATION_FAILURE;
  if (!info->width || !info->height || !info->arraySize || !info->mipCount || !info->sampleCount ||
      info->width > kMaxSwapchainSize || info->height > kMaxSwapchainSize)
    return XR_ERROR_VALIDATION_FAILURE;
  if (info->faceCount != 1) // cube swapchains belong to cube layers, which are not offered
    return XR_ERROR_FEATURE_UNSUPPORTED;
  if (info->sampleCount > session->gfx->maxSampleCount())
    return XR_ERROR_FEATURE_UNSUPPORTED;
  const auto &formats = session->gfx->formats();
  if (std::find(formats.begin(), formats.end(), info->format) == formats.end())
    return XR_ERROR_SWAPCHAIN_FORMAT_UNSUPPORTED;
  if (info->createFlags & XR_SWAPCHAIN_CREATE_PROTECTED_CONTENT_BIT)
    return XR_ERROR_FEATURE_UNSUPPORTED;
  MVR_ALIVE();
  if(session->collectProducer()!=XR_SUCCESS)return XR_ERROR_INSTANCE_LOST;

  auto swapchain = std::make_unique<Swapchain>();
  swapchain->session = session;
  swapchain->info = *info;
  swapchain->info.next = nullptr;
  swapchain->is_static = (info->createFlags & XR_SWAPCHAIN_CREATE_STATIC_IMAGE_BIT) != 0;
  swapchain->id = session->next_swapchain_id++;

  mvr_swapchain_create_request share{};
  XrResult result = session->gfx->createSwapchain(*info, swapchain->images, share, swapchain->composited);
  if (XR_FAILED(result))
    return result;
  swapchain->leased_until.resize(swapchain->images->count,0);
  if (swapchain->composited) {
    swapchain->opaque = share.format == MVR_FORMAT_BGRX8_UNORM || share.format == MVR_FORMAT_BGRX8_SRGB;
    share.swapchain_id = swapchain->id;
    mvr_result_response response{};
    if (!instance->connection.call(MVR_MSG_SWAPCHAIN_CREATE, share, response)) {
      instance->markLost();
      return XR_ERROR_INSTANCE_LOST;
    }
    if (response.result != MVR_OK) {
      logLine("xrCreateSwapchain: the server could not open the images (%u)", response.result);
      return XR_ERROR_RUNTIME_FAILURE;
    }
  }
  *out = reinterpret_cast<XrSwapchain>(swapchain.get());
  session->swapchains.push_back(std::move(swapchain));
  return XR_SUCCESS;
}

MVR_API xrDestroySwapchain(XrSwapchain handle) {
  Swapchain *swapchain = lookup<Swapchain>(handle);
  if (!swapchain)
    return XR_ERROR_HANDLE_INVALID;
  Session *session = swapchain->session;
  Instance *instance = session->instance;
  std::lock_guard<std::recursive_mutex> instance_lock(instance->mutex);
  // a frame still on its way to the server may show this swapchain's images
  session->drainFrames();
  session->collectProducer();
  if (swapchain->composited && !instance->lost) {
    mvr_swapchain_destroy_request request{swapchain->id};
    mvr_result_response response{};
    if (!instance->connection.call(MVR_MSG_SWAPCHAIN_DESTROY, request, response))
      instance->markLost();
  }
  auto &list = session->swapchains;
  list.erase(std::remove_if(list.begin(), list.end(), [&](const auto &owned) { return owned.get() == swapchain; }),
             list.end());
  return XR_SUCCESS;
}

MVR_API xrEnumerateSwapchainImages(XrSwapchain handle, uint32_t capacity, uint32_t *count,
                                   XrSwapchainImageBaseHeader *images) {
  Swapchain *swapchain = lookup<Swapchain>(handle);
  if (!swapchain)
    return XR_ERROR_HANDLE_INVALID;
  std::lock_guard<std::recursive_mutex> instance_lock(swapchain->session->instance->mutex);
  return swapchain->images->enumerate(capacity, count, images);
}

MVR_API xrAcquireSwapchainImage(XrSwapchain handle, const XrSwapchainImageAcquireInfo *, uint32_t *index) {
  Swapchain *swapchain = lookup<Swapchain>(handle);
  if (!swapchain)
    return XR_ERROR_HANDLE_INVALID;
  std::lock_guard<std::recursive_mutex> instance_lock(swapchain->session->instance->mutex);
  if (!index)
    return XR_ERROR_VALIDATION_FAILURE;
  if (swapchain->acquired.size() >= swapchain->images->count)
    return XR_ERROR_CALL_ORDER_INVALID;
  if (swapchain->is_static && swapchain->static_acquired)
    return XR_ERROR_CALL_ORDER_INVALID;
  swapchain->static_acquired = true;
  *index = swapchain->next;
  swapchain->acquired.push_back(swapchain->next);
  swapchain->next = (swapchain->next + 1) % swapchain->images->count;
  return XR_SUCCESS;
}

MVR_API xrWaitSwapchainImage(XrSwapchain handle, const XrSwapchainImageWaitInfo *info) {
  Swapchain *swapchain = lookup<Swapchain>(handle);
  if (!swapchain)
    return XR_ERROR_HANDLE_INVALID;
  std::lock_guard<std::recursive_mutex> instance_lock(swapchain->session->instance->mutex);
  if (!info || info->type != XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO)
    return XR_ERROR_VALIDATION_FAILURE;
  if (swapchain->acquired.empty() || swapchain->waited)
    return XR_ERROR_CALL_ORDER_INVALID;
  // The asynchronous compositor retains a read lease through retirement.
  // Acquire still returns the next index; wait must not expose it to writes
  // until ALL accepted submissions referencing that index have retired.
  Session* session=swapchain->session;
  if(session->instance->lost)return XR_ERROR_INSTANCE_LOST;
  const int64_t start=localNowNs();
  const auto pending=session->collectProducer(info->timeout,swapchain,swapchain->acquired.front());
  if(pending!=XR_SUCCESS){
    if(pending==XR_TIMEOUT_EXPIRED)++session->async_lease_timeouts;
    return pending;
  }
  const uint64_t lease=swapchain->leased_until[swapchain->acquired.front()];
  if(session->async_layer&&lease>session->async_retired){
    bool requested=false;
    for(;;){
      mvr_async_frame_response reply{};
      ++session->async_lease_polls;
      bool sent=false;
      if(session->async_detach&&!requested){
        mvr_async_release_request release{lease};
        sent=session->instance->connection.call(MVR_MSG_ASYNC_FRAME_RELEASE,release,reply);
        requested=true;
      }else sent=session->instance->connection.call(MVR_MSG_ASYNC_FRAME_STATUS,reply);
      if(!sent||reply.result!=MVR_OK){
        session->instance->connection.close();
        session->instance->markLost();return XR_ERROR_INSTANCE_LOST;
      }
      session->async_retired=std::max(session->async_retired,reply.retired_frame_id);
      if(lease<=session->async_retired)break;
      const int64_t elapsed=localNowNs()-start;
      if(info->timeout!=XR_INFINITE_DURATION&&elapsed>=info->timeout){
        ++session->async_lease_timeouts;return XR_TIMEOUT_EXPIRED;
      }
      const int64_t nap=info->timeout==XR_INFINITE_DURATION?200'000:
        std::min<int64_t>(200'000,std::max<int64_t>(0,info->timeout-elapsed));
      sleepUntilLocalNs(localNowNs()+nap);
    }
  }
  swapchain->waited = true;
  return XR_SUCCESS;
}

MVR_API xrReleaseSwapchainImage(XrSwapchain handle, const XrSwapchainImageReleaseInfo *) {
  Swapchain *swapchain = lookup<Swapchain>(handle);
  if (!swapchain)
    return XR_ERROR_HANDLE_INVALID;
  std::lock_guard<std::recursive_mutex> instance_lock(swapchain->session->instance->mutex);
  if (swapchain->acquired.empty() || !swapchain->waited)
    return XR_ERROR_CALL_ORDER_INVALID;
  const uint32_t index = swapchain->acquired.front();
  swapchain->acquired.pop_front();
  swapchain->waited = false;
  swapchain->images->released(index);
  swapchain->last_released = static_cast<int32_t>(index);
  return XR_SUCCESS;
}

// ---- frame loop ----------------------------------------------------------------------------------------------

MVR_API xrWaitFrame(XrSession handle, const XrFrameWaitInfo *, XrFrameState *state) {
  Session *session = lookup<Session>(handle);
  if (!session)
    return XR_ERROR_HANDLE_INVALID;
  Instance *instance = session->instance;
  if (!state || state->type != XR_TYPE_FRAME_STATE)
    return XR_ERROR_VALIDATION_FAILURE;
  const auto callNs=localNowNs();
  {
    // Never overwrite an outstanding wait reservation on timeout.
    std::unique_lock<std::mutex> lock(session->frame_mutex);
    if (!session->running)return XR_ERROR_SESSION_NOT_RUNNING;
    if(!session->frame_cv.wait_for(lock,std::chrono::seconds(1),
         [&]{return !session->wait_pending||!session->running;}))
      return XR_ERROR_CALL_ORDER_INVALID;
    if (!session->running)return XR_ERROR_SESSION_NOT_RUNNING;
  }
  if(instance->lost)return XR_ERROR_INSTANCE_LOST;
  const bool timed=session->timed_wait;
  const bool trace=std::getenv("MVR_WAIT_TRACE")!=nullptr;
  const uint64_t ordinal=++session->wait_calls;
  // Test-only stall after the actual timer return, once per wait call.
  int stallMs=0;
  if(const char* v=std::getenv("MVR_TEST_WAKE_STALL_MS"))stallMs=std::clamp(std::atoi(v),0,50);
  const bool inject=stallMs&&ordinal%120==0;
  for(unsigned attempt=0;;++attempt){
    Session::WaitTiming timing{};timing.call_ns=callNs;timing.rpc_start_ns=localNowNs();
    mvr_timed_frame_wait_response extended{};
    auto& response=extended.frame;
    const bool sent=timed?instance->connection.call(MVR_MSG_TIMED_FRAME_WAIT,extended):
                           instance->connection.call(MVR_MSG_FRAME_WAIT,response);
    timing.rpc_done_ns=localNowNs();
    if(!sent||response.result!=MVR_OK){
      std::lock_guard<std::recursive_mutex> lock(instance->mutex);
      instance->markLost();return XR_ERROR_INSTANCE_LOST;
    }
    const auto offset=instance->connection.clockOffsetNs();
    timing.frame=response.frame_id;timing.wake_ns=response.wake_time_ns-offset;
    timing.predicted_ns=response.predicted_display_time_ns-offset;
    timing.cutoff_ns=extended.latest_start_ns?extended.latest_start_ns-offset:0;
#ifdef __APPLE__
    // Test an urgency override ONLY for the deadline wait itself.
    // Do not change the caller's base QoS or carry the override into
    // application rendering, GPU submission, or reservation retries.
    const auto qosFlag=std::getenv("MVR_APP_WAIT_QOS");
    if(timed&&qosFlag&&qosFlag[0]=='1'&&timing.wake_ns>localNowNs()){
      auto overrideHandle=pthread_override_qos_class_start_np(pthread_self(),QOS_CLASS_USER_INTERACTIVE,0);
      if(overrideHandle)++session->app_wait_qos_started;
      else ++session->app_wait_qos_start_errors;
      sleepUntilFrameLocalNs(timing.wake_ns);
      if(overrideHandle){
        if(pthread_override_qos_class_end_np(overrideHandle)!=0){
          ++session->app_wait_qos_end_errors;
          logLine("app wait QoS override end failed");return XR_ERROR_RUNTIME_FAILURE;
        }
        ++session->app_wait_qos_ended;
      }
    }else
#endif
    sleepUntilFrameLocalNs(timing.wake_ns);
    if(inject&&attempt==0)std::this_thread::sleep_for(std::chrono::milliseconds(stallMs));
    timing.timer_return_ns=localNowNs();
#ifdef MVR_HAS_ADMISSION_HINT
    // Outside the instance lock and producer IPC connection. Preserve the
    // existing cutoff and the prediction lattice; this may only postpone
    // the caller within its original budget, never advance a reservation.
    if(timed&&response.should_render&&session->admission_hint){
      auto hint=session->admission_hint->observe(response.predicted_display_time_ns,response.period_ns,
        timing.wake_ns,timing.cutoff_ns,session->admission_wait_ns,localNowNs);
      timing.admission_state=hint.state;timing.admission_ns=hint.waited;timing.admission_error=hint.error;
      timing.admission_submitted=hint.submitted;timing.admission_terminal=hint.terminal;
    }
#endif
    std::unique_lock<std::recursive_mutex> instance_lock(instance->mutex);
    timing.lock_ns=localNowNs();
    if (lookup<Session>(handle) != session || !session->running)
      return XR_ERROR_SESSION_NOT_RUNNING;
    if(instance->lost)return XR_ERROR_INSTANCE_LOST;
    if(session->collectProducer(0)==XR_ERROR_INSTANCE_LOST)return XR_ERROR_INSTANCE_LOST;
    session->synchronized = true;
    if(timed){
      // Only the fixed virtual driver advertises this capability.
      // Snapshot presence in the reservation RPC, avoiding a second
      // blocking TCP round trip at the render deadline.
      session->updatePresence(extended.presence_flags);
    }else{
      mvr_tracking_response sample{};
      if(session->tracking(0,sample))session->updatePresence(sample.flags);
    }
    timing.presence_ns=localNowNs();
    if(instance->lost)return XR_ERROR_INSTANCE_LOST;
    // The server reserved a slot before we slept. If that slot can no
    // longer accommodate the budget, abandon this reservation, not the
    // next viable slot. No application image was acquired or rendered.
    // Retries are bounded and the original refresh lattice is preserved.
    const auto cutoff=timing.cutoff_ns?timing.cutoff_ns:timing.predicted_ns;
    if(timed&&response.should_render&&localNowNs()>cutoff){
      timing.rejected=true;timing.return_ns=localNowNs();
      ++session->abandoned_waits;
      if(trace&&session->wait_timings.size()<100000)session->wait_timings.push_back(timing);
      if(attempt>=2){
        logLine("frame reservation retry limit reached; no stale prediction returned");
        return XR_ERROR_RUNTIME_FAILURE;
      }
      instance_lock.unlock();
      continue;
    }
    {
      std::lock_guard<std::mutex> lock(session->frame_mutex);
      session->wait_pending = true;
      session->waited_frame_id = response.frame_id;
    }
    state->predictedDisplayTime = response.predicted_display_time_ns;
    state->predictedDisplayPeriod = response.period_ns;
    state->shouldRender = response.should_render && (session->state == XR_SESSION_STATE_VISIBLE ||
                                                     session->state == XR_SESSION_STATE_FOCUSED)
                              ? XR_TRUE : XR_FALSE;
    timing.render=state->shouldRender;timing.return_ns=localNowNs();
    if(trace&&session->wait_timings.size()<100000)session->wait_timings.push_back(timing);
    return XR_SUCCESS;
  }
}

MVR_API xrBeginFrame(XrSession handle, const XrFrameBeginInfo *) {
  MVR_SESSION(handle);
  if (!session->running)
    return XR_ERROR_SESSION_NOT_RUNNING;
  XrResult result;
  {
    std::lock_guard<std::mutex> lock(session->frame_mutex);
    if (!session->wait_pending)
      return XR_ERROR_CALL_ORDER_INVALID;
    session->wait_pending = false;
    // a frame begun and never ended is dropped in favor of this one
    result = session->frame_begun ? XR_FRAME_DISCARDED : XR_SUCCESS;
    session->frame_begun = true;
    session->begun_frame_id = session->waited_frame_id;
  }
  session->frame_cv.notify_all();
  return result;
}

MVR_API xrEndFrame(XrSession handle, const XrFrameEndInfo *info) {
  MVR_SESSION(handle);
  if (!info || info->type != XR_TYPE_FRAME_END_INFO)
    return XR_ERROR_VALIDATION_FAILURE;
  if (!session->running)
    return XR_ERROR_SESSION_NOT_RUNNING;
  if (!session->frame_begun)
    return XR_ERROR_CALL_ORDER_INVALID;
  if (info->displayTime <= 0)
    return XR_ERROR_TIME_INVALID;
  if (info->environmentBlendMode != XR_ENVIRONMENT_BLEND_MODE_OPAQUE)
    return XR_ERROR_ENVIRONMENT_BLEND_MODE_UNSUPPORTED;
  if (info->layerCount > MVR_MAX_LAYERS)
    return XR_ERROR_LAYER_LIMIT_EXCEEDED;
  if (info->layerCount && !info->layers)
    return XR_ERROR_VALIDATION_FAILURE;
  MVR_ALIVE();

  mvr_tracking_response sample{};
  if (info->layerCount && !session->tracking(info->displayTime, sample))
    return XR_ERROR_INSTANCE_LOST;

  std::vector<mvr_layer> layers;
  bool opaque_source = false; // set by subImage when a layer reads a swapchain with no alpha channel
  const auto subImage = [&](const XrSwapchainSubImage &sub, mvr_layer_view &out) -> XrResult {
    Swapchain *swapchain = findSwapchain(*session, sub.swapchain);
    if (!swapchain)
      return XR_ERROR_HANDLE_INVALID;
    if (!swapchain->composited || swapchain->last_released < 0)
      return XR_ERROR_LAYER_INVALID;
    if(session->async_layer&&swapchain->waited&&!swapchain->acquired.empty()&&
       swapchain->acquired.front()==static_cast<uint32_t>(swapchain->last_released))
      return XR_ERROR_LAYER_INVALID; // image already returned for writing
    if (sub.imageArrayIndex >= swapchain->info.arraySize)
      return XR_ERROR_VALIDATION_FAILURE;
    // A negative extent mirrors the image along that axis. OpenXR leaves it undefined; the PC runtimes take it,
    // and OpenVR games reach this runtime through OpenComposite, which submits a bottom-up texture that way.
    const XrRect2Di &rect = sub.imageRect;
    const int64_t x0 = std::min<int64_t>(rect.offset.x, static_cast<int64_t>(rect.offset.x) + rect.extent.width);
    const int64_t x1 = std::max<int64_t>(rect.offset.x, static_cast<int64_t>(rect.offset.x) + rect.extent.width);
    const int64_t y0 = std::min<int64_t>(rect.offset.y, static_cast<int64_t>(rect.offset.y) + rect.extent.height);
    const int64_t y1 = std::max<int64_t>(rect.offset.y, static_cast<int64_t>(rect.offset.y) + rect.extent.height);
    if (!rect.extent.width || !rect.extent.height || x0 < 0 || y0 < 0 || x1 > swapchain->info.width ||
        y1 > swapchain->info.height)
      return XR_ERROR_SWAPCHAIN_RECT_INVALID;
    if (swapchain->opaque)
      opaque_source = true;
    out.swapchain_id = swapchain->id;
    out.image_index = static_cast<uint32_t>(swapchain->last_released);
    out.array_index = sub.imageArrayIndex;
    out.rect = {rect.offset.x, rect.offset.y, rect.extent.width, rect.extent.height};
    return XR_SUCCESS;
  };
  const auto layerFlags = [](XrCompositionLayerFlags flags) {
    uint32_t out = 0;
    if (flags & XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT)
      out |= MVR_LAYER_BLEND_ALPHA;
    if (flags & XR_COMPOSITION_LAYER_UNPREMULTIPLIED_ALPHA_BIT)
      out |= MVR_LAYER_UNPREMULTIPLIED_ALPHA;
    return out;
  };

  for (uint32_t i = 0; i < info->layerCount; ++i) {
    const XrCompositionLayerBaseHeader *header = info->layers[i];
    if (!header)
      return XR_ERROR_LAYER_INVALID;
    Space *space = lookup<Space>(header->space);
    if (!space || space->session != session)
      return XR_ERROR_HANDLE_INVALID;
    const Located space_located = session->locate(*space, sample);
    mvr_layer layer{};
    layer.flags = layerFlags(header->layerFlags);
    layer.eye_mask = 3;
    opaque_source = false;

    if (header->type == XR_TYPE_COMPOSITION_LAYER_PROJECTION) {
      const auto *projection = reinterpret_cast<const XrCompositionLayerProjection *>(header);
      if (projection->viewCount != 2 || !projection->views)
        return XR_ERROR_VALIDATION_FAILURE;
      layer.type = MVR_LAYER_PROJECTION;
      for (uint32_t eye = 0; eye < 2; ++eye) {
        const XrCompositionLayerProjectionView &view = projection->views[eye];
        if (view.type != XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW)
          return XR_ERROR_VALIDATION_FAILURE;
        if (!poseValid(view.pose))
          return XR_ERROR_POSE_INVALID;
        const XrResult result = subImage(view.subImage, layer.views[eye]);
        if (XR_FAILED(result))
          return result;
        layer.views[eye].pose = poseMul(space_located.pose, fromXr(view.pose));
        layer.views[eye].fov = fromXr(view.fov);
      }
    } else if (header->type == XR_TYPE_COMPOSITION_LAYER_QUAD) {
      const auto *quad = reinterpret_cast<const XrCompositionLayerQuad *>(header);
      if (!poseValid(quad->pose))
        return XR_ERROR_POSE_INVALID;
      layer.type = MVR_LAYER_QUAD;
      const XrResult result = subImage(quad->subImage, layer.views[0]);
      if (XR_FAILED(result))
        return result;
      layer.eye_mask = quad->eyeVisibility == XR_EYE_VISIBILITY_LEFT    ? 1u
                       : quad->eyeVisibility == XR_EYE_VISIBILITY_RIGHT ? 2u
                                                                        : 3u;
      layer.quad_width = quad->size.width;
      layer.quad_height = quad->size.height;
      if (!space->is_action && space->reference == XR_REFERENCE_SPACE_TYPE_VIEW) {
        // a quad in view space rides the head: the server places it against the pose the frame was rendered with
        layer.flags |= MVR_LAYER_HEAD_LOCKED;
        layer.quad_pose = poseMul(space->offset, fromXr(quad->pose));
      } else {
        layer.quad_pose = poseMul(space_located.pose, fromXr(quad->pose));
      }
    } else {
      // cylinder, equirect and cube layers are not offered, so no enabled extension makes them valid here
      return XR_ERROR_LAYER_INVALID;
    }
    if (opaque_source)
      layer.flags &= ~static_cast<uint32_t>(MVR_LAYER_BLEND_ALPHA | MVR_LAYER_UNPREMULTIPLIED_ALPHA);
    layers.push_back(layer);
  }

  mvr_frame_end_request request{};
  request.frame_id = session->begun_frame_id;
  request.sample_id = session->view_sample_id;
  request.display_time_ns = info->displayTime;
  request.layer_count = static_cast<uint32_t>(layers.size());

  if (session->submit_lost.load()) {
    instance->markLost();
    return XR_ERROR_INSTANCE_LOST;
  }
  if(session->async_layer){
    session->drainFrames();
    if(session->async_producer){
      const auto prior=session->collectProducer();
      const bool queued=prior==XR_SUCCESS&&session->enqueueProducer(request,std::move(layers));
      {std::lock_guard<std::mutex> lock(session->frame_mutex);session->frame_begun=false;}
      if(!queued){instance->connection.close();instance->markLost();return XR_ERROR_INSTANCE_LOST;}
      return XR_SUCCESS;
    }
    // Original checked synchronous producer fence remains the fallback.
    if(!layers.empty()&&!session->gfx->finishFrameChecked()){
      {std::lock_guard<std::mutex> lock(session->frame_mutex);session->frame_begun=false;}
      instance->markLost();return XR_ERROR_INSTANCE_LOST;
    }
    mvr_async_frame_response reply{};
    const bool sent=instance->connection.call(MVR_MSG_ASYNC_FRAME_END,&request,sizeof(request),&reply,
      sizeof(reply),layers.data(),layers.size()*sizeof(mvr_layer));
    {std::lock_guard<std::mutex> lock(session->frame_mutex);session->frame_begun=false;}
    if(!sent||reply.result!=MVR_OK){instance->markLost();return XR_ERROR_INSTANCE_LOST;}
    session->applyAsyncReply(request,layers,reply);
    return XR_SUCCESS;
  }
  // a backend that can mark the frame's GPU work hands the frame to the submitter and returns; the GPU finishes it
  // while the application records the next one
  if (const uint64_t mark = layers.empty() ? 0 : session->gfx->markFrame()) {
    Session::PendingFrame frame;
    frame.request = request;
    frame.layers = std::move(layers);
    frame.mark = mark;
    session->submitFrame(std::move(frame));
    std::lock_guard<std::mutex> lock(session->frame_mutex);
    session->frame_begun = false;
    return XR_SUCCESS;
  }
  // otherwise this thread waits: what was rendered into the released images must be on the GPU's side of the fence
  // before the server reads it, and a frame of the submitter's goes first
  session->drainFrames();
  if (!layers.empty())
    session->gfx->finishFrame();
  mvr_result_response response{};
  const bool sent = instance->connection.call(MVR_MSG_FRAME_END, &request, sizeof(request), &response,
                                              sizeof(response), layers.data(), layers.size() * sizeof(mvr_layer));
  {
    std::lock_guard<std::mutex> lock(session->frame_mutex);
    session->frame_begun = false;
  }
  if (!sent) {
    instance->markLost();
    return XR_ERROR_INSTANCE_LOST;
  }
  if (response.result != MVR_OK) {
    logLine("xrEndFrame: the server rejected the frame (%u)", response.result);
    return XR_ERROR_RUNTIME_FAILURE;
  }
  return XR_SUCCESS;
}

MVR_API xrLocateViews(XrSession handle, const XrViewLocateInfo *info, XrViewState *state, uint32_t capacity,
                      uint32_t *count, XrView *views) {
  MVR_SESSION(handle);
  if (!info || !state || !count || info->type != XR_TYPE_VIEW_LOCATE_INFO || state->type != XR_TYPE_VIEW_STATE)
    return XR_ERROR_VALIDATION_FAILURE;
  if (info->viewConfigurationType != XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO)
    return XR_ERROR_VIEW_CONFIGURATION_TYPE_UNSUPPORTED;
  Space *base = lookup<Space>(info->space);
  if (!base || base->session != session)
    return XR_ERROR_HANDLE_INVALID;
  if (info->displayTime <= 0)
    return XR_ERROR_TIME_INVALID;
  *count = 2;
  if (capacity == 0)
    return XR_SUCCESS;
  if (capacity < 2)
    return XR_ERROR_SIZE_INSUFFICIENT;
  if (!views)
    return XR_ERROR_VALIDATION_FAILURE;
  mvr_tracking_response sample{};
  if (!session->tracking(info->displayTime, sample))
    return XR_ERROR_INSTANCE_LOST;
  session->view_sample_id = sample.sample_id;

  const bool head_valid = (sample.flags & MVR_TRACKING_HEAD_VALID) != 0;
  const bool view_relative = !base->is_action && base->reference == XR_REFERENCE_SPACE_TYPE_VIEW;
  mvr_pose to_base;
  if (view_relative) {
    // where the eyes are in the head does not depend on where the head is: it is valid before the head is tracked,
    // which is when an application reads its eye offsets and interpupillary distance
    to_base = poseInverse(poseMul(sample.head, base->offset));
    state->viewStateFlags = XR_VIEW_STATE_ORIENTATION_VALID_BIT | XR_VIEW_STATE_POSITION_VALID_BIT;
    if (head_valid)
      state->viewStateFlags |= XR_VIEW_STATE_ORIENTATION_TRACKED_BIT | XR_VIEW_STATE_POSITION_TRACKED_BIT;
  } else {
    const Located located = session->locate(*base, sample);
    const bool valid = head_valid && located.orientation_valid && located.position_valid;
    state->viewStateFlags = valid ? (XR_VIEW_STATE_ORIENTATION_VALID_BIT | XR_VIEW_STATE_POSITION_VALID_BIT |
                                     XR_VIEW_STATE_ORIENTATION_TRACKED_BIT | XR_VIEW_STATE_POSITION_TRACKED_BIT)
                                  : 0;
    to_base = poseInverse(located.pose);
  }
  for (uint32_t eye = 0; eye < 2; ++eye) {
    if (views[eye].type != XR_TYPE_VIEW)
      return XR_ERROR_VALIDATION_FAILURE;
    views[eye].pose = toXr(poseMul(to_base, sample.views[eye].pose));
    views[eye].fov = toXr(sample.views[eye].fov);
  }
  return XR_SUCCESS;
}

// ---- XR_KHR_visibility_mask ----------------------------------------------------------------------------------

MVR_API xrGetVisibilityMaskKHR(XrSession handle, XrViewConfigurationType type, uint32_t view_index,
                               XrVisibilityMaskTypeKHR, XrVisibilityMaskKHR *mask) {
  MVR_SESSION(handle);
  if (!mask || mask->type != XR_TYPE_VISIBILITY_MASK_KHR)
    return XR_ERROR_VALIDATION_FAILURE;
  if (type != XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO)
    return XR_ERROR_VIEW_CONFIGURATION_TYPE_UNSUPPORTED;
  if (view_index > 1)
    return XR_ERROR_VALIDATION_FAILURE;
  // no mask: the whole image reaches the headset
  mask->vertexCountOutput = 0;
  mask->indexCountOutput = 0;
  return XR_SUCCESS;
}

// ---- XR_FB_display_refresh_rate ------------------------------------------------------------------------------
// The rates the headset can run at are reported. It runs at the one it was started at (for a streamed headset,
// the one the stream was negotiated at): a request for another rate it has is accepted and not acted on, which the
// extension allows, and one for a rate it does not have is refused.

namespace {
std::vector<float> refreshRates(const mvr_system_info &system) {
  std::vector<float> rates;
  for (uint32_t i = 0; i < system.refresh_rate_count && i < MVR_MAX_REFRESH_RATES; ++i)
    if (system.refresh_rates[i] > 0)
      rates.push_back(system.refresh_rates[i]);
  if (rates.empty())
    rates.push_back(system.refresh_hz);
  return rates;
}
} // namespace

MVR_API xrEnumerateDisplayRefreshRatesFB(XrSession handle, uint32_t capacity, uint32_t *count, float *rates) {
  MVR_SESSION(handle);
  return fillArray<float>(capacity, count, rates, refreshRates(instance->system));
}

MVR_API xrGetDisplayRefreshRateFB(XrSession handle, float *rate) {
  MVR_SESSION(handle);
  if (!rate)
    return XR_ERROR_VALIDATION_FAILURE;
  *rate = instance->system.refresh_hz;
  return XR_SUCCESS;
}

MVR_API xrRequestDisplayRefreshRateFB(XrSession handle, float rate) {
  MVR_SESSION(handle);
  if (rate == 0.0f)
    return XR_SUCCESS;
  for (float have : refreshRates(instance->system))
    if (std::fabs(rate - have) <= 0.5f) {
      if (std::fabs(rate - instance->system.refresh_hz) > 0.5f)
        logLine("xrRequestDisplayRefreshRateFB: %.0f Hz asked for; the headset stays at %.0f Hz", rate,
                instance->system.refresh_hz);
      return XR_SUCCESS;
    }
  return XR_ERROR_DISPLAY_REFRESH_RATE_UNSUPPORTED_FB;
}

} // namespace api
} // namespace metalvr

// Private diagnostic entry point: invoked only by the graphics-session owner
// immediately after successful xrSyncActions on that same live session.
#ifdef __APPLE__
#include "shared_snapshot_diagnostic.h"
#include <time.h>
extern "C" __attribute__((visibility("default"))) XrResult
mvr_copy_shared_snapshot_v1(XrSession handle, XrTime display_time, mvr_shared_snapshot_v1* out, uint32_t bytes) {
 using namespace metalvr;
 if(!out || bytes != sizeof(*out)) return XR_ERROR_VALIDATION_FAILURE;
 *out={};
 const char* opt=std::getenv("MVR_OPENVR_SHARED_SNAPSHOT");
 if(!opt||strcmp(opt,"1"))return XR_ERROR_FEATURE_UNSUPPORTED;
 MVR_SESSION(handle);
 MVR_ALIVE();
 if(!(instance->system.flags&MVR_SYSTEM_SIMULATED)||!session->running||
    !session->frame_begun||session->state!=XR_SESSION_STATE_FOCUSED||
    !session->input_valid||!session->view_sample_id||
    session->shared_input_frame!=session->begun_frame_id||!session->shared_input_capture_ns)return XR_ERROR_SESSION_NOT_READY;
 if(display_time<=0)return XR_ERROR_TIME_INVALID;
 // NO tracking() call or RPC: use the exact already-located views' sample.
 for(size_t i=0;i<session->tracking_cache_times.size();++i){
  const auto& predicted=session->tracking_cache[i];
  if(session->tracking_cache_times[i]!=display_time||predicted.sample_id!=session->view_sample_id)continue;
  if(predicted.result!=MVR_OK||session->input.result!=MVR_OK||!session->input.sample_id)return XR_ERROR_RUNTIME_FAILURE;
  out->version=1;out->size=sizeof(*out);out->captured_ns=session->shared_input_capture_ns;
  out->frame_id=session->begun_frame_id;out->display_time=display_time;
  out->input=session->input;out->predicted=predicted;return XR_SUCCESS;
 }
 return XR_ERROR_TIME_INVALID;
}
#endif
