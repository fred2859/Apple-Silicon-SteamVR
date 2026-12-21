#import "server.h"

#import <Metal/Metal.h>
#include "producer_event_xpc.h"
#include "PrivateWire.hpp"
#include "TraceProfile.hpp"
#import <IOSurface/IOSurface.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <pthread.h>
#include <pthread/qos.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cmath>
#include <condition_variable>
#include <optional>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <set>
#include <thread>
#include <vector>

#include "common.h"
#include "frame_pacer.h"
#include "compositor.h"
#include "encoder.h"
#include "metalvr_math.h"
#include "shared_texture.h"
#include "Dashboard.hpp"
#include "IdleArbiter.hpp"
#include "IdleRenderer.hpp"

namespace metalvr {

namespace {

bool readFull(int fd, void *data, size_t size) {
  auto *p = static_cast<uint8_t *>(data);
  while (size) {
    ssize_t n = ::recv(fd, p, size, 0);
    if (n == 0)
      return false;
    if (n < 0) {
      if (errno == EINTR)
        continue;
      return false;
    }
    p += n;
    size -= static_cast<size_t>(n);
  }
  return true;
}

bool writeFull(int fd, const void *data, size_t size) {
  auto *p = static_cast<const uint8_t *>(data);
  while (size) {
    ssize_t n = ::send(fd, p, size, 0);
    if (n < 0) {
      if (errno == EINTR)
        continue;
      return false;
    }
    p += n;
    size -= static_cast<size_t>(n);
  }
  return true;
}

MTLPixelFormat metalFormat(uint32_t format) {
  switch (format) {
  case MVR_FORMAT_RGBA8_UNORM:
    return MTLPixelFormatRGBA8Unorm;
  case MVR_FORMAT_RGBA8_SRGB:
    return MTLPixelFormatRGBA8Unorm_sRGB;
  case MVR_FORMAT_BGRA8_UNORM:
    return MTLPixelFormatBGRA8Unorm;
  case MVR_FORMAT_BGRA8_SRGB:
    return MTLPixelFormatBGRA8Unorm_sRGB;
  case MVR_FORMAT_RGBA16_FLOAT:
    return MTLPixelFormatRGBA16Float;
  case MVR_FORMAT_RGB10A2_UNORM:
    return MTLPixelFormatRGB10A2Unorm;
  case MVR_FORMAT_RGBA16_UNORM:
    return MTLPixelFormatRGBA16Unorm;
  case MVR_FORMAT_BGRX8_UNORM:
    return MTLPixelFormatBGRA8Unorm;
  case MVR_FORMAT_BGRX8_SRGB:
    return MTLPixelFormatBGRA8Unorm_sRGB;
  default:
    return MTLPixelFormatInvalid;
  }
}

struct Swapchain {
  uint32_t width = 0, height = 0, array_size = 1, image_count = 0;
  std::vector<id<MTLTexture>> textures; // image * array_size + slice
};

struct Client {
  int fd = -1;
  uint64_t id = 0;
  bool greeted = false;
  bool ran_session = false; // it began a session at some point, whether or not it still holds one
  std::string name;
  uint32_t graphics_api = 0; // MVR_GFX_*, from HELLO
  uint32_t peer_pid=0;
  uint32_t lastPrivateSwapchain=0;
  bool privateCompanion=false;
  std::string eventNonce;
  std::shared_ptr<void> producerEvent;
  uint64_t lastEventFrame=0,eventChecks=0;
  std::map<uint32_t, Swapchain> swapchains;
  struct AsyncTiming {
    uint64_t frame=0,sample=0,retired_before=0,retired_after=0;
    int64_t target=0,arrival=0,admitted=0,started=0,finished=0,retired_ns=0;
    uint32_t left_chain=0,right_chain=0,left_index=0,right_index=0,outstanding=0,result=MVR_OK;
    bool accepted=false;
  };
  struct AsyncJob { mvr_frame_end_request request; std::vector<mvr_layer> layers; size_t timing=SIZE_MAX; };
  std::vector<AsyncTiming> async_timings;
  const char* async_trace=nullptr;
  bool waitFirstRetirement=false,firstRetirementFault=false;

  std::mutex async_mutex;
  std::condition_variable async_cv;
  std::optional<AsyncJob> pending;
  bool active=false, async_stop=false;
  uint64_t retired=0,last_accepted=0,accepted_count=0,dropped_count=0,retired_count=0,held_projection=0;
  uint64_t detach_through=0,detach_requests=0,detached_count=0;
  uint32_t async_error=MVR_OK,peak_outstanding=0;
  std::thread async_worker;
};

} // namespace

struct Server::Impl {
  std::unique_ptr<Driver> driver;
  ServerOptions options;
  mvrdb::Dashboard dashboard;
  id<MTLDevice> device = nil;
  std::unique_ptr<Compositor> compositor;
  std::unique_ptr<Encoder> encoder;

  int listen_fd = -1;
  mach_port_t privateMailbox=MACH_PORT_NULL;
  pid_t privateApp=0;
  bool privateOpenVR=false;
  unsigned privateConnections=0; // finite roles assigned at accept; never recycled
  std::string privatePath;
  std::atomic<bool> stopping{false};
  std::atomic<uint64_t> next_client{1};

  std::mutex mutex; // session ownership, pacing, open connections
  uint64_t session_owner = 0;
  bool session_seen = false;
  int64_t last_wake_ns = 0,last_predicted_ns=0;
  AdaptivePhase adaptivePhase;
  struct PhaseReservation {uint64_t frame=0;int64_t wake=0,target=0,period=0,lead=0;};
  std::array<PhaseReservation,8> phaseReservations{};
  bool adaptiveActive=false;
  uint64_t next_frame = 1;
  bool keyframe_wanted = true;
  uint64_t late_frames = 0; // frame waits that arrived after their slot on the refresh grid
  int64_t max_late_ns = 0;  // the worst such overrun in the current report window, for --verbose
  const char* pacer_trace=std::getenv("MVR_PACER_TRACE");
  struct PaceRow {uint64_t frame;int64_t arrival,original,wake,predicted,grace;uint64_t skipped;bool recovered;int64_t phase,estimate;uint64_t updates,samples;};
  std::vector<PaceRow> pace_rows;
  uint64_t pace_skipped=0,pace_recovered=0;
  void savePacerTrace(){
    std::lock_guard<std::mutex> lock(mutex);
    logInfo("application pacer: skipped=%llu recovered=%llu",(unsigned long long)pace_skipped,(unsigned long long)pace_recovered);
    logInfo("adaptive phase: active=%d samples=%llu updates=%llu final_ms=%.6f estimate_ms=%.6f",adaptiveActive,(unsigned long long)adaptivePhase.samples,(unsigned long long)adaptivePhase.updates,adaptivePhase.phase/1e6,adaptivePhase.lastEstimate/1e6);
    if(!pacer_trace||!*pacer_trace)return;
    FILE* f=std::fopen(pacer_trace,"w");if(!f){logInfo("pacer trace open failed");return;}
    std::fprintf(f,"frame,arrival_ns,original_wake_ns,wake_ns,predicted_ns,grace_ns,skipped,recovered,phase_ns,estimate_ns,phase_updates,phase_samples\n");
    for(auto& r:pace_rows)std::fprintf(f,"%llu,%lld,%lld,%lld,%lld,%lld,%llu,%d,%lld,%lld,%llu,%llu\n",(unsigned long long)r.frame,(long long)r.arrival,(long long)r.original,(long long)r.wake,(long long)r.predicted,(long long)r.grace,(unsigned long long)r.skipped,r.recovered,(long long)r.phase,(long long)r.estimate,(unsigned long long)r.updates,(unsigned long long)r.samples);
    std::fclose(f);
  }
  std::set<int> open_fds;
  std::condition_variable clients_cv;

