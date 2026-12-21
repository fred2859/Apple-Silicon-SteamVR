#pragma once
#include <cstdint>
#include <limits>
namespace mvridle {
enum class Mode:uint32_t {Idle=1,Pending=2,Application=3,Return=4,Fault=5,Stopped=6};
// Single writer under server frame_mutex. Runtime and app are exclusive
// producers of one output sequence. No texture ownership in this pure class.
struct Arbiter {
 Mode mode=Mode::Idle;
 uint64_t owner=0,epoch=1,serial=0,appFrame=0,idleCount=0,appCount=0,postCount=0,faultCount=0;
 uint64_t returnCount=0;
 int64_t target=0,progress=0;
 bool finished=false;
 static constexpr int64_t launchTimeout=3'000'000'000,frameTimeout=500'000'000;
 static constexpr uint64_t blackFrames=12,returnFrames=18;
 bool begin(uint64_t who,int64_t now){
  if(mode!=Mode::Idle||owner||finished||!who||now<=0||epoch==UINT64_MAX)return false;
  owner=who;++epoch;mode=Mode::Pending;progress=now;appFrame=0;return true;
 }
 bool permitApp(uint64_t who,uint64_t frame,int64_t at)const{
  return !finished&&who&&owner==who&&(mode==Mode::Pending||mode==Mode::Application)&&frame>appFrame&&at>target&&serial<UINT64_MAX;
 }
 bool commitApp(uint64_t who,uint64_t frame,int64_t at,int64_t now){
  if(!permitApp(who,frame,at)||now<progress)return false;
  mode=Mode::Application;appFrame=frame;target=at;progress=now;++serial;++appCount;return true;
 }
 bool end(uint64_t who,bool fault){
  if(!owner||who!=owner||(mode!=Mode::Pending&&mode!=Mode::Application))return false;
  owner=0;finished=true;mode=fault?Mode::Fault:Mode::Return;postCount=returnCount=faultCount=0;return true;
 }
 bool expired(int64_t now)const{
  if(now<progress)return false;
  return (mode==Mode::Pending&&now-progress>launchTimeout)||(mode==Mode::Application&&now-progress>frameTimeout);
 }
 bool permitRuntime(int64_t at,int64_t pendingCutoff=0)const{
  return mode!=Mode::Application&&mode!=Mode::Stopped&&at>target&&serial<UINT64_MAX&&
   (mode!=Mode::Pending||pendingCutoff<=0||at<pendingCutoff);
 }
 float brightness()const{
  if(mode==Mode::Fault)return 0;
  if(mode==Mode::Return)return float(returnCount)/float(returnFrames);
  return 1;
 }
 bool commitRuntime(int64_t at,bool valid){
  if(!permitRuntime(at))return false;
  target=at;++serial;++idleCount;
  if(finished)++postCount;
  if(mode==Mode::Fault){
   ++faultCount;
   if(faultCount>=blackFrames&&valid){mode=Mode::Return;returnCount=0;}
  }else if(mode==Mode::Return&&valid){
   if(++returnCount>=returnFrames){mode=Mode::Idle;returnCount=returnFrames;}
  }
  return true;
 }
 void stop(){owner=0;finished=true;mode=Mode::Stopped;}
};
}
