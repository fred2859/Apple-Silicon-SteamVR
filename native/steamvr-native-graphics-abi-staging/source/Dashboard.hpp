#pragma once
#include "DashboardWire.hpp"
#include "CatalogSelection.hpp"
#include "DashboardFocus.hpp"
#include "compositor.h"
#import <CoreGraphics/CoreGraphics.h>
#import <CoreText/CoreText.h>
#include <atomic>
#include <array>
#include <chrono>
#include <mutex>
#include <poll.h>
#include <thread>
#include <vector>
namespace mvrdb {
struct FrameRow {
 uint64_t frame=0,sample=0,revision=0,downs=0,ups=0,clicks=0,cancels=0;
 int64_t time=0;float raw=0,u=-1,v=-1;
 uint32_t rawButton=0,shown=0,armed=0,captured=0,quarantine=0,hover=0,variant=0;
};
struct InputRow {
 uint64_t sample=0,revision=0;int64_t time=0;float raw=0,returned=0;
 uint32_t rawButton=0,returnedButton=0,rawTouch=0,returnedTouch=0,leftButton=0,gate=0,otherUnchanged=0,session=0;
};
class Dashboard {
 std::mutex mutex_;
 Focus focus_;
 uint64_t epoch_=0,frames_=0,shown_=0,filtered_=0;
 int fd_=-1;std::atomic<bool> stop_{false};bool live_=false,enabled_=false;
 std::thread control_;
 id<MTLTexture> textures_[4]{nil,nil,nil,nil};
 bool catalog_=false,catalogConsumed_=false;
 mvrcat::Selection candidate_{};
 std::vector<FrameRow> rows_;
 std::vector<InputRow> inputs_;
 bool overflow_=false,savedVisible_=false,savedHidden_=false;
 const char* trace_=nullptr;
 using Clock=std::chrono::steady_clock;
 static bool transfer(int fd,void* data,size_t size,bool write,Clock::time_point deadline,const std::atomic<bool>& stop){
  auto p=static_cast<uint8_t*>(data);size_t off=0;
  while(off<size&&!stop.load()){
   auto remaining=deadline-Clock::now();if(remaining<=Clock::duration::zero())return false;
   int ms=int(std::min<int64_t>(100,std::chrono::duration_cast<std::chrono::milliseconds>(remaining).count()+1));
   pollfd wait{fd,short(write?POLLOUT:POLLIN),0};int r=poll(&wait,1,ms);
   if(r<0&&errno==EINTR)continue;if(r<0||wait.revents&POLLNVAL)return false;if(!r)continue;
   auto n=write?::send(fd,p+off,size-off,MSG_DONTWAIT) : ::recv(fd,p+off,size-off,MSG_DONTWAIT);
   if(n<0&&(errno==EINTR||errno==EAGAIN||errno==EWOULDBLOCK))continue;
   if(n<=0)return false;off+=size_t(n);
  }
  return off==size;
 }
 static void text(CGContextRef c,CFStringRef text,float x,float y,float size,bool strong){
  auto font=CTFontCreateWithName(strong?CFSTR("Helvetica-Bold"):CFSTR("Helvetica"),size,nullptr);
  const void* keys[]={kCTFontAttributeName,kCTForegroundColorFromContextAttributeName};
  const void* vals[]={font,kCFBooleanTrue};auto attrs=CFDictionaryCreate(nullptr,keys,vals,2,&kCFTypeDictionaryKeyCallBacks,&kCFTypeDictionaryValueCallBacks);
  auto str=CFAttributedStringCreate(nullptr,text,attrs);auto line=CTLineCreateWithAttributedString(str);
  CGContextSetRGBFillColor(c,.94,.97,1,1);CGContextSetTextPosition(c,x,y);CTLineDraw(line,c);
  CFRelease(line);CFRelease(str);CFRelease(attrs);CFRelease(font);
 }
 static id<MTLTexture> texture(id<MTLDevice> dev,unsigned mode,bool catalog){
  constexpr unsigned w=640,h=320;std::vector<uint8_t> bytes(w*h*4);
  auto cs=CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
  auto c=CGBitmapContextCreate(bytes.data(),w,h,8,w*4,cs,kCGImageAlphaPremultipliedLast|kCGBitmapByteOrder32Big);CGColorSpaceRelease(cs);if(!c)return nil;
  CGContextSetRGBFillColor(c,.035,.055,.105,1);CGContextFillRect(c,CGRectMake(0,0,w,h));
  CGContextSetRGBFillColor(c,.12,.24,.44,1);CGContextFillRect(c,CGRectMake(0,h-12,w,12));
  text(c,catalog?CFSTR("VR library"):CFSTR("MetalVR Dashboard"),32,254,33,true);
  text(c,catalog?CFSTR("Gorilla Tag: unavailable"):CFSTR("Native runtime-owned diagnostic"),32,214,20,false);
  text(c,catalog?CFSTR("Authorized native build required"):CFSTR("Right trigger focus  |  Simulator"),32,184,19,false);
  if(mode==3)CGContextSetRGBFillColor(c,.10,.14,.20,1);
  else if(mode==2)CGContextSetRGBFillColor(c,.09,.56,.30,1);
  else if(mode==1)CGContextSetRGBFillColor(c,.13,.39,.68,1);
  else CGContextSetRGBFillColor(c,.12,.20,.34,1);
  CGContextFillRect(c,CGRectMake(w*.055,h*.08,w*.89,h*.46));
  text(c,catalog?(mode==3?CFSTR("Session finished"):mode==2?CFSTR("Launch selected"):CFSTR("Launch native diagnostic")):(mode==2?CFSTR("Confirmed"):CFSTR("Confirm diagnostic")),58,99,27,true);
  text(c,catalog?CFSTR("Owned simulator test only"):CFSTR("No game settings are changed"),58,55,18,false);
  CGContextRelease(c);
  auto desc=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm width:w height:h mipmapped:NO];
  desc.usage=MTLTextureUsageShaderRead;desc.storageMode=MTLStorageModeShared;
  auto t=[dev newTextureWithDescriptor:desc];if(!t)return nil;
  [t replaceRegion:MTLRegionMake2D(0,0,w,h) mipmapLevel:0 withBytes:bytes.data() bytesPerRow:w*4];
  return t;
 }
 Receipt receipt(uint64_t seq,Status status)const{
  return {MAGIC,VERSION,uint32_t(status),sizeof(Receipt),seq,epoch_,focus_.revision,
   uint32_t(focus_.visible),uint32_t(focus_.armed),uint32_t(focus_.captured),uint32_t(focus_.quarantined),uint32_t(focus_.session),uint32_t(live_),
   frames_,shown_,focus_.downs,focus_.ups,focus_.clicks,focus_.cancels,filtered_,focus_.invalid};
 }
 void loop(){
  @autoreleasepool {
   uint64_t seq=1;
   // Poll idle without expiring a healthy inactive control peer. Once the
   // first byte is ready, the fixed bounded message has a one-second deadline.
   while(!stop_&&seq<=2048){
    pollfd p{fd_,POLLIN,0};int n=poll(&p,1,100);
    if(n<0&&errno==EINTR)continue;if(n<0||p.revents&POLLNVAL)break;if(!n)continue;
    Command q{};
    if(!transfer(fd_,&q,sizeof(q),false,Clock::now()+std::chrono::seconds(1),stop_))break;
    if(q.magic!=MAGIC||q.version!=VERSION||q.reserved||q.seq!=seq)break;
    Receipt r{};
    {
     std::lock_guard<std::mutex> lock(mutex_);Status s=OK;
     if(q.op==Read){if(q.epoch&&q.epoch!=epoch_)s=Stale;}
     else if(q.op!=Show&&q.op!=Hide)s=Denied;
     else if(q.epoch!=epoch_||q.revision!=focus_.revision)s=Stale;
     else if(!focus_.setVisible(q.op==Show))s=Unchanged;
     r=receipt(seq,s);
    }
    if(!transfer(fd_,&r,sizeof(r),true,Clock::now()+std::chrono::seconds(1),stop_))break;
    ++seq;
   }
   {
    std::lock_guard<std::mutex> lock(mutex_);live_=false;focus_.setVisible(false);
   }
   shutdown(fd_,SHUT_RDWR);
  }
 }
public:
 ~Dashboard(){stop();}
 bool setup(id<MTLDevice> dev){
  if(!mvrdb::enabled())return !getenv("MVR_LOCAL_DASHBOARD")&&!getenv("MVR_LOCAL_DASHBOARD_FD")&&!getenv("MVR_LOCAL_DASHBOARD_PEER")&&!getenv("MVR_LOCAL_DASHBOARD_TRACE");
  int fd=int(parse(getenv("MVR_LOCAL_DASHBOARD_FD"),3,1023));pid_t pid=pid_t(parse(getenv("MVR_LOCAL_DASHBOARD_PEER"),2,INT32_MAX-1));
  trace_=getenv("MVR_LOCAL_DASHBOARD_TRACE");
  if(!validFD(fd,pid)||!trace_||trace_[0]!='/')return false;
  int one=1;if(setsockopt(fd,SOL_SOCKET,SO_NOSIGPIPE,&one,sizeof(one))||fcntl(fd,F_SETFD,FD_CLOEXEC))return false;
  const char* cat=getenv("MVR_LOCAL_CATALOG");
  if(cat&&strcmp(cat,"1"))return false;
  catalog_=cat!=nullptr;
  for(unsigned i=0;i<(catalog_?4u:3u);i++){textures_[i]=texture(dev,i,catalog_);if(!textures_[i]||textures_[i].iosurface)return false;}
  rows_.reserve(getenv("MVR_LOCAL_IDLE_ENVIRONMENT")?2400:1400);inputs_.reserve(2000);
  arc4random_buf(&epoch_,sizeof(epoch_));if(!epoch_)epoch_=1;
  fd_=fd;enabled_=live_=true;control_=std::thread(&Dashboard::loop,this);return true;
 }
 bool enabled()const{return enabled_;}
 void session(bool x){if(!enabled_)return;std::lock_guard<std::mutex> l(mutex_);focus_.setSession(x);}
 void sceneBoundary(bool hide){
  if(!enabled_)return;
  std::lock_guard<std::mutex> l(mutex_);
  focus_.cancel();focus_.armed=false;focus_.held=false;focus_.hover=false;focus_.confirmed=false;focus_.quarantined=true;
  if(hide)focus_.setVisible(false);else ++focus_.revision;
 }
 bool catalogLive(){std::lock_guard<std::mutex> l(mutex_);return catalog_&&live_;}
 bool acceptCatalog(uint64_t serial,uint64_t sample,mvrcat::Selection& receipt){
  std::lock_guard<std::mutex> l(mutex_);
  if(!catalog_||catalogConsumed_||!live_||!focus_.visible||!focus_.session||candidate_.frame!=serial||candidate_.sample!=sample||candidate_.revision!=focus_.revision||!mvrcat::selectionOK(candidate_))return false;
  receipt=candidate_;candidate_={};catalogConsumed_=true;focus_.setVisible(false);return true;
 }
 bool frame(uint64_t frame,const mvr_tracking_response& r,metalvr::ComposeFrame& f,bool allow=true,bool launchEligible=false){
  if(!enabled_)return false;
  std::lock_guard<std::mutex> l(mutex_);
  if(!allow)focus_.setVisible(false);
  const auto priorClicks=focus_.clicks;
  if(!catalog_||!catalogConsumed_||!focus_.visible)focus_.sample(r);
  ++frames_;
  const bool show=allow&&focus_.visible&&focus_.session&&validPose(f.head_pose)&&
   (r.flags&MVR_TRACKING_HEAD_VALID)&&validPose(r.head);
  unsigned variant=catalog_&&catalogConsumed_?3:focus_.confirmed?2:focus_.hover?1:0;
  if(catalog_){
   candidate_={};
   if(show&&launchEligible&&!catalogConsumed_&&focus_.clicks==priorClicks+1&&focus_.clicks==1)
    candidate_={mvrcat::SELECT_MAGIC,1,frame,r.sample_id,epoch_,focus_.revision,focus_.clicks};
  }
  if(show){
   // Own immutable texture, no global surface, upload or UI IPC per frame.
   metalvr::ComposeLayer q{};q.type=MVR_LAYER_QUAD;q.flags=MVR_LAYER_HEAD_LOCKED;q.eye_mask=3;q.quad_pose=panelPose();q.quad_width=W;q.quad_height=H;
   q.views[0].texture=textures_[variant];q.views[0].rect={0,0,640,320};f.layers.push_back(q);++shown_;
  }
  auto& c=r.controllers[1];
  if(rows_.size()<rows_.capacity())rows_.push_back({frame,r.sample_id,focus_.revision,focus_.downs,focus_.ups,focus_.clicks,focus_.cancels,r.time_ns,c.trigger,focus_.u,focus_.v,uint32_t(bool(c.buttons&MVR_BUTTON_TRIGGER)),uint32_t(show),uint32_t(focus_.armed),uint32_t(focus_.captured),uint32_t(focus_.quarantined),uint32_t(focus_.hover),variant});
  else overflow_=true;
  return show;
 }
 void filter(mvr_tracking_response& r,bool current){
  if(!enabled_)return;
  std::lock_guard<std::mutex> l(mutex_);const auto raw=r;bool gate=focus_.suppress();
  focus_.game(r);
  if(gate)++filtered_;
  if(current){
   auto check=raw;check.controllers[1].buttons=r.controllers[1].buttons;check.controllers[1].touches=r.controllers[1].touches;check.controllers[1].trigger=r.controllers[1].trigger;
   auto& a=raw.controllers[1];auto& b=r.controllers[1];
   if(inputs_.size()<inputs_.capacity())inputs_.push_back({r.sample_id,focus_.revision,r.time_ns,a.trigger,b.trigger,uint32_t(bool(a.buttons&MVR_BUTTON_TRIGGER)),uint32_t(bool(b.buttons&MVR_BUTTON_TRIGGER)),uint32_t(bool(a.touches&MVR_BUTTON_TRIGGER)),uint32_t(bool(b.touches&MVR_BUTTON_TRIGGER)),uint32_t(bool(raw.controllers[0].buttons&MVR_BUTTON_PRIMARY)),uint32_t(gate),uint32_t(!memcmp(&check,&r,sizeof(r))&&((a.buttons^b.buttons)&~MVR_BUTTON_TRIGGER)==0&&((a.touches^b.touches)&~MVR_BUTTON_TRIGGER)==0),uint32_t(focus_.session)});
   else overflow_=true;
  }
 }
 // Only the explicitly requested synchronous owned screenshot proof. File
 // I/O is not used in normal timing/async paths; no external content capture.
 bool capture(CVPixelBufferRef b,bool show,const std::string& path){
  if(!enabled_||path.empty())return true;
  if(show&&!savedVisible_){savedVisible_=metalvr::writePixelBufferPNG(b,(path+".dashboard-visible.png").c_str());return savedVisible_;}
  if(!show&&savedVisible_&&!savedHidden_){savedHidden_=metalvr::writePixelBufferPNG(b,(path+".dashboard-hidden.png").c_str());return savedHidden_;}
  return true;
 }
 void stop(){
  if(!enabled_)return;
  stop_=true;shutdown(fd_,SHUT_RDWR);if(control_.joinable())control_.join();
  close(fd_);fd_=-1;
  std::lock_guard<std::mutex> l(mutex_);focus_.setSession(false);focus_.setVisible(false);
  FILE* f=fopen(trace_,"w");
  if(f){
   fprintf(f,"frame,sample,revision,downs,ups,clicks,cancels,time_ns,raw_trigger,u,v,raw_button,visible,armed,captured,quarantined,hover,variant\n");
   for(auto& r:rows_)fprintf(f,"%llu,%llu,%llu,%llu,%llu,%llu,%llu,%lld,%.9g,%.9g,%.9g,%u,%u,%u,%u,%u,%u,%u,%u\n",(unsigned long long)r.frame,(unsigned long long)r.sample,(unsigned long long)r.revision,(unsigned long long)r.downs,(unsigned long long)r.ups,(unsigned long long)r.clicks,(unsigned long long)r.cancels,(long long)r.time,r.raw,r.u,r.v,r.rawButton,r.shown,r.armed,r.captured,r.quarantine,r.hover,r.variant);
   fclose(f);
  }
  std::string inputPath=std::string(trace_)+".input.csv";f=fopen(inputPath.c_str(),"w");
  if(f){
   fprintf(f,"sample,revision,time_ns,raw,returned,raw_button,returned_button,raw_touch,returned_touch,left_button,gate,other_unchanged,session\n");
   for(auto& r:inputs_)fprintf(f,"%llu,%llu,%lld,%.9g,%.9g,%u,%u,%u,%u,%u,%u,%u,%u\n",(unsigned long long)r.sample,(unsigned long long)r.revision,(long long)r.time,r.raw,r.returned,r.rawButton,r.returnedButton,r.rawTouch,r.returnedTouch,r.leftButton,r.gate,r.otherUnchanged,r.session);
   fclose(f);
  }
  fprintf(stderr,"MVR_DASHBOARD frames=%llu visible=%llu downs=%llu ups=%llu clicks=%llu cancels=%llu filtered=%llu invalid=%llu overflow=%d uploads=%u\n",(unsigned long long)frames_,(unsigned long long)shown_,(unsigned long long)focus_.downs,(unsigned long long)focus_.ups,(unsigned long long)focus_.clicks,(unsigned long long)focus_.cancels,(unsigned long long)filtered_,(unsigned long long)focus_.invalid,int(overflow_),catalog_?4u:3u);
  enabled_=false;
 }
};
}