  std::mutex frame_mutex; // one frame is composed at a time
  uint64_t composed = 0;
  int64_t compose_ns_total = 0;
  int64_t encode_ns_total = 0; // time spent handing frames to the encoder, which blocks when it is behind
  int64_t last_report_ns = 0;
  uint64_t last_report_frames = 0;
  struct ComposeTiming { uint64_t frame; double wall,gpu,wait; int64_t target,done; GPUPhase phase{}; };
  const char* compose_trace=std::getenv("MVR_COMPOSE_TRACE");
  std::vector<ComposeTiming> compose_timings;
  void saveComposeTrace(){
    if(!compose_trace||!*compose_trace)return;
    std::lock_guard<std::mutex> lock(frame_mutex);
    FILE* f=std::fopen(compose_trace,"w");
    if(!f){logInfo("compose trace open failed");return;}
    std::fprintf(f,"frame,compose_wall_ms,gpu_ms,commit_wait_ms,target_ns,done_ns%s\n",GPUPhase::columns());
    for(const auto& r:compose_timings){
      std::fprintf(f,"%llu,%.6f,%.6f,%.6f,%lld,%lld",(unsigned long long)r.frame,r.wall,r.gpu,r.wait,(long long)r.target,(long long)r.done);
      r.phase.write(f);std::fputc('\n',f);
    }
    std::fclose(f);
  }

  
  // All ownership changes, composition, and encoder submissions in this
  // scoped proof share frame_mutex. When both locks are needed, take
  // frame_mutex before mutex, as in endFrame. Encoder callbacks never
  // take either lock and carry the original sample/target identity.
  struct IdleRow {
    uint64_t serial=0,epoch=0,app_frame=0,sample=0;
    uint32_t mode=0,source=0,valid=0,overlay=0;
    int64_t target=0,pose_time=0,submitted=0,entry=0,composed_at=0,accepted=0;
    float gain=0;
  };
  bool idleEnabled=false,catalogEnabled=false,catalogSelected=false;std::atomic<bool> idleFatal{false};
  mvridle::Arbiter arbiter;
  mvridle::Renderer idleRenderer;
  std::vector<IdleRow> idleRows;
  uint64_t idleSkipped=0;
  bool idleReady=false,idleKey=true;
  std::set<std::string> idleCaptures;
  bool saveIdleCapture(CVPixelBufferRef b,const std::string& suffix){
    if(idleCaptures.count(suffix))return true;
    if(!writePixelBufferPNG(b,(options.snapshot_path+"."+suffix+".png").c_str()))return false;
    idleCaptures.insert(suffix);return true;
  }
  void idleRecord(IdleRow r){
    if(idleRows.size()>=idleRows.capacity()){idleFatal=true;stopping=true;return;}
    idleRows.push_back(r);
  }
  void idleTransitionEnd(uint64_t owner,bool fault){
    // Called with frame_mutex and mutex held. In the controlled mode
    // there are no retained direct projection or asynchronous jobs.
    if(!arbiter.end(owner,fault)){idleFatal=true;stopping=true;return;}
    encoder->flush();idleKey=true;session_owner=0;
    dashboard.sceneBoundary(true);
    logInfo("MVR_IDLE_TRANSITION owner=%llu epoch=%llu fault=%d serial=%llu",(unsigned long long)owner,(unsigned long long)arbiter.epoch,int(fault),(unsigned long long)arbiter.serial);
    if(fault)for(int peer:open_fds)::shutdown(peer,SHUT_RDWR);
  }
  bool idleTick(){
    std::unique_lock<std::mutex> frame(frame_mutex,std::try_to_lock);
    if(!frame.owns_lock())return true;
    const auto at=nowNs();
    int64_t cutoff=0;
    {
      std::lock_guard<std::mutex> state(mutex);
      if(arbiter.expired(at)&&session_owner){
        logInfo("MVR_IDLE_WATCHDOG owner=%llu mode=%u",(unsigned long long)session_owner,unsigned(arbiter.mode));
        idleTransitionEnd(session_owner,true);
      }
      if(arbiter.finished&&open_fds.empty()&&arbiter.postCount>=36&&arbiter.mode==mvridle::Mode::Idle){
        stopping=true;return true;
      }
      if(arbiter.mode==mvridle::Mode::Pending)cutoff=last_predicted_ns;
    }
    if(catalogEnabled&&!catalogSelected&&!dashboard.catalogLive()){
      idleFatal=true;stopping=true;logInfo("MVR_CATALOG_CONTROL_LOST before_selection=1");return true;
    }
    if(!arbiter.permitRuntime(at,cutoff))return true;
    if(!driver->connected()){idleFatal=true;stopping=true;return false;}
    @autoreleasepool {
      mvr_tracking_response t{};driver->tracking(at,t);
      bool valid=mvridle::validTracking(t);
      auto mode=arbiter.mode;
      const float gain=valid?arbiter.brightness():0.f;
      ComposeFrame frameData;
      if(!idleRenderer.render(t,gain,valid,frameData))return false;
      const auto serial=arbiter.serial+1;
      bool panel=dashboard.frame(serial,t,frameData,valid&&gain>=1.f,catalogEnabled&&!catalogSelected&&!arbiter.finished&&mode==mvridle::Mode::Idle);
      CVPixelBufferRef b=compositor->compose(frameData);if(!b)return false;
      const auto composedAt=nowNs();
      bool saved=true;
      if(!arbiter.finished&&mode==mvridle::Mode::Idle){
        if(!panel)saved=saveIdleCapture(b,"pre-idle");
        else saved=saveIdleCapture(b,"idle-dashboard");
        if(saved&&arbiter.idleCount>=16&&!panel)saved=saveIdleCapture(b,"pre-idle-later");
      }else if(mode==mvridle::Mode::Fault)saved=saveIdleCapture(b,"fault-black");
      else if(mode==mvridle::Mode::Return&&gain==0)saved=saveIdleCapture(b,"return-black");
      else if(mode==mvridle::Mode::Idle&&arbiter.finished){
        saved=saveIdleCapture(b,panel?"returned-dashboard":"returned-idle");
      }
      FrameInfo info{};info.sample_id=t.sample_id;info.display_time_ns=at;info.submitted_ns=at;info.composed_ns=composedAt;
      if(valid){info.has_orientation=true;info.has_eye_views=true;info.head_orientation=t.head.orientation;
        for(int e=0;e<2;++e){info.eye_orientation[e]=t.views[e].pose.orientation;info.eye_fov[e]=t.views[e].fov;}}
      bool encoded=saved&&encoder->encode(b,info,idleKey);
      CVPixelBufferRelease(b);
      if(!encoded||!arbiter.commitRuntime(at,valid))return false;
      idleKey=false;
      idleRecord({serial,arbiter.epoch,0,t.sample_id,uint32_t(mode),1,uint32_t(valid),uint32_t(panel),at,t.time_ns,at,at,composedAt,nowNs(),gain});
      if(catalogEnabled&&!catalogSelected&&!arbiter.finished&&mode==mvridle::Mode::Idle){
        mvrcat::Selection selected{};
        if(dashboard.acceptCatalog(serial,t.sample_id,selected)){
          auto path=privatePath.substr(0,privatePath.find_last_of('/'));
          if(!mvrcat::publishSelection(path,selected))return false;
          catalogSelected=true;
          logInfo("MVR_CATALOG_SELECTED serial=%llu sample=%llu epoch=%llu revision=%llu clicks=%llu",
           (unsigned long long)selected.frame,(unsigned long long)selected.sample,(unsigned long long)selected.epoch,(unsigned long long)selected.revision,(unsigned long long)selected.clicks);
        }
      }
      if(!idleReady&&arbiter.idleCount>=36){
        const auto ready=options.snapshot_path+".idle-ready";
        int f=::open(ready.c_str(),O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,0600);
        if(f<0)return false;::close(f);idleReady=true;
        logInfo("MVR_IDLE_READY runtime_frames=%llu",(unsigned long long)arbiter.idleCount);
      }
    }
    return true;
  }
  void idleLoop(){
    @autoreleasepool {
      const int64_t begin=nowNs();uint64_t slot=0;
      while(!stopping){
        auto now=nowNs();
        if(now-begin>20'000'000'000ll){idleFatal=true;stopping=true;logInfo("MVR_IDLE_DEADLINE");break;}
        // Rational90Hz diagnostic scheduler. Do not burst replay missed
        // ticks or occupy the compositor while the app owns it.
        int64_t next=begin+int64_t(slot*1'000'000'000ull/90ull);
        if(next>now){std::this_thread::sleep_for(std::chrono::nanoseconds(next-now));continue;}
        uint64_t current=uint64_t(now-begin)*90ull/1'000'000'000ull;
        if(current>slot){idleSkipped+=current-slot;slot=current;}
        ++slot;
        if(!idleTick()){idleFatal=true;stopping=true;logInfo("MVR_IDLE_TICK_FAILED");break;}
      }
    }
  }
  void saveIdle(){
    if(!idleEnabled)return;
    // All client threads and the idle worker have joined before writing.
    auto path=options.snapshot_path+".ownership.csv";
    FILE* f=std::fopen(path.c_str(),"w");
    if(f){
      std::fprintf(f,"serial,epoch,app_frame,sample_id,mode,source,valid_tracking,dashboard,target_ns,pose_time_ns,submitted_ns,entry_ns,composed_ns,accepted_ns,gain\n");
      for(auto& r:idleRows)std::fprintf(f,"%llu,%llu,%llu,%llu,%u,%u,%u,%u,%lld,%lld,%lld,%lld,%lld,%lld,%.9g\n",(unsigned long long)r.serial,(unsigned long long)r.epoch,(unsigned long long)r.app_frame,(unsigned long long)r.sample,r.mode,r.source,r.valid,r.overlay,(long long)r.target,(long long)r.pose_time,(long long)r.submitted,(long long)r.entry,(long long)r.composed_at,(long long)r.accepted,r.gain);
      fclose(f);
    }
    logInfo("MVR_IDLE_SUMMARY serial=%llu runtime=%llu application=%llu post=%llu faults=%llu renderer_draws=%llu scheduler_skips=%llu fatal=%d finished=%d mode=%u",
      (unsigned long long)arbiter.serial,(unsigned long long)arbiter.idleCount,(unsigned long long)arbiter.appCount,(unsigned long long)arbiter.postCount,(unsigned long long)arbiter.faultCount,(unsigned long long)idleRenderer.draws(),(unsigned long long)idleSkipped,int(idleFatal.load()),int(arbiter.finished),unsigned(arbiter.mode));
  }

  // --- stale frames ---------------------------------------------------------------------------------------------
  // SteamVR's compositor runs in a process of its own and hands each frame over through a keyed mutex that, under
  // Mullion, it mostly sees time out ("rendering the next frame before the driver took the sync texture"). Now and
  // then a frame then reaches the headset that shows a view from a moment ago -- the menu looked at before a head
  // turn -- with nothing in its timing to tell. A swapchain's images take turns, so an image is drawn into every few
  // frames; one handed over again after a long gap holds an old picture. And a frame is drawn for where the head
  // was two or three refreshes ago: how its drawing pose sits from the head's current one barely changes from frame
  // to frame (whatever fixed rotation SteamVR's play space adds cancels out), so a frame where that jumps by tens of
  // degrees was drawn for an old head direction. A projection layer found stale either way is left out; a frame
  // whose first projection layer is stale is not shown at all, and the headset reprojects the previous one instead.
  // A jump that lasts (a recenter) is taken as the new normal after kRelearnFrames. frame_mutex guards all of this.
  struct LayerCheck {
    bool projection = false;
    uint32_t views = 0;
    uint64_t keys[2] = {};          // (client, swapchain, image) of each view
    uint32_t swapchain = 0, image = 0; // the first view's, for the log
    mvr_quat orientation{0, 0, 0, 1}; // what the layer was drawn for
  };
  static constexpr uint64_t kStaleImageFrames = 24; // a third of a second at 72 Hz: eight turns of a 3-image swapchain
  static constexpr uint64_t kNoteImageFrames = 9;
  static constexpr float kStaleAngleDeg = 45.0f; // a fresh frame's offset moves this much only above ~1000 deg/s
  static constexpr float kNoteAngleDeg = 15.0f;
  static constexpr uint32_t kRelearnFrames = 24;
  static constexpr uint64_t kSampleResetNs = 10'000'000'000; // a headset that reconnected starts its timestamps over
  std::map<uint64_t, uint64_t> image_last_frame; // when each image was last part of a frame
  uint64_t frames_seen = 0;
  uint64_t newest_sample_id = 0;
  uint64_t stale_frames_dropped = 0, stale_layers_dropped = 0, samples_back = 0;
  uint64_t worst_image_gap = 0, worst_sample_back_ns = 0;
  float worst_angle_deg = 0;
  uint32_t stale_notes_left = 12; // detail lines left in this report window
  mvr_quat drawn_offset{0, 0, 0, 1}; // the last accepted frame's drawing pose, relative to the head's then
  bool drawn_offset_known = false;
  uint32_t offset_misses = 0; // frames in a row whose offset jumped

  // An old picture can also arrive under a new pose: the image was handed over, but what it holds is what was drawn
  // a few hundred milliseconds ago, while the pose it names is the current one. The headset then shows the old view
  // where the head points now -- a one-frame twitch toward wherever the head was. Neither the image's turn nor the
  // pose gives that away, only the picture: a fresh frame looks most like the frame just before it, so one that looks
  // far more like a frame several back, which was drawn for a head direction degrees away from the one this frame
  // names, is that old view. Each composed frame leaves a small grey thumbnail of its left eye for the comparison.
  struct Shown {
    std::vector<float> thumb;
    mvr_quat orientation{0, 0, 0, 1}; // the drawing pose the frame named
  };
  static constexpr uint32_t kThumbWidth = 64, kThumbHeight = 36;
  static constexpr size_t kShownFrames = 90;     // a second and a quarter at 72 Hz
  static constexpr size_t kOldestNear = 3;       // frames this recent may look alike for good reason
  static constexpr float kContentJump = 2.0f;    // mean grey change from the frame before (of 255) worth a look
  static constexpr float kContentRatio = 0.5f;   // an older frame has to look this much closer than the last one
  static constexpr float kContentPoseDeg = 3.0f; // and have been drawn for a head direction this far off
  static constexpr uint32_t kMaxContentDrops = 3; // in a row; then the picture is taken as it is
  std::deque<Shown> shown;
  uint32_t content_drops_in_row = 0;
  uint64_t content_dropped = 0;
  size_t worst_content_age = 0;

  static std::vector<float> thumbnail(CVPixelBufferRef buffer) {
    std::vector<float> thumb;
    if (CVPixelBufferGetPixelFormatType(buffer) != kCVPixelFormatType_32BGRA ||
        CVPixelBufferLockBaseAddress(buffer, kCVPixelBufferLock_ReadOnly) != kCVReturnSuccess)
      return thumb;
    const auto *base = static_cast<const uint8_t *>(CVPixelBufferGetBaseAddress(buffer));
    const size_t stride = CVPixelBufferGetBytesPerRow(buffer);
    const size_t width = CVPixelBufferGetWidth(buffer) / 2, height = CVPixelBufferGetHeight(buffer); // left eye
    if (base && width >= 2 * kThumbWidth && height >= 2 * kThumbHeight) {
      thumb.resize(kThumbWidth * kThumbHeight);
      for (uint32_t ty = 0; ty < kThumbHeight; ++ty)
        for (uint32_t tx = 0; tx < kThumbWidth; ++tx) {
          const size_t x = (2 * tx + 1) * width / (2 * kThumbWidth), y = (2 * ty + 1) * height / (2 * kThumbHeight);
          float grey = 0;
          for (size_t dy = 0; dy < 2; ++dy)
            for (size_t dx = 0; dx < 2; ++dx) {
              const uint8_t *p = base + (y + dy) * stride + (x + dx) * 4; // B, G, R, A
              grey += 0.114f * p[0] + 0.587f * p[1] + 0.299f * p[2];
            }
          thumb[ty * kThumbWidth + tx] = grey * 0.25f;
        }
    }
    CVPixelBufferUnlockBaseAddress(buffer, kCVPixelBufferLock_ReadOnly);
    return thumb;
  }

  static float thumbDiff(const std::vector<float> &a, const std::vector<float> &b) {
    if (a.size() != b.size() || a.empty())
      return 0;
    float sum = 0;
    for (size_t i = 0; i < a.size(); ++i)
      sum += std::fabs(a[i] - b[i]);
    return sum / a.size();
  }

  // The commonest old picture is the image's own previous one. An application draws into its images in turn on a GPU
  // queue metalvrd does not wait on (under Mullion the compositor hands the frame over before the drawing is done), so
  // an image can be read before this turn's drawing lands: it still holds what it showed a full turn ago, exactly,
  // while the pose it names is the new one -- the view steps back a few degrees for a frame. A fresh drawing differs
  // from the image's last one whenever anything moved, so a picture identical to it while the frame before was
  // different is one not drawn yet: wait a moment and look again, and leave the frame out if it never arrives.
  static constexpr float kSameImage = 0.3f;     // mean grey change (of 255) that is the same picture
  static constexpr float kMovedSince = 1.0f;    // and the frame before has to differ by more than this
  static constexpr int64_t kRedrawWaitNs = 8'000'000; // how long to wait for the drawing to land
  std::map<uint64_t, std::vector<float>> image_thumbs; // each image's picture when it was last shown
  uint64_t undrawn_frames = 0, undrawn_waited = 0, undrawn_dropped = 0;
  int64_t worst_redraw_wait_ns = 0;

  // true when the picture is the image's previous one, not yet redrawn; frame_mutex held
  bool undrawn(uint64_t image, const std::vector<float> &thumb) const {
    if (thumb.empty() || shown.empty())
      return false;
    auto found = image_thumbs.find(image);
    if (found == image_thumbs.end())
      return false;
    const float same = thumbDiff(thumb, found->second);
    return same < kSameImage && thumbDiff(thumb, shown.back().thumb) > std::max(kMovedSince, 4.0f * same);
  }

  // false when the composed frame shows an old view under a new pose; frame_mutex held
  bool freshContent(std::vector<float> &&thumb, uint64_t image, const mvr_quat &drawn) {
    Shown now{std::move(thumb), drawn};
    if (now.thumb.empty())
      return true;
    if (!shown.empty() && shown.size() > kOldestNear) {
      const Shown &last = shown.back();
      const float jump = thumbDiff(now.thumb, last.thumb);
      if (jump > kContentJump) {
        float best = jump;
        size_t best_index = shown.size();
        for (size_t i = 0; i + kOldestNear <= shown.size(); ++i) { // ages kOldestNear and up
          const float d = thumbDiff(now.thumb, shown[i].thumb);
          if (d < best) {
            best = d;
            best_index = i;
          }
        }
        if (best_index < shown.size() && best < kContentRatio * jump) {
          const size_t age = shown.size() - best_index;
          const float then_deg = angleDeg(drawn, shown[best_index].orientation);
          const float last_deg = angleDeg(drawn, last.orientation);
          const bool stale = then_deg > kContentPoseDeg && then_deg > 2.0f * last_deg;
          const bool drop = stale && content_drops_in_row < kMaxContentDrops;
          if (stale && stale_notes_left) {
            --stale_notes_left;
            logDebug("frame %llu: looks like the frame %zu back (grey change %.1f, against %.1f from the last one), "
                     "which was drawn %.1f deg from this frame's pose (the last one %.1f deg)%s",
                     static_cast<unsigned long long>(frames_seen), age, best, jump, then_deg, last_deg,
                     drop ? "; frame not shown" : "; shown, too many in a row");
          }
          if (drop) {
            ++content_drops_in_row;
            ++content_dropped;
            worst_content_age = std::max(worst_content_age, age);
            return false;
          }
        }
      }
    }
    content_drops_in_row = 0;
    if (image)
      image_thumbs[image] = now.thumb;
    shown.push_back(std::move(now));
    if (shown.size() > kShownFrames)
      shown.pop_front();
    return true;
  }

  static uint64_t imageKey(uint64_t client, uint32_t swapchain, uint32_t image) {
    return (client << 48) ^ (static_cast<uint64_t>(swapchain) << 16) ^ image;
  }

  // the angle between two orientations, in degrees
  static float angleDeg(const mvr_quat &a, const mvr_quat &b) {
    const float na = std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z + a.w * a.w);
    const float nb = std::sqrt(b.x * b.x + b.y * b.y + b.z * b.z + b.w * b.w);
    if (na < 1e-6f || nb < 1e-6f)
      return 0;
    float d = std::fabs(a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w) / (na * nb);
    if (d > 1.0f)
      d = 1.0f;
    return 2.0f * std::acos(d) * 57.2957795f;
  }

  // false when nothing of the frame is left to show
  bool filterStale(const mvr_frame_end_request &request, ComposeFrame &frame, const std::vector<LayerCheck> &checks,
                   const mvr_quat *head) {
    const uint64_t number = ++frames_seen;
    // sample ids are tracking timestamps: one older than the newest seen names a pose from before it
    if (request.sample_id) {
      if (request.sample_id >= newest_sample_id || newest_sample_id - request.sample_id > kSampleResetNs) {
        newest_sample_id = request.sample_id;
      } else {
        ++samples_back;
        worst_sample_back_ns = std::max(worst_sample_back_ns, newest_sample_id - request.sample_id);
      }
    }
    std::vector<bool> keep(checks.size(), true);
    bool drop_frame = false, first_projection = true;
    for (size_t i = 0; i < checks.size(); ++i) {
      const LayerCheck &c = checks[i];
      if (!c.projection)
        continue;
      uint64_t gap = 0;
      for (uint32_t v = 0; v < c.views; ++v) {
        auto found = image_last_frame.find(c.keys[v]);
        if (found != image_last_frame.end())
          gap = std::max(gap, number - found->second);
        image_last_frame[c.keys[v]] = number;
      }
      float angle = 0;
      bool angle_stale = false;
      if (head) {
        const mvr_quat offset = quatNormalize(quatMul(quatConj(*head), c.orientation));
        if (drawn_offset_known)
          angle = angleDeg(offset, drawn_offset);
        angle_stale = angle > kStaleAngleDeg;
        if (first_projection) {
          if (!angle_stale) {
            drawn_offset = offset;
            drawn_offset_known = true;
            offset_misses = 0;
          } else if (++offset_misses >= kRelearnFrames) {
            drawn_offset = offset; // it stayed there: a new normal, not an old frame
            offset_misses = 0;
            angle_stale = false;
          }
        }
      }
      worst_image_gap = std::max(worst_image_gap, gap);
      worst_angle_deg = std::max(worst_angle_deg, angle);
      const bool stale = gap > kStaleImageFrames || angle_stale;
      if (stale) {
        keep[i] = false;
        if (first_projection)
          drop_frame = true;
      }
      if ((gap > kNoteImageFrames || angle > kNoteAngleDeg) && stale_notes_left) {
        --stale_notes_left;
        logDebug("frame %llu: layer %zu (swapchain %u image %u) last shown %llu frames ago, drawn %.0f deg off from "
                 "recent frames%s",
                 static_cast<unsigned long long>(number), i, c.swapchain, c.image, static_cast<unsigned long long>(gap),
                 angle, !stale ? "" : first_projection ? "; frame not shown" : "; layer left out");
      }
      first_projection = false;
    }
    if (drop_frame) {
      ++stale_frames_dropped;
      return false;
    }
    size_t kept = 0;
    for (size_t i = 0; i < frame.layers.size() && i < keep.size(); ++i) {
      if (!keep[i]) {
        ++stale_layers_dropped;
        continue;
      }
      if (kept != i)
        frame.layers[kept] = std::move(frame.layers[i]);
      ++kept;
    }
    frame.layers.resize(kept);
    return !frame.layers.empty();
  }

  void onEncoded(EncodedFrame &&frame) {
    if (!frame.config.empty())
      driver->sendVideoConfig(frame.info.codec, frame.config.data(), frame.config.size());
    driver->sendFrame(frame.info, frame.data.data(), frame.data.size());
  }

  template <typename T> bool respond(Client &client, uint16_t type, const T &payload) {
    mvr_header header{MVR_MAGIC, static_cast<uint16_t>(type | MVR_RESPONSE_BIT), 0, sizeof(T)};
    uint8_t buffer[sizeof(mvr_header) + sizeof(T)];
    std::memcpy(buffer, &header, sizeof(header));
    std::memcpy(buffer + sizeof(header), &payload, sizeof(T));
    return writeFull(client.fd, buffer, sizeof(buffer));
  }

  bool respondResult(Client &client, uint16_t type, uint32_t result) {
    return respond(client, type, mvr_result_response{result});
  }

  uint32_t createSwapchain(Client &client, const mvr_swapchain_create_request &request) {
    if (!request.image_count || !request.array_size || !request.width || !request.height ||
        request.array_size > MVR_MAX_SWAPCHAIN_IMAGES || request.image_count > MVR_MAX_SWAPCHAIN_IMAGES ||
        request.image_count * request.array_size > MVR_MAX_SWAPCHAIN_IMAGES)
      return MVR_ERR_INVALID;
    if (client.swapchains.count(request.swapchain_id))
      return MVR_ERR_INVALID;
    const MTLPixelFormat format = metalFormat(request.format);
    Swapchain swapchain;
    swapchain.width = request.width;
    swapchain.height = request.height;
    swapchain.array_size = request.array_size;
    swapchain.image_count = request.image_count;
    const uint32_t shares = request.image_count * request.array_size;
    if(client.graphics_api!=MVR_GFX_METAL||client.peer_pid!=uint32_t(privateApp)||request.share_kind!=mvrprivate::kind||request.reserved!=mvrprivate::version||request.swapchain_id<=client.lastPrivateSwapchain||request.width>8192||request.height>8192||format==MTLPixelFormatInvalid||client.swapchains.size()>=16)return MVR_ERR_SHARE;
    // Receive rights only on the private inherited channel and require the
    // same actual kernel sender PID as this control connection.
    mvrprivate::Receipt receipt;
    if(!receipt.read(privateMailbox,privateApp))return MVR_ERR_SHARE;
    auto reg=receipt.as<mvrprivate::Registration>(mvrprivate::REGISTER,true);
    if(!reg||!mvrprivate::metadataMatches(*reg,request,shares))return MVR_ERR_SHARE;
    for (uint32_t i = 0; i < shares; ++i) {
      id<MTLTexture> texture = nil;
      IOSurfaceRef surface=IOSurfaceLookupFromMachPort(reg->images[i].name);
      if(!surface)return MVR_ERR_SHARE;
      const uint32_t expectedPixel=(request.format==MVR_FORMAT_RGBA8_UNORM||request.format==MVR_FORMAT_RGBA8_SRGB)?0x52474241u:(request.format==MVR_FORMAT_RGBA16_FLOAT?0x52476841u:0x42475241u);
      const size_t bytes=request.format==MVR_FORMAT_RGBA16_FLOAT?8:4;
      bool valid=IOSurfaceGetID(surface)==reg->ids[i]&&IOSurfaceGetWidth(surface)==request.width&&IOSurfaceGetHeight(surface)==request.height&&IOSurfaceGetPixelFormat(surface)==expectedPixel&&IOSurfaceGetPlaneCount(surface)==0&&IOSurfaceGetBytesPerElement(surface)==bytes&&IOSurfaceGetBytesPerRow(surface)>=size_t(request.width)*bytes&&IOSurfaceGetAllocSize(surface)>=IOSurfaceGetBytesPerRow(surface)*request.height;
      if(valid){
        auto desc=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:format width:request.width height:request.height mipmapped:NO];
        desc.storageMode=MTLStorageModeShared;desc.usage=MTLTextureUsageShaderRead;
        texture=[device newTextureWithDescriptor:desc iosurface:surface plane:0];
      }
      CFRelease(surface);
      if (!texture)
        return MVR_ERR_SHARE;
      if (texture.textureType != MTLTextureType2D || texture.width != request.width ||
          texture.height != request.height) {
        logInfo("swapchain %u image %u: the shared texture is %lux%lu type %lu, not the %ux%u 2D texture declared",
                request.swapchain_id, i, static_cast<unsigned long>(texture.width),
                static_cast<unsigned long>(texture.height), static_cast<unsigned long>(texture.textureType),
                request.width, request.height);
        return MVR_ERR_SHARE;
      }
      swapchain.textures.push_back(texture);
    }
    logDebug("client %llu: swapchain %u %ux%u, %u images x %u slices, Metal format %lu",
             static_cast<unsigned long long>(client.id), request.swapchain_id, request.width, request.height,
             request.image_count, request.array_size,
             static_cast<unsigned long>(swapchain.textures.front().pixelFormat));
    client.swapchains.emplace(request.swapchain_id, std::move(swapchain));
    client.lastPrivateSwapchain=request.swapchain_id;
    logInfo("MVR_PRIVATE_IMPORTED swapchain=%u shares=%u kernel_pid_verified=1",request.swapchain_id,shares);
    return MVR_OK;
  }

