// Diagnostic-only harness for the actual existing VideoToolbox receiver.
#define main receiver_original_main
#include "ReceiverFixture.mm"
#undef main
#include "IndexOutput.hpp"
#include <stdexcept>
#include <fstream>
#include <numeric>
using namespace mvrindex;
static unsigned checks=0;
static void ck(bool v,const char* s){if(!v)throw std::runtime_error(s);++checks;}
static constexpr unsigned W=1472,H=1472,PW=2880,PH=1600;
static uint8_t code(float x){return uint8_t(std::lround(std::clamp(x,0.f,1.f)*255.f));}
static std::array<uint8_t,4> pixel(unsigned eye,unsigned x,unsigned y,unsigned frame){
 float Y=(float(fixtureY(eye,x,y,W,H,frame))-16)/219.f;
 float U=(float(eye?42:102)-128)/224.f,V=(float(eye?26:240)-128)/224.f;
 return {code(Y+1.8556f*U),code(Y-.187324f*U-.468124f*V),code(Y+1.5748f*V),255};
}
static id<MTLTexture> directTexture(id<MTLDevice> d,unsigned eye,unsigned frame){
 auto td=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:W height:H mipmapped:NO];
 td.storageMode=MTLStorageModeShared;td.usage=MTLTextureUsageShaderRead;
 auto t=[d newTextureWithDescriptor:td];ck(t&&!t.iosurface,"private direct fixture");
 std::vector<uint8_t> b(size_t(W)*H*4);
 for(unsigned y=0;y<H;y++)for(unsigned x=0;x<W;x++){auto c=pixel(eye,x,y,frame);memcpy(b.data()+(size_t(y)*W+x)*4,c.data(),4);}
 [t replaceRegion:MTLRegionMake2D(0,0,W,H) mipmapLevel:0 withBytes:b.data() bytesPerRow:W*4];return t;
}
static std::vector<uint8_t> readback(id<MTLDevice> d,id<MTLTexture> t){
 ck(t&&t.width==PW&&t.height==PH&&!t.iosurface,"private native panel target");
 const size_t row=PW*4,n=row*PH;
 auto q=[d newCommandQueue];auto cb=[q commandBuffer];auto b=[d newBufferWithLength:n options:MTLResourceStorageModeShared];
 ck(cb&&b,"diagnostic readback resources");auto e=[cb blitCommandEncoder];ck(e!=nil,"panel readback encoder");
 [e copyFromTexture:t sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0,0,0) sourceSize:MTLSizeMake(PW,PH,1) toBuffer:b destinationOffset:0 destinationBytesPerRow:row destinationBytesPerImage:n];[e endEncoding];
 [cb commit];[cb waitUntilCompleted];ck(cb.status==MTLCommandBufferStatusCompleted,"panel readback terminal");
 auto p=static_cast<const uint8_t*>(b.contents);return {p,p+n};
}
static PoseRecord pose(const lighthouse::HeadsetConfig& c,uint64_t epoch,unsigned frame,int64_t at){
 mvr_tracking_response r{};r.result=MVR_OK;r.flags=MVR_TRACKING_HMD_CONNECTED|MVR_TRACKING_HEAD_VALID;
 r.sample_id=frame+100;r.time_ns=at;r.head={quatAxisAngle({0,1,0},float(frame)*.013f),{.01f*frame,1.6f,.03f}};
 r.head_linear_velocity={.1f,0,.03f};r.head_angular_velocity={0,.5f,0};
 for(unsigned e=0;e<2;e++){
  r.views[e].pose=poseMul(r.head,{c.eye_rotation[e],{e?.0315f:-.0315f,0,0}});r.views[e].fov=c.fov[e];
  auto& k=r.controllers[e];k.flags=MVR_CONTROLLER_CONNECTED|MVR_CONTROLLER_POSE_VALID;k.grip={quatIdentity(),{e?.2f:-.2f,1.2f,-.4f}};
  k.aim=k.grip;k.trigger=.1f*frame;k.buttons=frame%2?MVR_BUTTON_PRIMARY:0;k.linear_velocity={.1f,.2f,.3f};k.angular_velocity={.4f,.5f,.6f};
 }
 return PoseRecord::from(epoch,frame,Origin::ControlledFixture,Prediction::AppliedConfirmed,Clock::HostContinuous,r);
}
static void reference(const lighthouse::HeadsetConfig& c,const std::vector<uint8_t>& b,unsigned frame,uint64_t& components,unsigned& maxError){
 // Independent CPU path calls actual upstream computeDistortion with exact
 // saved factory calibration. Compare sampled bilinear BGRA at 23x23/eye.
 for(unsigned eye=0;eye<2;eye++)for(unsigned j=0;j<23;j++)for(unsigned i=0;i<23;i++){
  unsigned x=32+i*61,y=32+j*69;float uv[3][2]{};
  lighthouse::computeDistortion(c.distortion[eye],(x+.5f)/1440.f,(y+.5f)/1600.f,false,uv);
  const uint8_t* p=b.data()+(size_t(y)*PW+eye*1440+x)*4;
  ck(p[3]==255,"opaque panel sample");
  for(unsigned channel=0;channel<3;channel++){
   float u=uv[channel][0],v=uv[channel][1];float expected=0;
   if(u>=0&&u<=1&&v>=0&&v<=1){
    float xx=std::clamp(u*W-.5f,0.f,float(W-1)),yy=std::clamp(v*H-.5f,0.f,float(H-1));
    unsigned ix=unsigned(xx),iy=unsigned(yy),jx=std::min(ix+1,W-1),jy=std::min(iy+1,H-1);
    float a=xx-ix,z=yy-iy;unsigned k=2-channel;
    expected=(1-z)*((1-a)*pixel(eye,ix,iy,frame)[k]+a*pixel(eye,jx,iy,frame)[k])+z*((1-a)*pixel(eye,ix,jy,frame)[k]+a*pixel(eye,jx,jy,frame)[k]);
   }
   unsigned err=unsigned(std::abs(int(p[2-channel])-int(std::lround(expected))));++components;maxError=std::max(maxError,err);
   ck(err<=2,"CPU distortion matches native GPU channel");
  }
 }
}
int main(int argc,char**argv){@autoreleasepool{try{
 ck(argc==2,"calibration path");std::ifstream f(argv[1]);std::string text((std::istreambuf_iterator<char>(f)),{});
 auto c=lighthouse::parseHeadsetConfig(text);ck(c&&c->model==lighthouse::Model::Index,"genuine saved Index factory calibration");
 auto dev=MTLCreateSystemDefaultDevice();ck(dev!=nil,"native Metal device");
 IndexOutput direct,loop;ck(direct.setup(dev,*c,W,H)&&loop.setup(dev,*c,W,H),"both native offscreen endpoints");
 ck(direct.route()==Route::NativeDirect&&loop.route()==Route::NativeDirect,"default native route");
 ck(!loop.start(2,Route::PicoLoopbackExperimental),"explicit loopback opt-in required");
 ck(direct.start(1)&&loop.start(2,Route::PicoLoopbackExperimental,true),"separate explicitly selected diagnostic sessions");
 ck(!direct.start(3,Route::PicoLoopbackExperimental,true),"no live route changes");
 Eye eyes[2];for(auto& e:eyes)e.retainForIndex=true;
 uint64_t refCount=0,compared=0,absTotal=0;unsigned refMax=0,errMax=0;std::vector<double> directMs,codecMs,loopMs;
 for(unsigned frame=1;frame<=8;frame++){@autoreleasepool{
  auto t=now();auto a=pose(*c,1,frame,t),b=a;b.generation=2;
  ck(a.raw==b.raw&&a.prediction==b.prediction,"identical raw evaluated pose across route sessions");
  auto l=directTexture(dev,0,frame),r=directTexture(dev,1,frame);
  ck(!direct.decoded({a,0,frame,nullptr},{a,1,frame,nullptr},true),"native branch denies codec route");
  ck(!loop.direct(b,l,r),"loopback branch denies direct route");
  if(frame==1){
   auto bad=a;bad.origin=Origin::QualifiedLighthouse;
   ck(!direct.direct(bad,l,r),"unqualified physical label denied");
   bad=a;bad.origin=Origin::Unknown;ck(!direct.direct(bad,l,r),"unknown origin denied");
   bad=a;bad.clock=Clock::Unknown;ck(!direct.direct(bad,l,r),"unknown clock denied");
   auto invalid=a.report();invalid.flags&=~MVR_TRACKING_HEAD_VALID;
   bad=PoseRecord::from(1,1,a.origin,a.prediction,a.clock,invalid);ck(!direct.direct(bad,l,r),"invalid head cannot present");
   invalid=a.report();invalid.views[0].fov.left+=.01f;
   bad=PoseRecord::from(1,1,a.origin,a.prediction,a.clock,invalid);ck(!direct.direct(bad,l,r),"mismatched calibrated FOV denied");
   ck(!direct.direct(a,l,l),"same texture stereo alias denied");
  }
  auto start=now();ck(direct.direct(a,l,r),"actual uncompressed calibrated native panel");auto end=now();directMs.push_back(double(end-start)/1e6);
  ck(direct.receipt().same(a)&&direct.decodePairs()==0&&direct.conversions()==0,"native path exact pose no codec");
  auto base=readback(dev,direct.panel());reference(*c,base,frame,refCount,refMax);
  start=now();for(unsigned eye=0;eye<2;eye++)fixture(eyes[eye],eye,W,H,90,frame);end=now();codecMs.push_back(double(end-start)/1e6);
  ck(eyes[0].lastFrame==frame&&eyes[1].lastFrame==frame&&eyes[0].session.hardware&&eyes[1].session.hardware,"actual matched two-eye hardware decode");
  DecodedEye left{b,eyes[0].indexSide,eyes[0].indexFrame,eyes[0].indexImage},right{b,eyes[1].indexSide,eyes[1].indexFrame,eyes[1].indexImage};
  auto wrong=right;wrong.decodedFrame++;
  ck(!loop.decoded(left,wrong,true),"mixed actual decode frame denied");
  wrong=right;wrong.pose.prediction=Prediction::NoneConfirmed;
  ck(!loop.decoded(left,wrong,true),"changed prediction metadata denied");
  wrong=right;wrong.pose.frame++;
  ck(!loop.decoded(left,wrong,true),"mixed pose frame denied");
  ck(!loop.decoded(right,left,true),"swapped eye identities denied");
  ck(!loop.decoded(left,right,false),"unknown color contract denied");
  wrong=right;wrong.image=left.image;
  ck(!loop.decoded(left,wrong,true),"same decoded eye buffer denied");
  wrong=right;wrong.image=nullptr;
  ck(!loop.decoded(left,wrong,true),"missing decoded eye denied");
  start=now();ck(loop.decoded(left,right,true),"native decoded stereo to calibrated panel");end=now();loopMs.push_back(double(end-start)/1e6);
  ck(loop.receipt().same(b)&&loop.receipt().raw==direct.receipt().raw,"exact pose and input bytes unchanged in both endpoints");
  ck(!direct.direct(a,l,r)&&!loop.decoded(left,right,true),"duplicate frame rejected");
  auto result=readback(dev,loop.panel());uint64_t sum=0;unsigned peak=0;
  ck(base.size()==result.size()&&base.size()==size_t(PW)*PH*4,"matched panel dimensions");
  bool opaque=true;
  for(size_t i=0;i<base.size();i+=4){
   opaque&=base[i+3]==255&&result[i+3]==255;
   for(unsigned k=0;k<3;k++){unsigned e=std::abs(int(base[i+k])-int(result[i+k]));sum+=e;peak=std::max(peak,e);}
  }
  ck(opaque,"opaque every panel pixel");
  double mean=double(sum)/(PW*PH*3);ck(mean<2.0&&peak<=24,"decoded panel low aggregate error against direct reference");
  for(unsigned eye=0;eye<2;eye++){
   const auto at=(size_t(PH/2)*PW+eye*1440+720)*4;
   ck(eye?result[at+1]>result[at+2]+50:result[at+2]>result[at+1]+50,"no swapped eye");
  }
  compared+=uint64_t(PW)*PH*3;absTotal+=sum;errMax=std::max(errMax,peak);
  printf("MVR_INDEX_PAIR frame=%u sample=%llu pose_time_ns=%lld direct_ms=%.6f fixture_codec_ms=%.6f decode_to_panel_ms=%.6f panel_mean_error=%.6f panel_max_error=%u\n",frame,(unsigned long long)a.report().sample_id,(long long)a.report().time_ns,directMs.back(),codecMs.back(),loopMs.back(),mean,peak);fflush(stdout);
 }}
 ck(direct.draws()==8&&direct.decodePairs()==0&&direct.conversions()==0&&loop.draws()==8&&loop.decodePairs()==8&&loop.conversions()==16,"exact independent route counts");
 direct.stop();loop.stop();ck(!direct.panel()&&!loop.panel()&&loop.route()==Route::NativeDirect,"stopped clears publication and resets default");
 ck(!loop.start(2),"stale generation denied");
 ck(loop.start(3),"next generation defaults native without experimental selection");loop.stop();
 auto avg=[](auto& x){return std::accumulate(x.begin(),x.end(),0.0)/x.size();};
 printf("INDEX_BRIDGE_PASS checks=%u direct=8 decoded_pairs=8 actual_eye_decodes=16 panel_components=%llu mean_error=%.8f max_error=%u reference_components=%llu reference_max_error=%u raw_pose_bytes=%zu direct_mean_ms=%.6f decoded_panel_mean_ms=%.6f fixture_codec_mean_ms=%.6f\n",checks,(unsigned long long)compared,double(absTotal)/compared,errMax,(unsigned long long)refCount,refMax,sizeof(mvr_tracking_response),avg(directMs),avg(loopMs),avg(codecMs));return 0;
 }catch(const std::exception& e){fprintf(stderr,"INDEX_BRIDGE_FAIL %s (checks=%u)\n",e.what(),checks);return 2;}}}
