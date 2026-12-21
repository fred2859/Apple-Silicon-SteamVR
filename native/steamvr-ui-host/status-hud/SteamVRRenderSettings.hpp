#pragma once
// Native project-local manual render resolution binding. Valve's reference
// percentage is an area ratio, not a linear axis multiplier.
// Read at client connection, not in the frame loop. This is independent of
// compositor output resolution, display timing, pose prediction and physics.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

struct SteamVRRenderProfile {
    enum State : uint32_t { Default=0, Valid=1, Invalid=2 };
    uint32_t state=Default;
    uint32_t manual=0;
    uint32_t percent=100;
    uint64_t revision=0;
    uint64_t device=0,inode=0;
};
inline SteamVRRenderProfile readSteamVRRenderProfile(const char* path) {
    if(!path || !*path)return {};
    auto invalid=[](){SteamVRRenderProfile p;p.state=SteamVRRenderProfile::Invalid;return p;};
    int fd=open(path,O_RDONLY|O_NONBLOCK|O_NOFOLLOW|O_CLOEXEC);
    if(fd<0)return invalid();
    struct stat st{};
    if(fstat(fd,&st)||!S_ISREG(st.st_mode)||st.st_uid!=getuid()||(st.st_mode&077)!=0||st.st_size<=0||st.st_size>80){
        close(fd);return invalid();
    }
    char buf[81]{};
    ssize_t n=read(fd,buf,80);
    close(fd);
    if(n!=st.st_size||n<=0||n>=80||memchr(buf,0,size_t(n)))return invalid();
    unsigned long long revision=0;
    unsigned manual=0,percent=0;
    int consumed=0;
    if(sscanf(buf,"MVR_VIDEO_V1 %llu %u %u%n",&revision,&manual,&percent,&consumed)!=3||
       consumed!=n-1||buf[n-1]!='\n'||revision==0||manual>1||percent<20||percent>500)return invalid();
    char canonical[81]{};
    int len=snprintf(canonical,sizeof(canonical),"MVR_VIDEO_V1 %llu %u %u\n",revision,manual,percent);
    if(len!=n||memcmp(buf,canonical,size_t(n)))return invalid();
    SteamVRRenderProfile p;p.state=SteamVRRenderProfile::Valid;p.manual=manual;p.percent=percent;p.revision=revision;p.device=uint64_t(st.st_dev);p.inode=uint64_t(st.st_ino);return p;
}
struct SteamVREyeSize {uint32_t width,height;};
inline SteamVREyeSize steamVRRecommendedSize(uint32_t w,uint32_t h,const SteamVRRenderProfile& p) {
    if(p.state!=SteamVRRenderProfile::Valid||!p.manual||!w||!h)return {w,h};
    // Exact pinned desktop ComputeResolution / PadResolution formula,
    // fixed default maximum 8192 and default pixel alignment 4.
    const double scale=std::sqrt(double(p.percent)/100.0);
    double x=std::max(512.0,std::floor(w*scale+.5)),y=std::max(512.0,std::floor(h*scale+.5));
    constexpr double cap=8192;
    if(std::max(x,y)>cap) {
        if(x>y){y=cap*y/x;x=cap;}else{x=cap*x/y;y=cap;}
    }
    return {uint32_t(std::trunc(x/4)*4),uint32_t(std::trunc(y/4)*4)};
}