  // Explicit synthetic warm-up only inside this authenticated local simulator.
  // All four outputs stay retained until warm-up finishes, forcing distinct
  // pool allocations. None enters the encoder or the live frame counters.
  bool prewarmLocalCompositor(const VideoParams& params){
    @autoreleasepool {
      if(!privateOpenVR||!(driver->systemInfo().flags&MVR_SYSTEM_SIMULATED)||
         driver->displaysFrames()||params.frame_width!=2944||params.frame_height!=1472||
         params.foveation.enabled)return false;
      const auto info=driver->systemInfo();
      if(info.eye_width!=2208||info.eye_height!=2208)return false;
      const auto start=nowNs();
      auto q=[device newCommandQueue];if(!q)return false;
      ComposeFrame frame;ComposeLayer layer;
      layer.type=MVR_LAYER_PROJECTION;layer.flags=0;layer.eye_mask=3;
      auto desc=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm width:info.eye_width height:info.eye_height mipmapped:NO];
      desc.storageMode=MTLStorageModePrivate;desc.usage=MTLTextureUsageRenderTarget|MTLTextureUsageShaderRead;
      auto cb=[q commandBuffer];if(!cb)return false;
      for(int eye=0;eye<2;eye++){
        auto tex=[device newTextureWithDescriptor:desc];if(!tex)return false;
        auto pass=[MTLRenderPassDescriptor renderPassDescriptor];
        pass.colorAttachments[0].texture=tex;pass.colorAttachments[0].loadAction=MTLLoadActionClear;
        pass.colorAttachments[0].storeAction=MTLStoreActionStore;
        pass.colorAttachments[0].clearColor=eye?MTLClearColorMake(0,0,1,1):MTLClearColorMake(1,0,0,1);
        auto enc=[cb renderCommandEncoderWithDescriptor:pass];if(!enc)return false;[enc endEncoding];
        layer.views[eye].texture=tex;layer.views[eye].rect={0,0,int32_t(info.eye_width),int32_t(info.eye_height)};
      }
      [cb commit];[cb waitUntilCompleted];if(cb.status!=MTLCommandBufferStatusCompleted)return false;
      frame.layers.push_back(std::move(layer));
      struct Held{std::array<CVPixelBufferRef,4> b{};~Held(){for(auto x:b)if(x)CVPixelBufferRelease(x);}} held;
      std::set<IOSurfaceID> ids;
      for(unsigned i=0;i<held.b.size();i++){
        auto out=compositor->compose(frame);held.b[i]=out;
        if(!out||CVPixelBufferGetWidth(out)!=2944||CVPixelBufferGetHeight(out)!=1472||
           CVPixelBufferGetPixelFormatType(out)!=kCVPixelFormatType_32BGRA)return false;
        auto surf=CVPixelBufferGetIOSurface(out);
        if(!surf||!ids.insert(IOSurfaceGetID(surf)).second)return false;
        if(CVPixelBufferLockBaseAddress(out,kCVPixelBufferLock_ReadOnly)!=kCVReturnSuccess)return false;
        const auto data=static_cast<const uint8_t*>(CVPixelBufferGetBaseAddress(out));
        const size_t stride=CVPixelBufferGetBytesPerRow(out);
        bool ok=data&&stride>=2944*4;
        if(ok){
          auto l=data+736*stride+736*4;auto r=data+736*stride+2208*4;
          ok=l[0]==0&&l[1]==0&&l[2]==255&&l[3]==255&&r[0]==255&&r[1]==0&&r[2]==0&&r[3]==255;
        }
        auto unlock=CVPixelBufferUnlockBaseAddress(out,kCVPixelBufferLock_ReadOnly);
        if(!ok||unlock!=kCVReturnSuccess)return false;
      }
      logInfo("MVR_LOCAL_WARMUP buffers=%zu verified_pixels=%zu encoded=0 total_ms=%.6f",ids.size(),ids.size()*2,(nowNs()-start)/1e6);
      return true;
    }
  }

