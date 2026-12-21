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

// Use the actual earlier calibrated renderer and hardware codec fixture.
// Logical display ticks are replayed after each owned local pair is ready;
// they are not observed physical vblanks or a realtime pacing measurement.
#include "PoseRate.hpp"
int main(int argc,char** argv){@autoreleasepool{try{
 ck(argc==3,"calibration and local output paths");
 std::ifstream f(argv[1]);std::string text((std::istreambuf_iterator<char>(f)),{});
 auto c=lighthouse::parseHeadsetConfig(text);ck(c&&c->model==lighthouse::Model::Index,"actual saved Index calibration");
 auto dev=MTLCreateSystemDefaultDevice();ck(dev!=nil,"Metal device");
 unsigned totalPairs=0,totalFresh=0,totalRepeat=0;
 std::ofstream wire(argv[2],std::ios::binary);ck(bool(wire),"local translated event records");
 for(unsigned hz:{90,72}){@autoreleasepool{
  unsigned panelHz=hz==90?90:144;
  auto rate=mvrip::plan(mvrip::Route::ExperimentalLoopback,panelHz,hz,true,hz!=panelHz);
  ck(rate&&rate->renderHz==hz&&!rate->physicalVerified,"explicit nominal route mode");
  IndexOutput output;ck(output.setup(dev,*c,W,H),"calibrated shared endpoint");
  uint64_t epoch=hz;ck(output.start(epoch,Route::PicoLoopbackExperimental,true),"opt in experimental route");
  Eye eyes[2];for(auto& e:eyes)e.retainForIndex=true;
  mvrip::Latch latch;ck(latch.start(epoch,40'000'000),"logical display latch");
  constexpr int64_t start=1'000'000'000;
  unsigned count=0;
  for(unsigned frame=1;frame<=4;frame++){@autoreleasepool{
   auto t=now();auto p=pose(*c,epoch,frame,t);
   mvrip::Record r;r.generation=p.generation;r.frame=p.frame;r.origin=mvrip::Origin::OwnedFixture;r.prediction=mvrip::Prediction::AppliedConfirmed;r.raw=p.raw;
   mvrip::LocalContract local;local.localFixture=true;local.evaluatedPoseAccepted=true;local.controllerRef=mvrip::ControllerReference::Grip;local.validFrom=t;local.validThrough=t;
   local.controllerVelocitiesMatchReference=true;
   auto translated=mvrip::translate(r,local);ck(translated&&translated->original.raw==p.raw&&translated->wireTimestamp==t,"actual source pose identity, local identity contract");
   auto event=mvrip::fixtureEvent(*translated);uint32_t len=uint32_t(event.size());wire.write((char*)&len,4);wire.write((char*)event.data(),event.size());ck(bool(wire),"local event saved");
   for(unsigned e=0;e<2;e++)fixture(eyes[e],e,W,H,hz,frame);
   DecodedEye left{p,eyes[0].indexSide,eyes[0].indexFrame,eyes[0].indexImage},right{p,eyes[1].indexSide,eyes[1].indexFrame,eyes[1].indexImage};
   ck(left.decodedFrame==frame&&right.decodedFrame==frame&&left.side==0&&right.side==1,"actual decoder callback pair");
   auto logicalReady=start+int64_t(mvrip::tickOffset(frame-1,hz));
   mvrip::ReadyFrame ready{epoch,frame,p.report().sample_id,logicalReady};
   ck(latch.offer(ready),"local pair metadata latch");
   auto choice=latch.onVsync(start+int64_t(mvrip::tickOffset(count++,panelHz)));
   ck(choice.kind==mvrip::PresentKind::Fresh&&choice.frame.same(ready),"logical tick selects actual decoded source pair");
   ck(output.decoded(left,right,true)&&output.receipt().same(p),"actual calibrated panel render with original pose");
   ck(output.receipt().raw==translated->original.raw,"no translated pose replaces original app tracking");
   auto pixels=readback(dev,output.panel());ck(!pixels.empty(),"actual private panel readback");
   if(hz==72){
    choice=latch.onVsync(start+int64_t(mvrip::tickOffset(count++,panelHz)));
    ck(choice.kind==mvrip::PresentKind::Repeat&&choice.frame.same(ready)&&output.receipt().same(p),"repeat retains original frame and pose");
    ck(readback(dev,output.panel())==pixels&&output.draws()==frame,"repeat exact existing private panel, no new rendering");
   }
   ++totalPairs;
  }}
  ck(output.draws()==4&&output.decodePairs()==4&&output.conversions()==8&&latch.fresh==4&&latch.repeated==(hz==72?4:0),"actual render and logical presentation counts");
  totalFresh+=latch.fresh;totalRepeat+=latch.repeated;
  output.stop();latch.stop();ck(!output.panel()&&output.route()==Route::NativeDirect,"stop resets default and clears private publication");
  printf("MVR_INTEGRATED_RATE stream=%u panel=%u decoded_pairs=4 panel_draws=4 logical_fresh=%llu logical_repeat=%llu physical=0 vendor=0\n",hz,panelHz,(unsigned long long)latch.fresh,(unsigned long long)latch.repeated);fflush(stdout);
 }}
 wire.close();ck(bool(wire),"local event records complete");
 ck(totalPairs==8&&totalFresh==8&&totalRepeat==4,"combined actual pairs and logical selection");
 printf("INTEGRATED_RATE_PASS checks=%u pairs=%u actual_eye_decodes=16 logical_fresh=%u logical_repeat=%u physical_presentations=0 vendor_frames=0\n",checks,totalPairs,totalFresh,totalRepeat);return 0;
 }catch(const std::exception& e){fprintf(stderr,"INTEGRATED_RATE_FAIL %s checks=%u\n",e.what(),checks);return 2;}}}
