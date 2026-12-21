// MonkeMotion virtual device ABI v1. Local little-endian IEEE-754, Apple arm64.
// Right-handed stage metres, +Y up, -Z forward. Quaternions xyzw, velocities m/s and rad/s.
// These are virtual device reports. No runtime types, extrapolation or sensor calibration live here.
#pragma once
#include <cmath>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <type_traits>

namespace mm {
constexpr uint32_t Magic = 0x31564d4d;
constexpr int64_t MaxAgeNs = 200000000;
struct Header { uint32_t magic=Magic, version=1; };
struct Vec { float x=0,y=0,z=0; };
struct Pose { float x=0,y=0,z=0,w=1; Vec position{}; };
struct Fov { float left=-.78f,right=.78f,up=.78f,down=-.78f; };
struct Config {
    Header header{};
    char name[64]="MonkeMotion Virtual Index";
    char headset[20]="index", controllers[20]="index";
    uint32_t width=960,height=960,handJoints=0;
    float hz=90,ipd=.064f;
    Fov fov[2]{};
};
struct Controller {
    uint32_t connected=0,tracked=0,buttons=0,touches=0,hasCurls=0;
    Pose grip{},aim{};
    Vec linear{},angular{};
    float trigger=0,squeeze=0,stick[2]{},pad[2]{},padForce=0,gripForce=0,curls[4]{};
};
struct Joint { Pose pose{}; float radius=0; };
struct Hand { uint32_t tracked=0; Joint joints[26]{}; };
struct Frame {
    Header header{};
    uint64_t sequence=0;
    int64_t sampledNs=0; // CLOCK_UPTIME_RAW on this Mac, including time spent queued
    uint32_t headTracked=0,presenting=0;
    Pose head{};
    Vec linear{},angular{};
    Controller controllers[2]{};
    Hand hands[2]{};
};
static_assert(sizeof(Config)==164 && sizeof(Frame)==2056, "Update the wire version for layout changes");
static_assert(std::is_trivially_copyable_v<Config> && std::is_trivially_copyable_v<Frame>);
inline bool valid(Header h) { return h.magic==Magic && h.version==1; }
inline bool range(float x,float low,float high) {return x>=low && x<=high;}
inline bool valid(Vec v) {return std::isfinite(v.x)&&std::isfinite(v.y)&&std::isfinite(v.z);}
inline bool valid(Pose p) {return valid(p.position) && range(p.x*p.x+p.y*p.y+p.z*p.z+p.w*p.w,.999f,1.001f);}
inline bool valid(Fov f) {return range(f.left,-1.56f,-.01f)&&range(f.right,.01f,1.56f)&&range(f.up,.01f,1.56f)&&range(f.down,-1.56f,-.01f);}
inline bool text(const char* s,size_t n) {
    if (!s[0] || !std::memchr(s,0,n)) return false;
    for (;*s;++s) if (static_cast<unsigned char>(*s)<32) return false;
    return true;
}
inline bool valid(const Config& c) {
    return valid(c.header)&&text(c.name,sizeof c.name)&&text(c.headset,sizeof c.headset)&&text(c.controllers,sizeof c.controllers)
        && c.width>=256 && c.width<=4096 && c.height>=256 && c.height<=4096 && c.handJoints<=1
        && range(c.hz,30,240)&&range(c.ipd,.04f,.085f)&&valid(c.fov[0])&&valid(c.fov[1]);
}
inline bool valid(const Controller& c) {
    if(c.connected>1 || c.tracked>c.connected || c.hasCurls>c.connected || ((c.buttons|c.touches)>>17)) return false;
    if(!valid(c.grip)||!valid(c.aim)||!valid(c.linear)||!valid(c.angular)) return false;
    for(float v:{c.trigger,c.squeeze,c.padForce,c.gripForce}) if(!range(v,0,1)) return false;
    for(float v:{c.stick[0],c.stick[1],c.pad[0],c.pad[1]}) if(!range(v,-1,1)) return false;
    for(float v:c.curls) if(!range(v,0,1)) return false;
    return true;
}
inline bool valid(const Frame& f,const Config& c) {
    if(!valid(f.header)||!f.sequence||f.sampledNs<=0||f.headTracked>1||f.presenting>1||
        !valid(f.head)||!valid(f.linear)||!valid(f.angular)) return false;
    for(const auto& controller:f.controllers) if(!valid(controller)) return false;
    for(const auto& h:f.hands) {
        if(h.tracked>c.handJoints) return false;
        if(h.tracked) for(const auto& j:h.joints) if(!valid(j.pose)||!range(j.radius,0,.1f)) return false;
    }
    return true;
}
}