  mvr_frame_wait_response waitFrame(Client& client,int64_t* latestStart=nullptr) {
    mvr_frame_wait_response response{};
    const mvr_system_info info = driver->systemInfo();
    const float hz = info.refresh_hz > 1.0f ? info.refresh_hz : 72.0f;
    const int64_t period = static_cast<int64_t>(1e9 / hz);
    std::lock_guard<std::mutex> lock(mutex);
    // Only the session owner can advance the shared application clock.
    if(session_owner!=client.id){response.result=MVR_ERR_STATE;return response;}
    const int64_t now=nowNs();
    const int64_t epoch=driver->virtualDisplayEpochNs();
    if(latestStart&&(!(info.flags&MVR_SYSTEM_TIMED_FRAME_WAIT)||client.graphics_api!=MVR_GFX_METAL||epoch<=0)){
      response.result=MVR_ERR_STATE;return response;
    }
    // Experimental virtual wired timing: start application work 2 ms
    // before the preceding refresh, target the next refresh on the SAME grid.
    // Allows 8.5 ms of work before a 6 ms late-warp lead at 80 Hz.
    double extraMs=2;
    bool widePhase=false;
    if(epoch>0){
      if(const char* v=std::getenv("MVR_SIM_APP_WIDE_PHASE"))widePhase=v[0]=='1';
      if(const char* v=std::getenv("MVR_SIM_APP_LEAD_EXTRA_MS")){
        const double n=std::atof(v);
        if(std::isfinite(n)&&n>=0&&n<=(widePhase?10:8))extraMs=n;
      }
    }
    const auto adapt=std::getenv("MVR_SIM_ADAPTIVE_PHASE");
    const bool useAdaptive=epoch>0&&latestStart&&widePhase&&adapt&&adapt[0]=='1';
    const auto extended=std::getenv("MVR_SIM_APP_EXTENDED_PHASE");
    const bool useExtended=epoch>0&&latestStart&&widePhase&&!useAdaptive&&extended&&extended[0]=='1';
    const int64_t requested=static_cast<int64_t>(extraMs*1e6);
    int64_t extra=epoch>0?clampAppPhase(requested,period,widePhase,useExtended):0;
    if(useExtended&&!last_wake_ns)logInfo("sim extended fixed phase: requested=%.3f effective=%.3f ms",requested/1e6,extra/1e6);
    if(useAdaptive&&!adaptiveActive){
      const auto conservative=std::getenv("MVR_SIM_ADAPTIVE_CONSERVATIVE");
      adaptivePhase.reset(extra,period,conservative&&conservative[0]=='1');adaptiveActive=true;
    }
    if(useAdaptive)extra=adaptivePhase.phase;
    // Re-anchor the wake to the previous *target*, not previous wake:
    // changing the phase must not move the virtual display lattice.
    int64_t wake = (useAdaptive||useExtended)&&last_predicted_ns?last_predicted_ns-extra:last_wake_ns+period;
    int64_t adaptiveLead=0;
    if(epoch>0&&!last_wake_ns){
      const int64_t phase=epoch-extra;
      wake=phase+((std::max<int64_t>(0,now-phase)/period)+1)*period;
    }
    // Allow a bounded late start only when we still have sufficient time
    // before the compositor's scheduled work for this predicted target.
    // Keep old behaviour for non-simulated backends and opt-out comparisons.
    int64_t grace=0,latestOffset=0;
    if(epoch>0){
      double graceMs=0,leadMs=4,renderBudgetMs=2.5,guardMs=0;
      if(const char* v=std::getenv("MVR_SIM_APP_LATE_GRACE_MS")){double n=std::atof(v);if(std::isfinite(n)&&n>=0&&n<=8)graceMs=n;}
      if(const char* v=std::getenv("MVR_SIM_PRESENT_LEAD_MS")){double n=std::atof(v);if(std::isfinite(n)&&n>=1&&n<=10)leadMs=n;}
      if(const char* v=std::getenv("MVR_SIM_APP_RENDER_BUDGET_MS")){double n=std::atof(v);if(std::isfinite(n)&&n>=1&&n<=8)renderBudgetMs=n;}
      const int64_t lead=std::min<int64_t>(period*3/4,static_cast<int64_t>(leadMs*1e6));
      adaptiveLead=lead;
      latestOffset=std::max<int64_t>(0,std::min(period/2,period+extra-lead-static_cast<int64_t>(renderBudgetMs*1e6)));
      // Protect the compositor window from a late application start.
      // Admission control only: cannot preempt already submitted GPU work.
      // Retain 0.25ms of timer tolerance where the original budget permits.
      if(latestStart)if(const char* v=std::getenv("MVR_SIM_GPU_GUARD_MS")){
        double n=std::atof(v);if(std::isfinite(n)&&n>=0&&n<=3)guardMs=n;
      }
      const int64_t reserve=std::min<int64_t>(static_cast<int64_t>(guardMs*1e6),std::max<int64_t>(0,latestOffset-250000));
      latestOffset-=reserve;
      if(!last_wake_ns&&guardMs>0)logInfo("sim GPU admission guard requested=%.3f effective=%.3f cutoff_offset=%.3f ms",guardMs,reserve/1e6,latestOffset/1e6);
      grace=std::min(static_cast<int64_t>(graceMs*1e6),latestOffset);
    }
    const int64_t original=wake;
    if(last_wake_ns&&wake<now){++late_frames;max_late_ns=std::max(max_late_ns,now-wake);}
    const auto choice=chooseWake(wake,now,period,grace);
    wake=choice.wake;
    if(last_wake_ns){pace_skipped+=choice.skipped;pace_recovered+=choice.recovered;}
    last_wake_ns = wake;
    response.result = MVR_OK;
    response.should_render = driver->connected() ? 1 : 0;
    response.frame_id = next_frame++;
    response.period_ns = period;
    response.wake_time_ns = wake;
    // a frame begun at its wake time is on the headset's display about two periods later: one to render, one to
    // encode, send and decode. The headset reprojects from the pose the frame carries, so this only has to be close.
    response.predicted_display_time_ns = wake + (epoch>0?period+extra:2*period);
    last_predicted_ns=response.predicted_display_time_ns;
    if(useAdaptive)phaseReservations[response.frame_id%phaseReservations.size()]={response.frame_id,wake,last_predicted_ns,period,adaptiveLead};
    if(latestStart)*latestStart=latestOffset>0?wake+latestOffset:0;
    if(pacer_trace&&*pacer_trace&&pace_rows.size()<100000)
      pace_rows.push_back({response.frame_id,now,original,wake,response.predicted_display_time_ns,grace,choice.skipped,choice.recovered,extra,adaptivePhase.lastEstimate,adaptivePhase.updates,adaptivePhase.samples});
    return response;
  }

