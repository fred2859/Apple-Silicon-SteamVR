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
#include "IndexMode.hpp"
// Controlled offscreen selection: actual private black texture, never a
// physical display capture, backlight write, or present to an HMD.
static id<MTLTexture> blackTexture(id<MTLDevice> dev){
 auto td=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:PW height:PH mipmapped:NO];
 td.storageMode=MTLStorageModePrivate;td.usage=MTLTextureUsageRenderTarget|MTLTextureUsageShaderRead;
 auto black=[dev newTextureWithDescriptor:td];ck(black&&!black.iosurface,"private black panel");
 auto q=[dev newCommandQueue];auto cb=[q commandBuffer];auto pass=[MTLRenderPassDescriptor renderPassDescriptor];
 pass.colorAttachments[0].texture=black;pass.colorAttachments[0].loadAction=MTLLoadActionClear;pass.colorAttachments[0].storeAction=MTLStoreActionStore;
 pass.colorAttachments[0].clearColor=MTLClearColorMake(0,0,0,1);
 auto e=[cb renderCommandEncoderWithDescriptor:pass];ck(e!=nil,"black GPU pass");[e endEncoding];[cb commit];[cb waitUntilCompleted];ck(cb.status==MTLCommandBufferStatusCompleted,"black GPU terminal");
 return black;
}
int main(int argc,char**argv){@autoreleasepool{try{
 ck(argc==2,"calibration path");
 std::ifstream f(argv[1]);std::string txt((std::istreambuf_iterator<char>(f)),{});
 auto c=lighthouse::parseHeadsetConfig(txt);ck(c&&c->model==lighthouse::Model::Index,"actual saved calibration");
 auto dev=MTLCreateSystemDefaultDevice();ck(dev!=nil,"native Metal device");
 auto black=blackTexture(dev);auto blackBytes=readback(dev,black);bool exactBlack=true;
 for(size_t i=0;i<blackBytes.size();i+=4)exactBlack&=blackBytes[i]==0&&blackBytes[i+1]==0&&blackBytes[i+2]==0&&blackBytes[i+3]==255;
 ck(exactBlack,"all pixels opaque black");
 unsigned pairs=0,blanks=0;uint64_t blackPixels=0;
 for(unsigned hz:{60,72}){@autoreleasepool{
  auto m=mvrmode::choose(mvrmode::Owner::PicoIndex,hz,true);ck(m&&m->blackInsertion,"explicit experimental rate");
  mvrmode::Slots slots;ck(slots.start(hz,*m,40'000'000),"new slot epoch");
  IndexOutput output;ck(output.setup(dev,*c,W,H)&&output.start(hz,Route::PicoLoopbackExperimental,true),"actual calibrated output");
  Eye eyes[2];for(auto& e:eyes)e.retainForIndex=true;
  constexpr int64_t base=1'000'000'000;
  for(unsigned frame=1;frame<=4;frame++){@autoreleasepool{
   auto p=pose(*c,hz,frame,now());for(unsigned e=0;e<2;e++)fixture(eyes[e],e,W,H,hz,frame);
   DecodedEye left{p,eyes[0].indexSide,eyes[0].indexFrame,eyes[0].indexImage},right{p,eyes[1].indexSide,eyes[1].indexFrame,eyes[1].indexImage};
   ck(left.decodedFrame==frame&&right.decodedFrame==frame&&eyes[0].session.hardware&&eyes[1].session.hardware,"matched real decoded pair");
   auto tick=uint64_t(frame-1)*2;auto t=base+int64_t((__uint128_t)tick*1'000'000'000/m->panelHz);
   ck(slots.offer({hz,frame,p.report().sample_id,t}),"pair ready on replay");
   auto a=slots.tick(tick,t);
   ck(a.kind==mvrmode::Kind::Image&&a.frame.id==frame&&a.frame.sample==p.report().sample_id,"one unique content selection");
   ck(output.decoded(left,right,true)&&output.receipt().same(p),"actual decoded calibrated render original pose unchanged");
   auto src=output.panel();auto img=readback(dev,src);ck(src!=black&&img!=blackBytes,"real content distinct from black");
   auto b=slots.tick(tick+1,base+int64_t((__uint128_t)(tick+1)*1'000'000'000/m->panelHz));
   ck(b.kind==mvrmode::Kind::Black&&!b.frame.id&&!b.frame.sample,"odd slot has no application frame or pose");
   // This is the private output texture a future qualified scanout
   // backend would select. Read it on GPU and verify the entire buffer.
   auto selected=b.kind==mvrmode::Kind::Black?black:output.panel();
   ck(selected==black&&readback(dev,selected)==blackBytes,"actual selected opaque black texture");
   ck(output.draws()==frame&&output.receipt().same(p),"blank requires no new game frame and does not alter tracking");
   ck(readback(dev,output.panel())==img,"blank cannot overwrite source content");
   ++pairs;++blanks;blackPixels+=uint64_t(PW)*PH;
  }}
  ck(slots.images==4&&slots.black==4&&output.draws()==4&&output.decodePairs()==4&&output.conversions()==8,"exact source and blank counts");
  output.stop();slots.stop();ck(!output.panel()&&output.route()==Route::NativeDirect,"stop clears selected session");
  printf("BFI_GPU stream=%u panel=%u actual_pairs=4 logical_image=4 logical_black=4 physical=0 vendor=0\n",hz,m->panelHz);fflush(stdout);
 }}
 ck(pairs==8&&blanks==8&&blackPixels==8ull*PW*PH,"combined real GPU outputs and blank slots");
 printf("BFI_GPU_PASS checks=%u pairs=%u actual_eye_decodes=16 logical_black=%u black_pixels=%llu physical_presentations=0\n",checks,pairs,blanks,(unsigned long long)blackPixels);return 0;
 }catch(const std::exception&e){fprintf(stderr,"BFI_GPU_FAIL %s checks=%u\n",e.what(),checks);return 2;}}}
