// MetalVR Driver adapter. Only the selected virtual driver reads the inherited local socket.
#include "driver.h"
#include "common.h"
#include "headsets.h"
#include "metalvr_math.h"
#include "monkemotion_virtual_device.hpp"
#include <algorithm>
#include <cerrno>
#include <mutex>
#include <sys/socket.h>
#include <unistd.h>
#include <dispatch/dispatch.h>

namespace metalvr {
namespace {
mvr_pose pose(const mm::Pose& p){return {{p.x,p.y,p.z,p.w},{p.position.x,p.position.y,p.position.z}};}
mvr_vec3 vec(mm::Vec v){return {v.x,v.y,v.z};}
uint32_t controllerKind(const char* s) {
    const char* keys[]={"","touch","touch-plus","index","vive-wand","steam-frame","ps-sense"};
    static_assert(sizeof(keys)/sizeof(*keys)==MVR_CONTROLLERS_COUNT);
    for(uint32_t i=1;i<MVR_CONTROLLERS_COUNT;++i) if(!std::strcmp(keys[i],s)) return i;
    return MVR_CONTROLLERS_UNKNOWN;
}
template<class T> ssize_t receive(T& value) {
    // recvmsg reports MSG_TRUNC on an oversized datagram even on Darwin.
    iovec part{&value,sizeof(T)};
    msghdr msg{};msg.msg_iov=&part;msg.msg_iovlen=1;
    ssize_t size=recvmsg(STDIN_FILENO,&msg,MSG_DONTWAIT);
    return size>=0 && (msg.msg_flags&MSG_TRUNC) ? 0 : size;
}
class Companion final:public Driver {
    mm::Config config{};
    mm::Frame current{};
    std::mutex mutex;
    uint64_t revision=1;
    bool online=false;
    dispatch_source_t ownerExit=nullptr;
    mvr_system_info system{};
    bool refresh() {
        for(int i=0;i<64;++i) {
            mm::Frame next{};
            auto n=receive(next);
            if(n<0) break;
            if(n!=sizeof(next)||!mm::valid(next,config)||next.sequence<=current.sequence||
                next.sampledNs<current.sampledNs||next.sampledNs>nowNs()) continue;
            current=next;
        }
        const auto age=nowNs()-current.sampledNs;
        bool fresh=current.sequence && age>=0 && age<=mm::MaxAgeNs;
        if(fresh!=online) {online=fresh;++revision;}
        return online;
    }
public:
    const char* name() const override {return "monkemotion";}
    bool start() override {
        int type=0;socklen_t length=sizeof(type);
        if(getsockopt(0,SOL_SOCKET,SO_TYPE,&type,&length)!=0||type!=SOCK_DGRAM||
            receive(config)!=sizeof(config)||!mm::valid(config)) {
            logInfo("monkemotion: start from Hub with its virtual device configuration");return false;
        }
        system.headset=headsetFromKey(config.headset);system.controllers=controllerKind(config.controllers);
        if(system.headset==MVR_HEADSET_UNKNOWN||system.controllers==MVR_CONTROLLERS_UNKNOWN) return false;
        system.flags=MVR_SYSTEM_SIMULATED|(config.handJoints?MVR_SYSTEM_HAND_TRACKING:0);
        std::snprintf(system.system_name,sizeof(system.system_name),"%s",config.name);
        system.eye_width=config.width;system.eye_height=config.height;system.refresh_hz=config.hz;
        system.refresh_rates[0]=config.hz;system.refresh_rate_count=1;system.ipd=config.ipd;
        for(int i=0;i<2;++i) {
            const auto& v=config.fov[i];system.fov[i]={v.left,v.right,v.up,v.down};
        }
        const pid_t parent=getppid();
        if(parent<=1) return false;
        ownerExit=dispatch_source_create(DISPATCH_SOURCE_TYPE_PROC,parent,DISPATCH_PROC_EXIT,dispatch_get_global_queue(QOS_CLASS_UTILITY,0));
        if(!ownerExit) return false;
        dispatch_source_set_event_handler_f(ownerExit,[](void*){kill(getpid(),SIGTERM);});
        dispatch_resume(ownerExit);
        return getppid()==parent;
    }
    void stop() override {
        if(ownerExit){dispatch_source_cancel(ownerExit);dispatch_release(ownerExit);ownerExit=nullptr;}
    }
    ~Companion() override {stop();}
    bool connected() override {std::lock_guard lock(mutex);return refresh();}
    mvr_system_info systemInfo() override {
        std::lock_guard lock(mutex);auto copy=system;
        if(refresh()) copy.flags|=MVR_SYSTEM_HMD_CONNECTED;
        return copy;
    }
    uint64_t generation() override {std::lock_guard lock(mutex);refresh();return revision;}
    void tracking(int64_t,mvr_tracking_response& out) override {
        std::lock_guard lock(mutex);out={};
        if(!refresh()) return;
        out.flags=MVR_TRACKING_HMD_CONNECTED|(current.headTracked?MVR_TRACKING_HEAD_VALID:0)|
            (current.presenting?MVR_TRACKING_PRESENTING:0);
        out.sample_id=current.sequence;out.time_ns=current.sampledNs;
        if(current.headTracked) {
            out.head=pose(current.head);out.head_linear_velocity=vec(current.linear);out.head_angular_velocity=vec(current.angular);
            for(int i=0;i<2;++i) {
                out.views[i].pose=poseMul(out.head,{quatIdentity(),{(i? .5f:-.5f)*config.ipd,0,0}});
                out.views[i].fov=system.fov[i];
            }
        }
        for(int i=0;i<2;++i) {
            auto& d=out.controllers[i];const auto& s=current.controllers[i];
            if(!s.connected) continue;
            d.flags=MVR_CONTROLLER_CONNECTED|(s.tracked?MVR_CONTROLLER_POSE_VALID:0)|(s.hasCurls?MVR_CONTROLLER_FINGERS_VALID:0);
            if(s.tracked){d.grip=pose(s.grip);d.aim=pose(s.aim);d.linear_velocity=vec(s.linear);d.angular_velocity=vec(s.angular);}
            d.buttons=s.buttons;d.touches=s.touches;d.trigger=s.trigger;d.squeeze=s.squeeze;
            d.thumbstick_x=s.stick[0];d.thumbstick_y=s.stick[1];d.trackpad_x=s.pad[0];d.trackpad_y=s.pad[1];
            d.trackpad_force=s.padForce;d.squeeze_force=s.gripForce;
            if(s.hasCurls) std::copy_n(s.curls,4,d.fingers);
        }
    }
    void hands(int64_t,mvr_hand hands[2]) override {
        std::lock_guard lock(mutex);hands[0]={};hands[1]={};
        if(!refresh()) return;
        for(int h=0;h<2;++h) if(current.hands[h].tracked) {
            hands[h].flags=MVR_HAND_TRACKED;
            for(unsigned j=0;j<MVR_HAND_JOINTS;++j) {
                hands[h].joints[j]=pose(current.hands[h].joints[j].pose);
                hands[h].radii[j]=current.hands[h].joints[j].radius;
            }
        }
    }
    VideoParams videoParams() override {
        VideoParams p;p.frame_width=config.width*2;p.frame_height=config.height;p.fps=config.hz;return p;
    }
    // Diagnostic render target: let the existing server compose/snapshot, with no encoder or physical scan-out.
    bool displaysFrames() const override {return true;}
    bool consumeKeyframeRequest() override {return false;}
    void sendVideoConfig(Codec,const uint8_t*,size_t) override {}
    void sendFrame(const FrameInfo&,const uint8_t*,size_t) override {}
    void haptic(uint32_t,float,float,float) override {}
};
}
std::unique_ptr<Driver> makeMonkeMotionDriver(){return std::make_unique<Companion>();}
}