  uint32_t endFrame(Client &client, const mvr_frame_end_request &request, const mvr_layer *layers,
                    bool* retained_projection=nullptr) {
    const int64_t submitted_ns = nowNs();
    {
      std::lock_guard<std::mutex> lock(mutex);
      if (session_owner != client.id)
        return MVR_ERR_STATE;
      if(adaptiveActive&&request.layer_count){
        auto& r=phaseReservations[request.frame_id%phaseReservations.size()];
        if(r.frame==request.frame_id&&r.target==request.display_time_ns){
          adaptivePhase.observe(submitted_ns-r.wake,r.period,r.lead);r.frame=0;
        }
      }
    }
    if (!request.layer_count || !driver->connected())
      return MVR_OK;

    ComposeFrame frame;
    std::vector<LayerCheck> checks; // one per layer in frame.layers, for filterStale
    bool have_eyes = false;
    for (uint32_t i = 0; i < request.layer_count; ++i) {
      const mvr_layer &in = layers[i];
      ComposeLayer layer;
      layer.type = in.type;
      layer.flags = in.flags;
      layer.eye_mask = in.eye_mask ? in.eye_mask : 3;
      layer.quad_pose = in.quad_pose;
      layer.quad_width = in.quad_width;
      layer.quad_height = in.quad_height;
      const uint32_t views = in.type == MVR_LAYER_PROJECTION ? 2 : in.type == MVR_LAYER_QUAD ? 1 : 0;
      if (!views)
        return MVR_ERR_INVALID;
      for (uint32_t v = 0; v < views; ++v) {
        const mvr_layer_view &view = in.views[v];
        auto found = client.swapchains.find(view.swapchain_id);
        if (found == client.swapchains.end())
          return MVR_ERR_INVALID;
        const Swapchain &swapchain = found->second;
        if (view.image_index >= swapchain.image_count || view.array_index >= swapchain.array_size)
          return MVR_ERR_INVALID;
        // a mirrored rect is checked by the region it covers
        const int64_t x0 = std::min<int64_t>(view.rect.x, static_cast<int64_t>(view.rect.x) + view.rect.width);
        const int64_t x1 = std::max<int64_t>(view.rect.x, static_cast<int64_t>(view.rect.x) + view.rect.width);
        const int64_t y0 = std::min<int64_t>(view.rect.y, static_cast<int64_t>(view.rect.y) + view.rect.height);
        const int64_t y1 = std::max<int64_t>(view.rect.y, static_cast<int64_t>(view.rect.y) + view.rect.height);
        if (!view.rect.width || !view.rect.height || x0 < 0 || y0 < 0 || x1 > swapchain.width || y1 > swapchain.height)
          return MVR_ERR_INVALID;
        layer.views[v].texture = swapchain.textures[view.image_index * swapchain.array_size + view.array_index];
        layer.views[v].rect = view.rect;
      }
      if (in.type == MVR_LAYER_PROJECTION && !have_eyes) {
        for (int eye = 0; eye < 2; ++eye) {
          frame.eye_pose[eye] = in.views[eye].pose;
          frame.eye_fov[eye] = in.views[eye].fov;
        }
        have_eyes = true;
      }
      LayerCheck check;
      check.projection = in.type == MVR_LAYER_PROJECTION;
      check.views = views;
      for (uint32_t v = 0; v < views; ++v)
        check.keys[v] = imageKey(client.id, in.views[v].swapchain_id, in.views[v].image_index);
      check.swapchain = in.views[0].swapchain_id;
      check.image = in.views[0].image_index;
      check.orientation = in.views[0].pose.orientation;
      checks.push_back(check);
      frame.layers.push_back(std::move(layer));
    }
    // where the head points now, to tell a frame drawn for somewhere else
    mvr_tracking_response now_tracking{};
    driver->tracking(nowNs(), now_tracking);
    const bool head_known = (now_tracking.flags & MVR_TRACKING_HEAD_VALID) != 0;
    if (!have_eyes) {
      // only quads: place them with the newest poses
      mvr_tracking_response tracking{};
      driver->tracking(request.display_time_ns, tracking);
      for (int eye = 0; eye < 2; ++eye) {
        frame.eye_pose[eye] = tracking.views[eye].pose;
        frame.eye_fov[eye] = tracking.views[eye].fov;
      }
    }
    frame.head_pose.orientation = frame.eye_pose[0].orientation;
    frame.head_pose.position = (frame.eye_pose[0].position + frame.eye_pose[1].position) * 0.5f;

    uint64_t first_image = 0; // the bottom projection layer's left image, whose picture is checked
    for (const LayerCheck &c : checks)
      if (c.projection) {
        first_image = c.keys[0];
        break;
      }

    std::lock_guard<std::mutex> lock(frame_mutex);
    const int64_t exclusiveEntry=nowNs();
    if(idleEnabled&&(!arbiter.permitApp(client.id,request.frame_id,request.display_time_ns)||!have_eyes||
       !mvridle::validTracking(now_tracking)||!mvrdb::validPose(frame.head_pose)||
       !mvrdb::validPose(frame.eye_pose[0])||!mvrdb::validPose(frame.eye_pose[1])||
       !mvridle::validFov(frame.eye_fov[0])||!mvridle::validFov(frame.eye_fov[1])))return MVR_ERR_STATE;
    if (!filterStale(request, frame, checks, head_known ? &now_tracking.head.orientation : nullptr))
      return MVR_OK; // all of it was an old picture: the headset keeps showing the frame before
    if(idleEnabled&&arbiter.mode==mvridle::Mode::Pending){encoder->flush();dashboard.sceneBoundary(false);}
    const bool dashboardVisible=dashboard.frame(idleEnabled?arbiter.serial+1:request.frame_id,now_tracking,frame);
    const VideoParams params = driver->videoParams();
    if (!params.frame_width || !params.frame_height)
      return MVR_OK;
    const bool displays = driver->displaysFrames();
    // Only opaque, full-resolution, two-eye projection frames qualify.
    // Snapshot, scaling, blending, cropped and layered paths remain unchanged.
    if(retained_projection&&driver->supportsDirectProjection()&&have_eyes&&frame.layers.size()==1&&
       !params.foveation.enabled&&options.snapshot_path.empty()&&!g_snapshot_requested){
      auto& layer=frame.layers.front();
      bool valid=layer.type==MVR_LAYER_PROJECTION&&layer.flags==0&&layer.eye_mask==3;
      for(int e=0;e<2;++e){
        auto& v=layer.views[e];auto fmt=v.texture.pixelFormat;
        valid=valid&&v.texture&&v.rect.x==0&&v.rect.y==0&&v.rect.width>0&&v.rect.height>0&&
          (uint32_t)v.rect.width==params.frame_width/2&&(uint32_t)v.rect.height==params.frame_height&&
          v.texture.width==(uint32_t)v.rect.width&&v.texture.height==(uint32_t)v.rect.height&&
          (fmt==MTLPixelFormatRGBA8Unorm||fmt==MTLPixelFormatBGRA8Unorm||
           fmt==MTLPixelFormatRGBA8Unorm_sRGB||fmt==MTLPixelFormatBGRA8Unorm_sRGB||fmt==MTLPixelFormatRGBA16Float);
      }
      if(valid){
        const auto begin=nowNs();
        FrameInfo info{};
        info.sample_id=request.sample_id;info.display_time_ns=request.display_time_ns;
        info.submitted_ns=submitted_ns;info.composed_ns=begin;info.has_orientation=true;info.has_eye_views=true;
        if(request.reserved==MVR_FRAME_PRODUCER_EVENT){info.producer_event=client.producerEvent;info.producer_value=request.frame_id;}
        info.head_orientation=frame.head_pose.orientation;
        for(int e=0;e<2;++e){info.eye_orientation[e]=frame.eye_pose[e].orientation;info.eye_fov[e]=frame.eye_fov[e];}
        if(driver->displayProjection(info,(__bridge void*)layer.views[0].texture,(__bridge void*)layer.views[1].texture)){
          *retained_projection=true;
          const auto done=nowNs();++composed;
          if(compose_trace&&*compose_trace&&compose_timings.size()<100000)
            compose_timings.push_back({request.frame_id,(done-begin)/1e6,-1,-1,request.display_time_ns,done});
          return MVR_OK;
        }
      }
    }
    if (!compositor->configure(params.frame_width, params.frame_height, displays ? Foveation{} : params.foveation) ||
        (!displays && !encoder->configure(params)))
      return MVR_ERR_INTERNAL;

    const int64_t begin = nowNs();
    auto* converter=displays?nullptr:encoder->compositionConverter();
    if(converter&&(!privateOpenVR||client.privateCompanion||client.peer_pid!=uint32_t(privateApp)||
       client.graphics_api!=MVR_GFX_METAL||!(driver->systemInfo().flags&MVR_SYSTEM_SIMULATED)||
       params.foveation.enabled||params.frame_width!=2944||params.frame_height!=1472))return MVR_ERR_INTERNAL;
    struct BatchLease{CVPixelBufferRef buffer=nullptr;~BatchLease(){if(buffer)CVPixelBufferRelease(buffer);}} batched;
    CVPixelBufferRef buffer = converter?compositor->compose(frame,converter,&batched.buffer):compositor->compose(frame);
    if (!buffer)
      return MVR_ERR_INTERNAL;
    // The picture checks are for Direct3D applications (SteamVR's compositor, games under Mullion), whose drawing
    // nothing orders before the frame is handed over. The Metal runtime waits for the application's GPU work before
    // releasing an image, so a Metal frame is always drawn -- and a scene that animates in a loop while the head turns
    // would only look like an old view.
    if (have_eyes && client.graphics_api != MVR_GFX_METAL) {
      std::vector<float> thumb = thumbnail(buffer);
      if (undrawn(first_image, thumb)) {
        // the image still holds its last picture: give the application's drawing a moment to land
        ++undrawn_frames;
        const int64_t wait_begin = nowNs();
        while (undrawn(first_image, thumb) && nowNs() - wait_begin < kRedrawWaitNs) {
          std::this_thread::sleep_for(std::chrono::microseconds(1500));
          CVPixelBufferRelease(buffer);
          buffer = compositor->compose(frame);
          if (!buffer)
            return MVR_ERR_INTERNAL;
          thumb = thumbnail(buffer);
        }
        const int64_t waited = nowNs() - wait_begin;
        worst_redraw_wait_ns = std::max(worst_redraw_wait_ns, waited);
        if (undrawn(first_image, thumb)) {
          ++undrawn_dropped;
          if (stale_notes_left) {
            --stale_notes_left;
            logDebug("frame %llu: image still held its last picture after %.1f ms; frame not shown",
                     static_cast<unsigned long long>(frames_seen), waited / 1e6);
          }
          CVPixelBufferRelease(buffer);
          return MVR_OK; // the headset keeps showing the frame before
        }
        ++undrawn_waited;
      }
      if (!freshContent(std::move(thumb), first_image, frame.head_pose.orientation)) {
        CVPixelBufferRelease(buffer);
        return MVR_OK; // an old view: the headset keeps showing the frame before
      }
    }
    const int64_t compose_done=nowNs();
    compose_ns_total += compose_done - begin;
    ++composed;
    if(compose_trace&&*compose_trace&&compose_timings.size()<100000)
      compose_timings.push_back({request.frame_id,(compose_done-begin)/1e6,compositor->lastGpuMs(),compositor->lastCommitWaitMs(),request.display_time_ns,compose_done,compositor->lastGPUPhase()});

    if(idleEnabled){
      if(!saveIdleCapture(buffer,"application")){CVPixelBufferRelease(buffer);return MVR_ERR_INTERNAL;}
    }else if(!dashboard.capture(buffer,dashboardVisible,options.snapshot_path)){CVPixelBufferRelease(buffer);return MVR_ERR_INTERNAL;}
    if (!options.snapshot_path.empty() && composed == options.snapshot_frame) {
      if (writePixelBufferPNG(buffer, options.snapshot_path.c_str()))
        logInfo("wrote composed frame %llu to %s", static_cast<unsigned long long>(composed),
                options.snapshot_path.c_str());
      else
        logInfo("could not write %s", options.snapshot_path.c_str());
    }
    if (g_snapshot_requested) {
      g_snapshot_requested = 0;
      if(encodedAsync(client)){
        logInfo("MVR_ASYNC_SNAPSHOT_DENIED signal=1");
      }else{
      const char *home = std::getenv("HOME");
      const std::string path = std::string(home ? home : "/tmp") + "/.metalsharp/logs/metalvr-snapshot.png";
      logInfo(writePixelBufferPNG(buffer, path.c_str()) ? "wrote the composed frame to %s" : "could not write %s",
              path.c_str());
      for (size_t l = 0; l < frame.layers.size(); ++l)
        for (int eye = 0; eye < 2; ++eye) {
          const ComposeLayerView &v = frame.layers[l].views[eye];
          logInfo("snapshot: layer %zu eye %d: type %u flags %x, texture %s %lux%lu format %lu storage %lu, rect %d,%d "
                  "%dx%d, fov %.3f %.3f %.3f %.3f",
                  l, eye, frame.layers[l].type, frame.layers[l].flags, v.texture ? "yes" : "none",
                  (unsigned long)v.texture.width, (unsigned long)v.texture.height,
                  (unsigned long)v.texture.pixelFormat, (unsigned long)v.texture.storageMode, v.rect.x, v.rect.y,
                  v.rect.width, v.rect.height, frame.eye_fov[eye].left, frame.eye_fov[eye].right,
                  frame.eye_fov[eye].up, frame.eye_fov[eye].down);
          const std::string raw = std::string(home ? home : "/tmp") + "/.metalsharp/logs/metalvr-snapshot-layer" +
                                  std::to_string(l) + "-eye" + std::to_string(eye) + ".png";
          if (v.texture && !compositor->writeTexturePNG(v.texture, raw.c_str()))
            logInfo("snapshot: could not write %s", raw.c_str());
        }
      // every image the client shares, shown or not: with SteamVR an application's own eye images are swapchains
      // of their own, which its compositor draws from
      for (auto &entry : client.swapchains)
        for (size_t i = 0; i < entry.second.textures.size(); ++i) {
          id<MTLTexture> texture = entry.second.textures[i];
          const std::string raw = std::string(home ? home : "/tmp") + "/.metalsharp/logs/metalvr-snapshot-swapchain" +
                                  std::to_string(entry.first) + "-" + std::to_string(i) + ".png";
          double color = 0, alpha = 0;
          const bool written = texture && compositor->writeTexturePNG(texture, raw.c_str(), &color, &alpha);
          logInfo("snapshot: swapchain %u image %zu: %lux%lu format %lu, mean colour %.2f alpha %.2f of 255%s",
                  entry.first, i, (unsigned long)texture.width, (unsigned long)texture.height,
                  (unsigned long)texture.pixelFormat, color, alpha, written ? "" : " (not written)");
        }
      }
    }

    if (displays) {
      // a headset on the Mac's display: the driver draws the composed frame itself
      FrameInfo info;
      info.sample_id = request.sample_id;
      info.display_time_ns = request.display_time_ns;
      info.submitted_ns = submitted_ns;
      info.composed_ns = nowNs();
      info.head_orientation = frame.head_pose.orientation;
      info.has_orientation = have_eyes;
      info.has_eye_views = have_eyes;
      for(int eye=0;eye<2;++eye){
        info.eye_orientation[eye]=frame.eye_pose[eye].orientation;
        info.eye_fov[eye]=frame.eye_fov[eye];
      }
      driver->displayFrame(info, buffer);
      CVPixelBufferRelease(buffer);
      return MVR_OK;
    }

    bool keyframe = driver->consumeKeyframeRequest();
    {
      std::lock_guard<std::mutex> state(mutex);
      keyframe = keyframe || keyframe_wanted;
      keyframe_wanted = false;
    }
    const int64_t encode_begin = nowNs();
    FrameInfo info;
    info.sample_id = request.sample_id;
    info.display_time_ns = request.display_time_ns;
    info.submitted_ns = submitted_ns;
    info.composed_ns = encode_begin;
    const bool encoded=encoder->encode(converter?batched.buffer:buffer, info, keyframe);
    if(idleEnabled&&encoded){
      if(!arbiter.commitApp(client.id,request.frame_id,request.display_time_ns,nowNs())){
        idleFatal=true;stopping=true;CVPixelBufferRelease(buffer);return MVR_ERR_STATE;
      }
      idleRecord({arbiter.serial,arbiter.epoch,request.frame_id,request.sample_id,uint32_t(arbiter.mode),2,1,uint32_t(dashboardVisible),
        request.display_time_ns,0,submitted_ns,exclusiveEntry,encode_begin,nowNs(),1});
    }
    encode_ns_total += nowNs() - encode_begin;
    CVPixelBufferRelease(buffer);
    if(!encoded&&privateOpenVR&&(driver->systemInfo().flags&MVR_SYSTEM_SIMULATED))return MVR_ERR_INTERNAL;

    const int64_t now = nowNs();
    if (g_verbose && now - last_report_ns > 5'000'000'000) {
      const uint64_t frames = composed - last_report_frames;
      const Encoder::Stats encoded = encoder->takeStats();
      uint64_t late = 0;
      int64_t max_late = 0;
      {
        std::lock_guard<std::mutex> state(mutex);
        late = late_frames;
        late_frames = 0;
        max_late = max_late_ns;
        max_late_ns = 0;
      }
      if (last_report_ns && frames)
        logDebug("%.1f frames/s (%llu late, worst %.1f ms over slot), compose %.2f ms, encoder submit %.2f ms, "
                 "encode %.2f ms (max %.2f), %llu dropped",
                 frames / ((now - last_report_ns) / 1e9), static_cast<unsigned long long>(late), max_late / 1e6,
                 compose_ns_total / 1e6 / frames, encode_ns_total / 1e6 / frames, encoded.mean_latency_ms,
                 encoded.max_latency_ms, static_cast<unsigned long long>(encoded.dropped_total));
      if (last_report_ns && undrawn_frames)
        logDebug("undrawn: %llu frames read before their drawing landed: %llu shown after waiting (worst %.1f ms), "
                 "%llu not shown",
                 static_cast<unsigned long long>(undrawn_frames), static_cast<unsigned long long>(undrawn_waited),
                 worst_redraw_wait_ns / 1e6, static_cast<unsigned long long>(undrawn_dropped));
      undrawn_frames = undrawn_waited = undrawn_dropped = 0;
      worst_redraw_wait_ns = 0;
      if (last_report_ns && (stale_frames_dropped || stale_layers_dropped || samples_back || content_dropped ||
                             worst_image_gap > kNoteImageFrames || worst_angle_deg > kNoteAngleDeg))
        logDebug("stale: %llu frames not shown, %llu layers left out; worst image reuse %llu frames, worst drawing "
                 "jump %.0f deg; %llu frames named an older sample (worst %.0f ms back); %llu frames showed an old "
                 "view (worst %zu frames back)",
                 static_cast<unsigned long long>(stale_frames_dropped),
                 static_cast<unsigned long long>(stale_layers_dropped), static_cast<unsigned long long>(worst_image_gap),
                 worst_angle_deg, static_cast<unsigned long long>(samples_back), worst_sample_back_ns / 1e6,
                 static_cast<unsigned long long>(content_dropped), worst_content_age);
      stale_frames_dropped = stale_layers_dropped = samples_back = content_dropped = 0;
      worst_content_age = 0;
      worst_image_gap = worst_sample_back_ns = 0;
      worst_angle_deg = 0;
      stale_notes_left = 12;
      last_report_ns = now;
      last_report_frames = composed;
      compose_ns_total = 0;
      encode_ns_total = 0;
    }
    return MVR_OK;
  }

