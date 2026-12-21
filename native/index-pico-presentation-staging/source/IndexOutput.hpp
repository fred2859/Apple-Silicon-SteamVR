#pragma once
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <CoreVideo/CoreVideo.h>
#import <IOSurface/IOSurface.h>
#include "lighthouse_protocol.h"
#include "metalvr_math.h"
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <simd/simd.h>

namespace mvrindex {
using namespace metalvr;
enum class Route:uint32_t {NativeDirect=1,PicoLoopbackExperimental=2};
enum class Origin:uint32_t {Unknown=0,ControlledFixture=1,QualifiedLighthouse=2};
enum class Prediction:uint32_t {Unknown=0,NoneConfirmed=1,AppliedConfirmed=2};
enum class Clock:uint32_t {Unknown=0,HostContinuous=1};
struct PoseRecord {
 uint64_t generation=0,frame=0;
 Origin origin=Origin::Unknown;
 Prediction prediction=Prediction::Unknown;
 Clock clock=Clock::Unknown;
 // Only the reported original sample/evaluation time. No invented capture
 // timestamp or inferred vendor clock offset. Retain raw report bytes.
 std::array<uint8_t,sizeof(mvr_tracking_response)> raw{};
 static PoseRecord from(uint64_t g,uint64_t f,Origin o,Prediction p,Clock c,const mvr_tracking_response& r){
  PoseRecord x;x.generation=g;x.frame=f;x.origin=o;x.prediction=p;x.clock=c;memcpy(x.raw.data(),&r,sizeof(r));return x;
 }
 mvr_tracking_response report()const{mvr_tracking_response r{};memcpy(&r,raw.data(),sizeof(r));return r;}
 bool same(const PoseRecord& x)const{
  return generation==x.generation&&frame==x.frame&&origin==x.origin&&prediction==x.prediction&&clock==x.clock&&raw==x.raw;
 }
};
inline bool finitePose(const mvr_pose& p){
 auto q=p.orientation;auto v=p.position;float n=q.x*q.x+q.y*q.y+q.z*q.z+q.w*q.w;
 return std::isfinite(v.x)&&std::isfinite(v.y)&&std::isfinite(v.z)&&std::isfinite(n)&&fabs(n-1.f)<.01f;
}
inline bool validFov(mvr_fov f){
 return std::isfinite(f.left)&&std::isfinite(f.right)&&std::isfinite(f.up)&&std::isfinite(f.down)&&
 f.left> -1.55f&&f.left<0&&f.right>0&&f.right<1.55f&&f.down> -1.55f&&f.down<0&&f.up>0&&f.up<1.55f;
}
inline bool validRecord(const PoseRecord& x){
 auto r=x.report();
 if(!x.generation||!x.frame||x.origin!=Origin::ControlledFixture||x.clock!=Clock::HostContinuous||
    r.result!=MVR_OK||!r.sample_id||r.time_ns<=0||
    (r.flags&(MVR_TRACKING_HMD_CONNECTED|MVR_TRACKING_HEAD_VALID))!=(MVR_TRACKING_HMD_CONNECTED|MVR_TRACKING_HEAD_VALID)||
    !finitePose(r.head))return false;
 for(auto& v:r.views)if(!finitePose(v.pose)||!validFov(v.fov))return false;
 for(auto& c:r.controllers)if((c.flags&MVR_CONTROLLER_POSE_VALID)&&(!finitePose(c.grip)||!finitePose(c.aim)))return false;
 return x.prediction==Prediction::Unknown||x.prediction==Prediction::NoneConfirmed||x.prediction==Prediction::AppliedConfirmed;
}
// Explicit offscreen experiment only. This class has no authority to open
// a display, register a vendor headset, or send poses to a remote service.
struct RouteState {
 Route selected=Route::NativeDirect;
 uint64_t generation=0,lastFrame=0,lastSample=0;
 int64_t lastTime=0;
 bool running=false;
 bool start(uint64_t g,Route r=Route::NativeDirect,bool optIn=false){
  if(running||!g||g<=generation||(r!=Route::NativeDirect&&r!=Route::PicoLoopbackExperimental)||
     (r==Route::PicoLoopbackExperimental&&!optIn))return false;
  selected=r;generation=g;lastFrame=lastSample=0;lastTime=0;running=true;return true;
 }
 bool allows(Route r,const PoseRecord& p)const{
  if(!running||selected!=r||p.generation!=generation||p.frame<=lastFrame||!validRecord(p))return false;
  auto x=p.report();return x.sample_id>lastSample&&x.time_ns>lastTime;
 }
 bool commit(Route r,const PoseRecord& p){
  if(!allows(r,p))return false;
  auto x=p.report();lastFrame=p.frame;lastSample=x.sample_id;lastTime=x.time_ns;return true;
 }
 void stop(){running=false;selected=Route::NativeDirect;}
};
// Shader uses the existing upstream Index/Vive per-channel lens formula,
// with separate eye textures (no cross-eye bilinear sampling). No reprojection
// or prediction. Rendered eye pose/FOV must match the calibrated Index views.
static const char* source=R"METAL(
#include <metal_stdlib>
using namespace metal;
struct Vertex {float4 pos [[position]];float2 uv;};
vertex Vertex full(uint i [[vertex_id]]){
 float2 p[4]={{-1,-1},{1,-1},{-1,1},{1,1}};
 return {float4(p[i],0,1),float2(p[i].x*.5+.5,.5-p[i].y*.5)};
}
struct Lens {float4 geom;float4 center[3];float4 coeff[3];};
fragment float4 warp(Vertex in [[stage_in]],constant Lens& l [[buffer(0)]],texture2d<float> eye [[texture(0)]]){
 constexpr sampler s(coord::normalized,address::clamp_to_edge,filter::linear);
 float aspect=l.geom.x,factor=.5/(1+l.geom.y);
 float3 rgb=0;
 for(uint c=0;c<3;c++){
  float2 t=float2(2*in.uv.x-1,(2*in.uv.y-1)/aspect)-l.center[c].xy;
  float r2=dot(t,t);float4 k=l.coeff[c];
  float m=1/(1+r2*(k.x+r2*(k.y+r2*k.z)))+k.w;
  float2 uv=.5+(t*m+l.center[c].xy)*float2(factor,factor*aspect);
  if(all(uv>=0)&&all(uv<=1))rgb[c]=eye.sample(s,uv)[c];
 }
 return float4(rgb,1);
}
// Explicit BT.709 studio-range conversion for the owned diagnostic. A
// genuine vendor frame must provide its verified color contract first.
kernel void unpack709(texture2d<float,access::read> y [[texture(0)]],texture2d<float,access::read> uv [[texture(1)]],
 texture2d<float,access::write> rgb [[texture(2)]],uint2 p [[thread_position_in_grid]]){
 if(p.x>=rgb.get_width()||p.y>=rgb.get_height())return;
 float Y=(y.read(p).r*255-16)/219;
 float2 C=(uv.read(p/2).rg*255-128)/224;
 float3 r=float3(Y+1.5748*C.y,Y-.187324*C.x-.468124*C.y,Y+1.8556*C.x);
 rgb.write(float4(clamp(r,0.0,1.0),1),p);
}
)METAL";
struct alignas(16) LensUniforms{simd_float4 geom,center[3],coeff[3];};
struct DecodedEye {
 PoseRecord pose;
 unsigned side;
 uint64_t decodedFrame;
 CVPixelBufferRef image;
};
class IndexOutput {
 id<MTLDevice> device_=nil;
 id<MTLCommandQueue> queue_=nil;
 id<MTLRenderPipelineState> warp_=nil;
 id<MTLComputePipelineState> unpack_=nil;
 CVMetalTextureCacheRef cache_=nullptr;
 id<MTLTexture> eyes_[2]{nil,nil},panel_=nil;
 lighthouse::HeadsetConfig cal_;
 RouteState state_;
 uint32_t w_=0,h_=0;
 PoseRecord receipt_{};
 uint64_t draws_=0,decodePairs_=0,conversions_=0;
 bool validEyes(const PoseRecord& p)const{
  auto r=p.report();
  // Exact source projection from this Index calibration; no PICO optical
  // mapping substituted for the Index. Fixture supplies the calibrated FOV.
  for(unsigned e=0;e<2;e++)if(memcmp(&r.views[e].fov,&cal_.fov[e],sizeof(mvr_fov)))return false;
  return true;
 }
 bool validTexture(id<MTLTexture> t)const{
  return t&&t.device==device_&&t.textureType==MTLTextureType2D&&t.pixelFormat==MTLPixelFormatBGRA8Unorm&&t.width==w_&&t.height==h_&&
   t.sampleCount==1&&!t.iosurface&&(t.usage&MTLTextureUsageShaderRead);
 }
 bool validImage(CVPixelBufferRef b)const{
  if(!b||CVPixelBufferGetPixelFormatType(b)!=kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange||
     CVPixelBufferGetWidth(b)!=w_||CVPixelBufferGetHeight(b)!=h_||CVPixelBufferGetPlaneCount(b)!=2||!CVPixelBufferGetIOSurface(b))return false;
  return CVPixelBufferGetWidthOfPlane(b,0)==w_&&CVPixelBufferGetHeightOfPlane(b,0)==h_&&
    CVPixelBufferGetWidthOfPlane(b,1)==w_/2&&CVPixelBufferGetHeightOfPlane(b,1)==h_/2;
 }
 bool warp(id<MTLCommandBuffer> cb,id<MTLTexture> left,id<MTLTexture> right){
  if(!validTexture(left)||!validTexture(right)||left==right)return false;
  auto pass=[MTLRenderPassDescriptor renderPassDescriptor];pass.colorAttachments[0].texture=panel_;
  pass.colorAttachments[0].loadAction=MTLLoadActionClear;pass.colorAttachments[0].storeAction=MTLStoreActionStore;
  pass.colorAttachments[0].clearColor=MTLClearColorMake(0,0,0,1);
  auto enc=[cb renderCommandEncoderWithDescriptor:pass];if(!enc)return false;
  [enc setRenderPipelineState:warp_];
  for(unsigned e=0;e<2;e++){
   const auto& d=cal_.distortion[e];LensUniforms u{};u.geom={d.aspect_x_over_y,d.grow_for_undistort,0,0};
   for(unsigned c=0;c<3;c++){
    u.center[c]={d.center[c][0],d.center[c][1],0,0};auto k=d.coefficients[c];u.coeff[c]={k[0],k[1],k[2],k[3]};
   }
   [enc setViewport:MTLViewport{double(e*1440),0,1440,1600,0,1}];[enc setFragmentBytes:&u length:sizeof(u) atIndex:0];
   [enc setFragmentTexture:e?right:left atIndex:0];[enc drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
  }
  [enc endEncoding];return true;
 }
 bool convert(id<MTLCommandBuffer> cb,CVPixelBufferRef b,id<MTLTexture> dst,std::array<CVMetalTextureRef,2>& keep){
  if(!validImage(b)||!validTexture(dst))return false;
  if(CVMetalTextureCacheCreateTextureFromImage(nullptr,cache_,b,nullptr,MTLPixelFormatR8Unorm,w_,h_,0,&keep[0])||
     CVMetalTextureCacheCreateTextureFromImage(nullptr,cache_,b,nullptr,MTLPixelFormatRG8Unorm,w_/2,h_/2,1,&keep[1]))return false;
  auto y=CVMetalTextureGetTexture(keep[0]),uv=CVMetalTextureGetTexture(keep[1]);if(!y||!uv)return false;
  auto e=[cb computeCommandEncoder];if(!e)return false;
  [e setComputePipelineState:unpack_];[e setTexture:y atIndex:0];[e setTexture:uv atIndex:1];[e setTexture:dst atIndex:2];
  [e dispatchThreads:MTLSizeMake(w_,h_,1) threadsPerThreadgroup:MTLSizeMake(16,8,1)];[e endEncoding];return true;
 }
 static bool done(id<MTLCommandBuffer> cb){[cb commit];[cb waitUntilCompleted];return cb.status==MTLCommandBufferStatusCompleted;}
public:
 ~IndexOutput(){if(cache_)CFRelease(cache_);}
 bool setup(id<MTLDevice> d,const lighthouse::HeadsetConfig& c,uint32_t w,uint32_t h){
  if(device_||!d||c.model!=lighthouse::Model::Index||w<64||h<64||w>2400||h>2400||(w&1)||(h&1))return false;
  for(unsigned e=0;e<2;e++){
   const auto& a=c.distortion[e];
   if(!validFov(c.fov[e])||!std::isfinite(a.aspect_x_over_y)||a.aspect_x_over_y<=0||!std::isfinite(a.grow_for_undistort)||a.grow_for_undistort<=-1)return false;
   for(unsigned k=0;k<3;k++){for(float x:a.center[k])if(!std::isfinite(x))return false;for(float x:a.coefficients[k])if(!std::isfinite(x))return false;}
  }
  device_=d;cal_=c;w_=w;h_=h;NSError* error=nil;
  auto lib=[d newLibraryWithSource:[NSString stringWithUTF8String:source] options:nil error:&error];
  if(!lib){fprintf(stderr,"INDEX_SHADER %s\n",error.localizedDescription.UTF8String);return false;}
  auto desc=[MTLRenderPipelineDescriptor new];desc.vertexFunction=[lib newFunctionWithName:@"full"];desc.fragmentFunction=[lib newFunctionWithName:@"warp"];
  desc.colorAttachments[0].pixelFormat=MTLPixelFormatBGRA8Unorm;
  warp_=[d newRenderPipelineStateWithDescriptor:desc error:&error];unpack_=[d newComputePipelineStateWithFunction:[lib newFunctionWithName:@"unpack709"] error:&error];
  queue_=[d newCommandQueue];if(!warp_||!unpack_||!queue_||CVMetalTextureCacheCreate(nullptr,nullptr,d,nullptr,&cache_))return false;
  auto tex=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:w height:h mipmapped:NO];
  tex.storageMode=MTLStorageModePrivate;tex.usage=MTLTextureUsageShaderRead|MTLTextureUsageShaderWrite;
  for(auto& eye:eyes_){eye=[d newTextureWithDescriptor:tex];if(!eye||eye.iosurface)return false;}
  tex.width=2880;tex.height=1600;tex.usage=MTLTextureUsageRenderTarget|MTLTextureUsageShaderRead;
  panel_=[d newTextureWithDescriptor:tex];return panel_&&!panel_.iosurface;
 }
 bool start(uint64_t g,Route r=Route::NativeDirect,bool optIn=false){if(!panel_||!state_.start(g,r,optIn))return false;receipt_={};return true;}
 void stop(){state_.stop();receipt_={};}
 Route route()const{return state_.selected;}
 const PoseRecord& receipt()const{return receipt_;}
 uint64_t draws()const{return draws_;}
 uint64_t decodePairs()const{return decodePairs_;}
 uint64_t conversions()const{return conversions_;}
 id<MTLTexture> panel()const{return receipt_.frame?panel_:nil;}
 // Externally supplied direct GPU source; never encode on this branch.
 bool direct(const PoseRecord& p,id<MTLTexture> l,id<MTLTexture> r){
  if(!state_.allows(Route::NativeDirect,p)||!validEyes(p))return false;
  auto cb=[queue_ commandBuffer];if(!cb||!warp(cb,l,r)||!done(cb))return false;
  if(!state_.commit(Route::NativeDirect,p))return false;receipt_=p;++draws_;return true;
 }
 // Already-decoded stereo from the same explicitly correlated frame. No
 // inferred frame clock, PICO identity spoof, or vendor pose publication.
 bool decoded(const DecodedEye& left,const DecodedEye& right,bool verified709){
  const auto& p=left.pose;const auto& q=right.pose;auto l=left.image,r=right.image;
  if(!verified709||left.side!=0||right.side!=1||left.decodedFrame!=p.frame||right.decodedFrame!=q.frame||
     !p.same(q)||!state_.allows(Route::PicoLoopbackExperimental,p)||!validEyes(p)||!validImage(l)||!validImage(r)||l==r||CVPixelBufferGetIOSurface(l)==CVPixelBufferGetIOSurface(r))return false;
  auto cb=[queue_ commandBuffer];if(!cb)return false;
  std::array<CVMetalTextureRef,2> keep[2]{};
  bool ok=convert(cb,l,eyes_[0],keep[0])&&convert(cb,r,eyes_[1],keep[1])&&warp(cb,eyes_[0],eyes_[1])&&done(cb);
  for(auto& k:keep)for(auto v:k)if(v)CFRelease(v);
  if(!ok||!state_.commit(Route::PicoLoopbackExperimental,p))return false;
  receipt_=p;++draws_;++decodePairs_;conversions_+=2;return true;
 }
};
}