  // Separate composition from the control connection. The single pending
  // slot plus a single active job bound queued resources and latency.
  void drainAsync(Client& c) {
    std::unique_lock<std::mutex> lock(c.async_mutex);
    c.async_cv.wait(lock,[&]{return !c.active&&!c.pending;});
    if(c.held_projection){
      driver->clearProjection();c.retired=c.held_projection;c.held_projection=0;++c.retired_count;
    }
  }
  void stopAsync(Client& c) {
    drainAsync(c);
    {std::lock_guard<std::mutex> lock(c.async_mutex);c.async_stop=true;}
    c.async_cv.notify_all();
    if(c.async_worker.joinable())c.async_worker.join();
    if(c.accepted_count||c.dropped_count)
      logInfo("async layers: accepted=%llu retired=%llu dropped=%llu peak=%u error=%u",
        (unsigned long long)c.accepted_count,(unsigned long long)c.retired_count,
        (unsigned long long)c.dropped_count,c.peak_outstanding,c.async_error);
    if(c.async_trace&&*c.async_trace){
      FILE* f=std::fopen(c.async_trace,"w");
      if(f){
        std::fprintf(f,"frame,sample,target_ns,arrival_ns,admitted_ns,started_ns,finished_ns,retired_ns,retired_before,retired_after,left_chain,left_index,right_chain,right_index,outstanding,accepted,result\n");
        for(const auto& t:c.async_timings)
          std::fprintf(f,"%llu,%llu,%lld,%lld,%lld,%lld,%lld,%lld,%llu,%llu,%u,%u,%u,%u,%u,%u,%u\n",
            (unsigned long long)t.frame,(unsigned long long)t.sample,(long long)t.target,(long long)t.arrival,(long long)t.admitted,(long long)t.started,(long long)t.finished,(long long)t.retired_ns,(unsigned long long)t.retired_before,(unsigned long long)t.retired_after,t.left_chain,t.left_index,t.right_chain,t.right_index,t.outstanding,unsigned(t.accepted),t.result);
        std::fclose(f);
        logInfo("MVR_ASYNC_TRACE rows=%zu capacity=%zu",c.async_timings.size(),mvrtrace::capacity());
      }else logInfo("MVR_ASYNC_TRACE open_failed");
    }
    if(c.detach_requests)logInfo("async detach: requests=%llu detached=%llu",
      (unsigned long long)c.detach_requests,(unsigned long long)c.detached_count);
  }
  const char* eventService()const{
    const auto v=std::getenv("MVR_EVENT_BROKER_SERVICE");
    const auto flag=std::getenv("MVR_SIM_PRODUCER_EVENT");
    const auto ring=std::getenv("MVR_SIM_METAL4_RING");
    const auto metal4=std::getenv("MVR_SIM_METAL4");
    return v&&strlen(v)<128&&!strncmp(v,"com.mvr.eventbroker.",20)&&flag&&flag[0]=='1'&&ring&&ring[0]=='1'&&metal4&&metal4[0]=='1'&&
      driver->supportsDirectProjection()&&mvrEventSecret()?v:nullptr;
  }
  bool encodedAsync(const Client& c) {
    // Controlled, authenticated private renderer only; no physical driver
    // or original PICO service policy change. Reuse existing read leases.
    const char* mode=std::getenv("MVR_PRIVATE_ENCODED_ASYNC");
    return privateOpenVR&&!c.privateCompanion&&c.graphics_api==MVR_GFX_METAL&&
      c.peer_pid==uint32_t(privateApp)&&mode&&strcmp(mode,"1")==0&&
      (driver->systemInfo().flags&MVR_SYSTEM_SIMULATED)&&!driver->displaysFrames();
  }
  mvr_system_info clientSystem(const Client& c){
    auto info=driver->systemInfo();
    if(encodedAsync(c))info.flags|=MVR_SYSTEM_ASYNC_LAYER;
    if(c.graphics_api==MVR_GFX_METAL&&(info.flags&MVR_SYSTEM_ASYNC_LAYER)&&eventService())info.flags|=MVR_SYSTEM_PRODUCER_EVENT;
    return info;
  }
  void resetProducerEvent(Client& c){
    if(!c.eventNonce.empty()){
      if(!c.producerEvent)if(auto service=eventService())mvrEventCancel(service,c.eventNonce.c_str());
      logInfo("checked producer event frames=%llu",(unsigned long long)c.eventChecks);
    }
    c.producerEvent.reset();c.eventNonce.clear();c.lastEventFrame=c.eventChecks=0;
  }
  mvr_producer_event_bind_response bindProducerEvent(Client& c){
    mvr_producer_event_bind_response response{};response.result=MVR_ERR_STATE;
    const char* service=eventService();
    if(!service||!allowsAsync(c)||!c.peer_pid||!c.eventNonce.empty())return response;
    {std::lock_guard<std::mutex> lock(mutex);if(session_owner!=c.id)return response;}
    unsigned char nonce[16]{};arc4random_buf(nonce,sizeof(nonce));
    for(size_t i=0;i<sizeof(nonce);i++)std::snprintf(response.nonce+2*i,3,"%02x",nonce[i]);
    if(!mvrEventPrepare(service,response.nonce,c.peer_pid)){response.result=MVR_ERR_INTERNAL;return response;}
    c.eventNonce=response.nonce;std::snprintf(response.service,sizeof(response.service),"%s",service);
    response.result=MVR_OK;return response;
  }
  bool checkProducerEvent(Client& c,const mvr_frame_end_request& request){
    if(!request.layer_count)return request.reserved==0;
    if(c.eventNonce.empty())return request.reserved==0;
    if(request.reserved!=MVR_FRAME_PRODUCER_EVENT||!request.frame_id||request.frame_id<=c.lastEventFrame)return false;
    if(!c.producerEvent){
      auto handle=mvrEventTake(eventService(),c.eventNonce.c_str());
      auto event=handle?[device newSharedEventWithHandle:handle]:nil;
      if(!event)return false;
      c.producerEvent=std::shared_ptr<void>((__bridge_retained void*)event,[](void* p){id released=(__bridge_transfer id)p;(void)released;});
      logInfo("checked producer event imported for client %llu",(unsigned long long)c.id);
    }
    auto e=(__bridge id<MTLSharedEvent>)c.producerEvent.get();
    if(e.signaledValue<request.frame_id)return false;
    c.lastEventFrame=request.frame_id;++c.eventChecks;return true;
  }
  bool allowsAsync(const Client& c) {
    return encodedAsync(c)||(c.graphics_api==MVR_GFX_METAL&&
      (driver->systemInfo().flags&MVR_SYSTEM_ASYNC_LAYER)&&driver->displaysFrames());
  }
  mvr_async_frame_response asyncStatus(Client& c) {
    std::lock_guard<std::mutex> lock(c.async_mutex);
    return {c.async_error,0,c.retired};
  }
  mvr_async_frame_response releaseAsync(Client& c,uint64_t lease){
    if(!allowsAsync(c)||!(driver->systemInfo().flags&MVR_SYSTEM_ASYNC_DETACH))
      return {MVR_ERR_STATE,0,0};
    {std::lock_guard<std::mutex> lock(mutex);if(session_owner!=c.id)return {MVR_ERR_STATE,0,0};}
    std::unique_lock<std::mutex> lock(c.async_mutex);
    if(c.async_error!=MVR_OK)return {c.async_error,0,c.retired};
    if(!lease||lease>c.last_accepted)return {MVR_ERR_INVALID,0,c.retired};
    if(lease>c.retired){
      c.detach_through=std::max(c.detach_through,lease);
      ++c.detach_requests;
    }
    auto reply=mvr_async_frame_response{MVR_OK,0,c.retired};
    lock.unlock();c.async_cv.notify_all();return reply;
  }
  mvr_async_frame_response enqueueAsync(Client& c,mvr_frame_end_request request,std::vector<mvr_layer> layers){
    const auto arrival=nowNs();
    if(!allowsAsync(c))return {MVR_ERR_STATE,0,0};
    {std::lock_guard<std::mutex> lock(mutex);if(session_owner!=c.id)return {MVR_ERR_STATE,0,0};}
    if(!checkProducerEvent(c,request))return {MVR_ERR_INVALID,0,0};
    std::unique_lock<std::mutex> lock(c.async_mutex);
    if(c.async_error!=MVR_OK)return {c.async_error,0,c.retired};
    if(!request.frame_id||request.frame_id<=c.last_accepted)return {MVR_ERR_INVALID,0,c.retired};
    size_t timing=SIZE_MAX;
    if(c.async_trace&&*c.async_trace){
      // Fixed capacity allocated before the session ACK, no trace growth.
      if(c.async_timings.size()>=mvrtrace::capacity())return {MVR_ERR_INTERNAL,0,c.retired};
      timing=c.async_timings.size();
      Client::AsyncTiming t{};t.frame=request.frame_id;t.sample=request.sample_id;t.target=request.display_time_ns;t.arrival=arrival;
      t.retired_before=c.retired;t.outstanding=(c.active?1u:0u)+(c.pending?1u:0u);
      for(const auto& layer:layers)if(layer.type==MVR_LAYER_PROJECTION){
        t.left_chain=layer.views[0].swapchain_id;t.left_index=layer.views[0].image_index;
        t.right_chain=layer.views[1].swapchain_id;t.right_index=layer.views[1].image_index;break;
      }
      c.async_timings.push_back(t);
    }
    if(c.pending){
      ++c.dropped_count;
      if(timing!=SIZE_MAX)c.async_timings[timing].result=MVR_ERR_BUSY;
      if(encodedAsync(c))return {MVR_ERR_BUSY,0,c.retired};
      return {MVR_OK,0,c.retired};
    }
    if(!c.async_worker.joinable()){
      try {
        c.async_worker=std::thread([this,&c]{
          @autoreleasepool {
            if(const char* v=std::getenv("MVR_SIM_COMPOSE_WORKER_QOS");v&&v[0]=='1'){
              const int rc=pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE,0);
              qos_class_t qos=QOS_CLASS_UNSPECIFIED;pthread_get_qos_class_np(pthread_self(),&qos,nullptr);
              logInfo("async compose worker QoS result=%d effective=%u",rc,(unsigned)qos);
            }
            int stallMs=0;
            if(const char* v=std::getenv("MVR_SIM_ASYNC_COMPOSE_STALL_MS"))
              stallMs=std::clamp(std::atoi(v),0,150);
            uint64_t processed=0;
            std::unique_lock<std::mutex> guard(c.async_mutex);
            for(;;){
              const auto detachNeeded=[&]{return c.async_error==MVR_OK&&c.held_projection&&c.held_projection<=c.detach_through;};
              c.async_cv.wait(guard,[&]{return c.async_stop||c.pending.has_value()||detachNeeded();});
              if(c.async_stop&&!c.pending)return;
              // A queued successor naturally retires its predecessor. Only
              // copy when there is no successor that could do that for us.
              if(!c.pending&&detachNeeded()){
                const uint64_t frame=c.held_projection;c.active=true;
                guard.unlock();
                bool ok=false;
                @autoreleasepool {ok=driver->detachProjection();if(!ok)driver->clearProjection();}
                guard.lock();
                // The copy/clear has completed and all borrowed reads have
                // retired. On failure, return an error, never write access.
                c.retired=frame;c.held_projection=0;++c.retired_count;c.active=false;
                if(ok)++c.detached_count;else c.async_error=MVR_ERR_INTERNAL;
                c.async_cv.notify_all();
                continue;
              }
              auto job=std::move(*c.pending);c.pending.reset();c.active=true;
              if(job.timing!=SIZE_MAX)c.async_timings[job.timing].started=nowNs();
              guard.unlock();
              uint32_t result=MVR_OK;bool retained=false;
              const bool had_projection=c.held_projection!=0;
              @autoreleasepool {
                if(c.firstRetirementFault&&job.request.frame_id==1){
                  logInfo("MVR_FIRST_RETIRE_FAULT frame=1 ms=150");
                  std::this_thread::sleep_for(std::chrono::milliseconds(150));
                }
                if(stallMs&&++processed%120==0){
                  logInfo("async layer injected stall: frame=%llu ms=%d",(unsigned long long)job.request.frame_id,stallMs);
                  std::this_thread::sleep_for(std::chrono::milliseconds(stallMs));
                }
                result=endFrame(c,job.request,job.layers.data(),&retained);
                // Copied-layer publication replaces the raw source. On an
                // empty/rejected/stale frame, clear it as well: do not keep
                // a lease forever and deadlock the three-image swapchain.
                if(had_projection&&!retained)driver->clearProjection();
              }
              const auto finished=nowNs();
              guard.lock();
              // Direct publication replaces the previous source only after
              // all GPU reads finish. Retain the new source's lease until
              // replacement or drain. Retirement remains strictly FIFO.
              if(c.held_projection){c.retired=c.held_projection;++c.retired_count;c.held_projection=0;}
              if(retained)c.held_projection=job.request.frame_id;
              else{c.retired=job.request.frame_id;++c.retired_count;}
              if(job.timing!=SIZE_MAX){
                auto& t=c.async_timings[job.timing];t.finished=finished;t.result=result;t.retired_after=c.retired;t.retired_ns=nowNs();
              }
              c.active=false;
              if(result!=MVR_OK)c.async_error=result;
              c.async_cv.notify_all();
            }
          }
        });
      } catch(...) {
        if(timing!=SIZE_MAX)c.async_timings[timing].result=MVR_ERR_INTERNAL;
        return {MVR_ERR_INTERNAL,0,c.retired};
      }
    }
    c.last_accepted=request.frame_id;++c.accepted_count;
    if(timing!=SIZE_MAX){auto& t=c.async_timings[timing];t.accepted=true;t.admitted=nowNs();}
    c.pending=Client::AsyncJob{request,std::move(layers),timing};
    c.peak_outstanding=std::max(c.peak_outstanding,(c.active?2u:1u)+(c.held_projection?1u:0u));
    auto response=mvr_async_frame_response{MVR_OK,1,c.retired};
    if(c.waitFirstRetirement&&c.accepted_count==1){
      // Cold first real frame only. Keep both original queue slots and
      // original deadline/pacer semantics; do not encode dummy content.
      const auto begin=nowNs();
      c.async_cv.notify_all();
      const bool signaled=c.async_cv.wait_for(lock,std::chrono::milliseconds(100),[&]{
        return c.retired>=request.frame_id||c.async_error!=MVR_OK;
      });
      const bool retired=signaled&&c.retired>=request.frame_id&&c.async_error==MVR_OK;
      logInfo("MVR_FIRST_RETIRE_GATE frame=%llu retired=%llu ok=%d wait_ms=%.6f",(unsigned long long)request.frame_id,(unsigned long long)c.retired,int(retired),(nowNs()-begin)/1e6);
      if(!retired)return {c.async_error!=MVR_OK?c.async_error:MVR_ERR_BUSY,0,c.retired};
      response.retired_frame_id=c.retired;
      return response;
    }
    lock.unlock();c.async_cv.notify_one();
    return response;
  }

  // false when the connection should close
  bool dispatch(Client &client, const mvr_header &header, const std::vector<uint8_t> &payload) {
    const auto as = [&](auto &out) {
      if (payload.size() < sizeof(out))
        return false;
      std::memcpy(&out, payload.data(), sizeof(out));
      return true;
    };

    if (header.type != MVR_MSG_HELLO && !client.greeted)
      return false;

    // Companion is a same-process tracking/input role, not a renderer.
    // No swapchain creation/destruction, frame pacing, session or frame
    // ownership commands may enter through that socket.
    if(client.privateCompanion&&client.greeted){
      switch(header.type){
      case MVR_MSG_SYSTEM: case MVR_MSG_CLOCK: case MVR_MSG_TRACKING:
      case MVR_MSG_REFERENCES: case MVR_MSG_HANDS: break;
      case MVR_MSG_HAPTIC: {
        std::lock_guard<std::mutex> lock(mutex);
        if(!session_owner)return respondResult(client,header.type,MVR_ERR_STATE);
        break;
      }
      default:
        logInfo("MVR_PRIVATE_COMPANION_DENIED type=%u",header.type);
        return respondResult(client,header.type,MVR_ERR_STATE);
      }
    }

    switch (header.type) {
    case MVR_MSG_HELLO: {
      if(client.greeted)return false;
      mvr_hello_request request{};
      mvr_hello_response response{};
      response.version = MVR_PROTOCOL_VERSION;
      if (!as(request) || request.version != MVR_PROTOCOL_VERSION) {
        response.result = MVR_ERR_VERSION;
        respond(client, header.type, response);
        return false;
      }
      request.application_name[sizeof(request.application_name) - 1] = 0;
      client.name = request.application_name;
      const uint32_t expected=client.privateCompanion?MVR_GFX_NONE:MVR_GFX_METAL;
      if(payload.size()!=sizeof(request)||request.pid!=uint32_t(privateApp)||request.graphics_api!=expected){
        logInfo("MVR_PRIVATE_ROLE_REJECT expected=%u claimed=%u",expected,request.graphics_api);
        response.result=MVR_ERR_STATE;respond(client,header.type,response);return false;
      }
      logInfo("MVR_PRIVATE_ROLE role=%s kernel_pid_verified=1",client.privateCompanion?"companion":"renderer");
      client.graphics_api = request.graphics_api;client.peer_pid=uint32_t(privateApp);
      client.greeted = true;
      response.result = MVR_OK;
      response.server_time_ns = nowNs();
      response.system = clientSystem(client);
      logInfo("client %llu: '%s' (pid %u, %s)", static_cast<unsigned long long>(client.id), client.name.c_str(),
              request.pid,
              request.graphics_api == MVR_GFX_D3D11   ? "Direct3D 11"
              : request.graphics_api == MVR_GFX_D3D12 ? "Direct3D 12"
              : request.graphics_api == MVR_GFX_METAL ? "Metal"
                                                      : "no graphics");
      return respond(client, header.type, response);
    }
    case MVR_MSG_SYSTEM: {
      mvr_system_response response{};
      response.system = clientSystem(client);
      return respond(client, header.type, response);
    }
    case MVR_MSG_REFERENCES: {
      mvr_references_response response{};
      response.count = std::min<uint32_t>(driver->trackingReferences(response.references),
                                          MVR_MAX_TRACKING_REFERENCES);
      return respond(client, header.type, response);
    }
    case MVR_MSG_HANDS: {
      mvr_hands_request request{};
      if (!as(request))
        return false;
      mvr_hands_response response{};
      response.time_ns = request.time_ns > 0 ? request.time_ns : nowNs();
      driver->hands(response.time_ns, response.hands);
      response.result = MVR_OK;
      return respond(client, header.type, response);
    }
    case MVR_MSG_CLOCK: {
      mvr_clock_response response{};
      response.server_time_ns = nowNs();
      return respond(client, header.type, response);
    }
    case MVR_MSG_SESSION_BEGIN: {
      drainAsync(client);resetProducerEvent(client);
      uint32_t result = MVR_OK;
      // Staged one-renderer, private OpenVR simulator only. Initialize the
      // real, negotiated compositor pool and encoder before granting the
      // render session. No synthetic/dummy encoding, no change to pose,
      // pacer, texture leases, quality or the normal per-frame validation.
      if(privateOpenVR&&(driver->systemInfo().flags&MVR_SYSTEM_SIMULATED)&&driver->connected()&&!driver->displaysFrames()){
        const auto params=driver->videoParams();
        {
          std::lock_guard<std::mutex> lock(mutex);
          if(session_owner&&session_owner!=client.id)return respondResult(client,header.type,MVR_ERR_BUSY);
        }
        if(!params.frame_width||!params.frame_height)return respondResult(client,header.type,MVR_ERR_INTERNAL);
        // Explicitly separate blocking diagnostic readback from asynchronous
        // media sessions. Never silently downgrade the negotiated mode.
        if(encodedAsync(client)&&!options.snapshot_path.empty()){
          logInfo("MVR_ASYNC_SNAPSHOT_DENIED configured=1 before_session=1");
          return respondResult(client,header.type,MVR_ERR_STATE);
        }
        if(const auto gate=std::getenv("MVR_LOCAL_ASYNC_FIRST_SYNC")){
          const auto nv=std::getenv("MVR_LOCAL_NV12_CONVERSION");
          const auto batch=std::getenv("MVR_LOCAL_NV12_BATCHED");
          if(strcmp(gate,"1")||!encodedAsync(client)||!nv||strcmp(nv,"1")||batch||
             params.frame_width!=2944||params.frame_height!=1472||params.fps!=90||params.codec!=Codec::HEVC)
            return respondResult(client,header.type,MVR_ERR_INTERNAL);
          client.waitFirstRetirement=true;
        }
        if(const auto fault=std::getenv("MVR_LOCAL_FIRST_RETIRE_FAULT")){
          if(strcmp(fault,"1")||!client.waitFirstRetirement)
            return respondResult(client,header.type,MVR_ERR_INTERNAL);
          client.firstRetirementFault=true;
        }
        if(encodedAsync(client)){
          client.async_trace=std::getenv("MVR_LOCAL_ASYNC_TRACE");
          if(client.async_trace&&*client.async_trace)try{
            client.async_timings.reserve(mvrtrace::capacity());
            logInfo("MVR_ASYNC_TRACE_ALLOCATION capacity=%zu bytes=%zu",mvrtrace::capacity(),mvrtrace::capacity()*sizeof(Client::AsyncTiming));
          }
          catch(...){return respondResult(client,header.type,MVR_ERR_INTERNAL);}
        }
        {
          std::lock_guard<std::mutex> lock(frame_mutex);
          const auto start=nowNs();
          bool poolOK=compositor->configure(params.frame_width,params.frame_height,params.foveation);
          const auto poolDone=nowNs();
          bool encoderOK=poolOK&&encoder->configure(params);
          const auto encoderDone=nowNs();
          logInfo("MVR_PRIVATE_PRECONFIGURE pool_ok=%d encoder_ok=%d width=%u height=%u fps=%.3f pool_ms=%.6f encoder_ms=%.6f total_ms=%.6f",
            int(poolOK),int(encoderOK),params.frame_width,params.frame_height,double(params.fps),(poolDone-start)/1e6,(encoderDone-poolDone)/1e6,(encoderDone-start)/1e6);
          if(!encoderOK)return respondResult(client,header.type,MVR_ERR_INTERNAL);
          const auto warm=std::getenv("MVR_LOCAL_COMPOSITOR_WARMUP");
          if(warm&&strcmp(warm,"1")==0&&!prewarmLocalCompositor(params))
            return respondResult(client,header.type,MVR_ERR_INTERNAL);
        }
      }
      {
        std::unique_lock<std::mutex> frame(frame_mutex,std::defer_lock);if(idleEnabled)frame.lock();
        std::lock_guard<std::mutex> lock(mutex);
        if (session_owner && session_owner != client.id) {
          result = MVR_ERR_BUSY;
        } else {
          if(idleEnabled&&((catalogEnabled&&!catalogSelected)||!arbiter.begin(client.id,nowNs())))return respondResult(client,header.type,MVR_ERR_STATE);
          session_owner = client.id;
          session_seen = true;
          if(!idleEnabled)dashboard.session(true);
          last_wake_ns = last_predicted_ns = 0;
          adaptiveActive=false;adaptivePhase={};phaseReservations={};
          keyframe_wanted = true;
        }
      }
      if (result == MVR_OK) {
        client.ran_session = true;
        logInfo("client %llu: session running", static_cast<unsigned long long>(client.id));
      }
      return respondResult(client, header.type, result);
    }
    case MVR_MSG_SESSION_END: {
      drainAsync(client);resetProducerEvent(client);
      {
        std::unique_lock<std::mutex> frame(frame_mutex,std::defer_lock);if(idleEnabled)frame.lock();
        std::lock_guard<std::mutex> lock(mutex);
        if (session_owner == client.id){
          if(idleEnabled)idleTransitionEnd(client.id,false);
          else{
            if(driver->supportsDirectProjection())driver->clearProjection();
            session_owner = 0;
            dashboard.session(false);
          }
        }
      }
      logInfo("client %llu: session ended", static_cast<unsigned long long>(client.id));
      return respondResult(client, header.type, MVR_OK);
    }
    case MVR_MSG_SWAPCHAIN_CREATE: {
      drainAsync(client);
      mvr_swapchain_create_request request{};
      if (!as(request))
        return false;
      auto result=createSwapchain(client,request);
      bool sent=respondResult(client,header.type,result);
      // Fail closed on a registration failure; no queued capability
      // can become associated with a later request.
      if(result!=MVR_OK){logInfo("MVR_PRIVATE_CREATE_REJECT swapchain=%u result=%u closing=1",request.swapchain_id,result);return false;}
      return sent;
    }
    case MVR_MSG_SWAPCHAIN_DESTROY: {
      drainAsync(client);
      mvr_swapchain_destroy_request request{};
      if (!as(request))
        return false;
      {
        // a frame being composed may still hold the textures; they go when it is done
        std::lock_guard<std::mutex> lock(frame_mutex);
        auto erased=client.swapchains.erase(request.swapchain_id);
        logInfo("MVR_PRIVATE_DESTROY swapchain=%u erased=%zu",request.swapchain_id,erased);
      }
      return respondResult(client, header.type, MVR_OK);
    }
    case MVR_MSG_FRAME_WAIT:
      return respond(client, header.type, waitFrame(client));
    case MVR_MSG_TIMED_FRAME_WAIT: {
      if(!payload.empty())return false;
      mvr_timed_frame_wait_response response{};
      response.frame=waitFrame(client,&response.latest_start_ns);
      if(response.frame.result==MVR_OK){
        mvr_tracking_response sample{};
        driver->tracking(0,sample);
        response.presence_flags=sample.flags;
      }
      return respond(client,header.type,response);
    }
    case MVR_MSG_TRACKING: {
      mvr_tracking_request request{};
      if (!as(request))
        return false;
      mvr_tracking_response response{};
      driver->tracking(request.time_ns, response);
      dashboard.filter(response,request.time_ns==0&&client.privateCompanion);
      response.result = MVR_OK;
      return respond(client, header.type, response);
    }
    case MVR_MSG_PRODUCER_EVENT_BIND: {
      if(!payload.empty())return false;
      return respond(client,header.type,bindProducerEvent(client));
    }
    case MVR_MSG_ASYNC_FRAME_RELEASE: {
      mvr_async_release_request request{};
      if(!as(request))return false;
      return respond(client,header.type,releaseAsync(client,request.frame_id));
    }
    case MVR_MSG_ASYNC_FRAME_STATUS:
      if(!allowsAsync(client))return false;
      return respond(client,header.type,asyncStatus(client));
    case MVR_MSG_ASYNC_FRAME_END:
    case MVR_MSG_FRAME_END: {
      mvr_frame_end_request request{};
      if (!as(request) || request.layer_count > MVR_MAX_LAYERS ||
          payload.size() < sizeof(request) + request.layer_count * sizeof(mvr_layer))
        return false;
      std::vector<mvr_layer> layers(request.layer_count);
      if (request.layer_count)
        std::memcpy(layers.data(), payload.data() + sizeof(request), request.layer_count * sizeof(mvr_layer));
      if(header.type==MVR_MSG_ASYNC_FRAME_END)
        return respond(client,header.type,enqueueAsync(client,request,std::move(layers)));
      if(request.reserved||!client.eventNonce.empty())return respondResult(client,header.type,MVR_ERR_INVALID);
      drainAsync(client);
      return respondResult(client, header.type, endFrame(client, request, layers.data()));
    }
    case MVR_MSG_HAPTIC: {
      mvr_haptic_request request{};
      if (!as(request) || request.hand > 1 || !std::isfinite(request.duration_s) || request.duration_s<0 || request.duration_s>1 || !std::isfinite(request.frequency_hz) || request.frequency_hz<0 || request.frequency_hz>500 || !std::isfinite(request.amplitude) || request.amplitude<0 || request.amplitude>1)
        return false;
      driver->haptic(request.hand, request.duration_s, request.frequency_hz, request.amplitude);
      return respondResult(client, header.type, MVR_OK);
    }
    default:
      return false;
    }
  }

  void serve(int fd,bool companion) {
    @autoreleasepool {
      Client client;
      client.fd = fd;
      client.privateCompanion=companion;
      client.id = next_client++;
      std::vector<uint8_t> payload;
      for (;;) {
        mvr_header header{};
        if (!readFull(fd, &header, sizeof(header)))
          break;
        if (header.magic != MVR_MAGIC || header.size > MVR_MAX_PAYLOAD)
          break;
        payload.resize(header.size);
        if (header.size && !readFull(fd, payload.data(), header.size))
          break;
        @autoreleasepool {
          if (!dispatch(client, header, payload))
            break;
        }
      }

      stopAsync(client);resetProducerEvent(client);
      {
        std::lock_guard<std::mutex> lock(frame_mutex);
        const auto before=client.swapchains.size();
        logInfo("MVR_PRIVATE_DISCONNECT imports_remaining=%zu",before);
        client.swapchains.clear();
        logInfo("MVR_PRIVATE_CLEAR released_swapchains=%zu remaining=%zu",before,client.swapchains.size());
      }
      if (client.greeted)
        logInfo("client %llu: disconnected", static_cast<unsigned long long>(client.id));
      // Only announce shutdown after this connection and its worker
      // have finished using all server state.
      {
        std::unique_lock<std::mutex> frame(frame_mutex,std::defer_lock);if(idleEnabled)frame.lock();
        std::lock_guard<std::mutex> lock(mutex);
        if(idleEnabled){
          // Loss of either application role revokes the entire app grant.
          // Normal session end already released the grant. Keep only the
          // bounded daemon-owned return scene, never a second app owner.
          if(session_owner)idleTransitionEnd(session_owner,true);
          else if(!arbiter.finished){idleFatal=true;requestStopLocked();}
        }else{
          if (session_owner == client.id){
            if(driver->supportsDirectProjection())driver->clearProjection();
            session_owner = 0;
            dashboard.session(false);
          }
          requestStopLocked();
        }
        ::close(fd);
        open_fds.erase(fd);
        clients_cv.notify_all();
      }
    }
  }

  void requestStopLocked() { stopping = true; }
};

Server::Server(std::unique_ptr<Driver> driver, const ServerOptions &options) : impl_(new Impl) {
  impl_->driver = std::move(driver);
  impl_->options = options;
}

Server::~Server() {
  if (impl_->listen_fd >= 0)
    ::close(impl_->listen_fd);
  mvrprivate::closeReceive(impl_->privateMailbox);
  if(!impl_->privatePath.empty())::unlink(impl_->privatePath.c_str());
  impl_->dashboard.stop();
  impl_->saveIdle();
  impl_->saveComposeTrace();
  impl_->savePacerTrace();
  if (impl_->encoder)
    impl_->encoder->flush();
  impl_->encoder.reset();
  if (impl_->driver)
    impl_->driver->stop();
}

bool Server::start() {
  Impl &s = *impl_;
  s.device = MTLCreateSystemDefaultDevice();
  if (!s.device) {
    logInfo("no Metal device");
    return false;
  }
  s.compositor = std::make_unique<Compositor>(s.device);
  const char* requested=std::getenv("MVR_LIVE_FRAMES");
  const size_t traceCapacity=requested?size_t(std::clamp(std::atoi(requested)+4096,8192,100000)):8192;
  try {
    if(s.compose_trace&&*s.compose_trace)s.compose_timings.reserve(traceCapacity);
    if(s.pacer_trace&&*s.pacer_trace)s.pace_rows.reserve(traceCapacity);
    logInfo("MVR_SERVER_TRACE_ALLOCATION compose_bytes=%zu pacer_bytes=%zu",
       s.compose_timings.capacity()*sizeof(Impl::ComposeTiming),s.pace_rows.capacity()*sizeof(Impl::PaceRow));
    Impl *impl = impl_.get();
    s.encoder = std::make_unique<Encoder>([impl](EncodedFrame &&frame) { impl->onEncoded(std::move(frame)); });
  } catch(...) {logInfo("MVR_TRACE_ALLOCATION_FAILED");return false;}
  s.encoder->setSoftware(s.options.software_encoder);

  if (!s.driver->start()) {
    logInfo("driver '%s' did not start", s.driver->name());
    return false;
  }

  const char* path=mvrprivate::socketPath();
  if(!path||!mvrprivate::startServer(s.privateMailbox,s.privateApp))return false;
  const char* mode=std::getenv("MVR_PRIVATE_OPENVR_SCENE");
  s.privateOpenVR=mode&&strcmp(mode,"1")==0;
  if(mvrdb::enabled()&&(!s.privateOpenVR||!(s.driver->systemInfo().flags&MVR_SYSTEM_SIMULATED)||s.driver->displaysFrames()||
      s.driver->systemInfo().headset!=MVR_HEADSET_VALVE_INDEX||s.driver->systemInfo().refresh_hz!=90||
      getenv("MVR_PRIVATE_ENCODED_ASYNC")||getenv("MVR_OPENVR_SHARED_SNAPSHOT")||s.options.snapshot_path.empty()))return false;
  if(!s.dashboard.setup(s.device))return false;
  if(const auto idle=getenv("MVR_LOCAL_IDLE_ENVIRONMENT")){
    auto params=s.driver->videoParams();
    if(strcmp(idle,"1")||!s.dashboard.enabled()||!s.privateOpenVR||!s.options.exit_after_session||
       s.options.software_encoder||params.frame_width!=2944||params.frame_height!=1472||params.codec!=Codec::HEVC||params.fps!=90||
       params.foveation.enabled||getenv("MVR_PRIVATE_ENCODED_ASYNC")||getenv("MVR_OPENVR_SHARED_SNAPSHOT")||getenv("MVR_LOCAL_NV12_BATCHED")||
       !getenv("MVR_LOCAL_NV12_CONVERSION")||strcmp(getenv("MVR_LOCAL_NV12_CONVERSION"),"1")||
       mvrdb::parse(getenv("MVR_PRIVATE_TEST_FRAMES"),24,480)<0)return false;
    s.idleRows.reserve(2400);
    if(!s.idleRenderer.setup(s.device)||!s.compositor->configure(params.frame_width,params.frame_height,params.foveation)||!s.encoder->configure(params))return false;
    s.idleEnabled=true;s.dashboard.session(true);
  }
  if(auto cat=getenv("MVR_LOCAL_CATALOG")){
    if(strcmp(cat,"1")||!s.idleEnabled)return false;s.catalogEnabled=true;
  }
  s.listen_fd=::socket(AF_UNIX,SOCK_STREAM,0);
  if(s.listen_fd<0)return false;
  sockaddr_un address{};address.sun_family=AF_UNIX;address.sun_len=sizeof(address);
  std::memcpy(address.sun_path,path,strlen(path)+1);
  if(::bind(s.listen_fd,reinterpret_cast<sockaddr*>(&address),sizeof(address))!=0)return false;
  s.privatePath=path;
  if(::listen(s.listen_fd,4)!=0)return false;
  logInfo("MVR_PRIVATE_LISTEN version=1 private_only=1 roles=%u",s.privateOpenVR?2u:1u);
  return true;
}

void Server::run() {
  Impl &s = *impl_;
  std::thread idle;if(s.idleEnabled)idle=std::thread([&s]{s.idleLoop();});
  while (!s.stopping) {
    // accept is not woken by another thread, so the stop flag is polled
    pollfd waiting{s.listen_fd, POLLIN, 0};
    int ready = ::poll(&waiting, 1, 200);
    if (ready < 0 && errno != EINTR)
      break;
    if (ready <= 0)
      continue;
    int fd = ::accept(s.listen_fd, nullptr, nullptr);
    if (fd < 0) {
      if (errno == EINTR)
        continue;
      break;
    }
    int one = 1;
    if(!mvrprivate::peerIdentity(fd,s.privateApp)){logInfo("MVR_PRIVATE_CONTROL_REJECT kernel_peer_mismatch=1");::close(fd);continue;}
    const unsigned limit=s.privateOpenVR?2:1;
    if(s.privateConnections>=limit){logInfo("MVR_PRIVATE_EXTRA_CONNECTION_REJECT 1");::close(fd);continue;}
    // The first role in scene mode is the existing companion bootstrap.
    // Never allocate the renderer's capability consumer to that role.
    const bool companion=s.privateOpenVR&&s.privateConnections==0;
    ++s.privateConnections;
    ::setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
    {
      std::lock_guard<std::mutex> lock(s.mutex);
      s.open_fds.insert(fd);
    }
    Impl *impl = impl_.get();
    std::thread([impl, fd, companion] { impl->serve(fd,companion); }).detach();
  }
  s.stopping=true;if(idle.joinable())idle.join();
  // connections still open end here; their threads see the close and leave
  {
    std::unique_lock<std::mutex> lock(s.mutex);
    for(int fd:s.open_fds)::shutdown(fd,SHUT_RDWR);
    s.clients_cv.wait(lock,[&]{return s.open_fds.empty();});
  }
  if (s.encoder)
    s.encoder->flush();
}

void Server::requestStop() { impl_->requestStopLocked(); }

} // namespace metalvr
