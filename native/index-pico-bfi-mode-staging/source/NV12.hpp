#pragma once
#include "GPUPhase.hpp"
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <CoreVideo/CoreVideo.h>
#import <IOSurface/IOSurface.h>
#include <array>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <set>
#include <time.h>

// Private, bounded local diagnostic conversion. BGRA contains already encoded
// nonlinear RGB values; sample with BGRA8Unorm, NOT the sRGB decoding view.
// BT.709 matrix, video-range Y'CbCr, box average 2x2 chroma, nearest code.
class PrivateNV12 {
 id<MTLDevice> dev=nil;
 id<MTLCommandQueue> queue=nil;
 id<MTLComputePipelineState> pipeline=nil;
 id<MTLFence> compositionFence=nil;
 CVMetalTextureCacheRef cache=nullptr;
 CVPixelBufferPoolRef pool=nullptr;
 unsigned width=0,height=0;
 static constexpr unsigned bound=8;
 static uint64_t now(){return clock_gettime_nsec_np(CLOCK_UPTIME_RAW);}
public:
 struct Timing{double wall=0,gpu=0;GPUPhase phase{};};
 // Owns the output and CoreVideo plane wrappers until the one terminal
 // GPU completion. No prepared output is exposed before successful completion.
 struct Prepared {
  CVPixelBufferRef output=nullptr;
  std::array<CVMetalTextureRef,2> refs{};
  id<MTLTexture> y=nil,uv=nil;
  id<MTLCommandBuffer> commands=nil;
  bool recorded=false;
  Prepared()=default;
  Prepared(const Prepared&)=delete;
  Prepared& operator=(const Prepared&)=delete;
  ~Prepared(){for(auto ref:refs)if(ref)CFRelease(ref);if(output)CVPixelBufferRelease(output);}
  CVPixelBufferRef finish(id<MTLCommandBuffer> cb){
   if(!recorded||commands!=cb||cb.status!=MTLCommandBufferStatusCompleted||!output)return nullptr;
   auto p=output;output=nullptr;return p;
  }
 };
 id<MTLFence> fence(id<MTLDevice> device){
  if(!pool||device!=dev)return nil;
  if(!compositionFence)compositionFence=[dev newFence];
  return compositionFence;
 }
 bool prepare(Prepared& p,id<MTLDevice> device){
  if(!pool||device!=dev||p.output||p.recorded||p.refs[0]||p.refs[1]||!allocate(&p.output))return false;
  CVBufferSetAttachment(p.output,kCVImageBufferColorPrimariesKey,kCVImageBufferColorPrimaries_ITU_R_709_2,kCVAttachmentMode_ShouldPropagate);
  CVBufferSetAttachment(p.output,kCVImageBufferTransferFunctionKey,kCVImageBufferTransferFunction_ITU_R_709_2,kCVAttachmentMode_ShouldPropagate);
  CVBufferSetAttachment(p.output,kCVImageBufferYCbCrMatrixKey,kCVImageBufferYCbCrMatrix_ITU_R_709_2,kCVAttachmentMode_ShouldPropagate);
  if(CVMetalTextureCacheCreateTextureFromImage(kCFAllocatorDefault,cache,p.output,nullptr,MTLPixelFormatR8Unorm,width,height,0,&p.refs[0])!=kCVReturnSuccess||
     CVMetalTextureCacheCreateTextureFromImage(kCFAllocatorDefault,cache,p.output,nullptr,MTLPixelFormatRG8Unorm,width/2,height/2,1,&p.refs[1])!=kCVReturnSuccess)return false;
  p.y=CVMetalTextureGetTexture(p.refs[0]);p.uv=CVMetalTextureGetTexture(p.refs[1]);
  return p.y&&p.uv;
 }
 bool record(Prepared& p,id<MTLCommandBuffer> cb,id<MTLTexture> in,id<MTLFence> dependency){
  if(!p.output||!p.y||!p.uv||p.recorded||!cb||cb.commandQueue.device!=dev||!dependency||dependency!=compositionFence||
     !in||in.device!=dev||in.pixelFormat!=MTLPixelFormatBGRA8Unorm||in.width!=width||in.height!=height)return false;
  auto enc=[cb computeCommandEncoder];if(!enc)return false;
  [enc waitForFence:dependency];
  [enc setComputePipelineState:pipeline];[enc setTexture:in atIndex:0];[enc setTexture:p.y atIndex:1];[enc setTexture:p.uv atIndex:2];
  [enc dispatchThreads:MTLSizeMake(width/2,height/2,1) threadsPerThreadgroup:MTLSizeMake(16,8,1)];
  [enc endEncoding];
  p.commands=cb;p.recorded=true;return true;
 }
 ~PrivateNV12(){if(cache){CVMetalTextureCacheFlush(cache,0);CFRelease(cache);}if(pool)CFRelease(pool);}
 PrivateNV12()=default;
 PrivateNV12(const PrivateNV12&)=delete;
 PrivateNV12& operator=(const PrivateNV12&)=delete;
 bool setup(unsigned w,unsigned h){
  @autoreleasepool {
   if(pool)return width==w&&height==h;
   if(w!=2944||h!=1472)return false;
   dev=MTLCreateSystemDefaultDevice();queue=[dev newCommandQueue];if(!queue)return false;
   NSError* error=nil;
   const char* source=R"METAL(
#include <metal_stdlib>
using namespace metal;
kernel void convert(texture2d<float,access::read> src [[texture(0)]],
 texture2d<float,access::write> y [[texture(1)]],
 texture2d<float,access::write> uv [[texture(2)]],uint2 p [[thread_position_in_grid]]) {
 if(p.x>=uv.get_width()||p.y>=uv.get_height())return;
 uint2 b=p*2;float3 a=float3(0);
 for(uint j=0;j<2;j++)for(uint i=0;i<2;i++){
  uint2 q=b+uint2(i,j);float3 c=src.read(q).rgb;a+=c;
  float code=clamp(round(16.0+219.0*dot(c,float3(.2126,.7152,.0722))),16.0,235.0);
  y.write(float4(code/255.0,0,0,1),q);
 }
 a*=.25;
 float cb=clamp(round(128.0+224.0*dot(a,float3(-.114572,-.385428,.5))),16.0,240.0);
 float cr=clamp(round(128.0+224.0*dot(a,float3(.5,-.454153,-.045847))),16.0,240.0);
 uv.write(float4(cb/255.0,cr/255.0,0,1),p);
}
)METAL";
   NSString* shader=[NSString stringWithUTF8String:source];
   id<MTLLibrary> lib=[dev newLibraryWithSource:shader options:nil error:&error];
   if(!lib){fprintf(stderr,"NV12 shader %s\n",error.localizedDescription.UTF8String);return false;}
   auto f=[lib newFunctionWithName:@"convert"];
   pipeline=[dev newComputePipelineStateWithFunction:f error:&error];
   if(!pipeline){fprintf(stderr,"NV12 pipeline %s\n",error.localizedDescription.UTF8String);return false;}
   if(CVMetalTextureCacheCreate(kCFAllocatorDefault,nullptr,dev,nullptr,&cache)!=kCVReturnSuccess)return false;
   NSDictionary* attrs=@{(id)kCVPixelBufferPixelFormatTypeKey:@(kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange),(id)kCVPixelBufferWidthKey:@(w),(id)kCVPixelBufferHeightKey:@(h),(id)kCVPixelBufferIOSurfacePropertiesKey:@{},(id)kCVPixelBufferMetalCompatibilityKey:@YES};
   NSDictionary* pa=@{(id)kCVPixelBufferPoolMinimumBufferCountKey:@(bound)};
   if(CVPixelBufferPoolCreate(kCFAllocatorDefault,(__bridge CFDictionaryRef)pa,(__bridge CFDictionaryRef)attrs,&pool)!=kCVReturnSuccess)return false;
   width=w;height=h;
   // Preallocate distinct surfaces. CoreVideo/VT retain their own buffer
   // references; the threshold prevents unbounded pool growth.
   std::array<CVPixelBufferRef,bound> held{};std::set<IOSurfaceID> ids;
   bool ok=true;
   for(auto& p:held){
    if(!allocate(&p)){ok=false;break;}
    auto surf=CVPixelBufferGetIOSurface(p);
    if(!surf||!ids.insert(IOSurfaceGetID(surf)).second){ok=false;break;}
   }
   for(auto p:held)if(p)CVPixelBufferRelease(p);
   return ok&&ids.size()==bound;
  }
 }
 bool allocate(CVPixelBufferRef* p){
  NSDictionary* aux=@{(id)kCVPixelBufferPoolAllocationThresholdKey:@(bound)};
  return CVPixelBufferPoolCreatePixelBufferWithAuxAttributes(kCFAllocatorDefault,pool,(__bridge CFDictionaryRef)aux,p)==kCVReturnSuccess&&*p;
 }
 CVPixelBufferRef convert(CVPixelBufferRef src,Timing& timing){
  const auto start=now();
  @autoreleasepool{
   if(!pool||!src||CVPixelBufferGetWidth(src)!=width||CVPixelBufferGetHeight(src)!=height||CVPixelBufferGetPixelFormatType(src)!=kCVPixelFormatType_32BGRA||!CVPixelBufferGetIOSurface(src))return nullptr;
   CVPixelBufferRef out=nullptr;if(!allocate(&out))return nullptr;
   CVBufferSetAttachment(out,kCVImageBufferColorPrimariesKey,kCVImageBufferColorPrimaries_ITU_R_709_2,kCVAttachmentMode_ShouldPropagate);
   CVBufferSetAttachment(out,kCVImageBufferTransferFunctionKey,kCVImageBufferTransferFunction_ITU_R_709_2,kCVAttachmentMode_ShouldPropagate);
   CVBufferSetAttachment(out,kCVImageBufferYCbCrMatrixKey,kCVImageBufferYCbCrMatrix_ITU_R_709_2,kCVAttachmentMode_ShouldPropagate);
   struct Views {std::array<CVMetalTextureRef,3> v{};~Views(){for(auto x:v)if(x)CFRelease(x);}} refs;
   auto view=[&](unsigned i,CVPixelBufferRef buf,MTLPixelFormat fmt,size_t w,size_t h,size_t plane){
    if(CVMetalTextureCacheCreateTextureFromImage(kCFAllocatorDefault,cache,buf,nullptr,fmt,w,h,plane,&refs.v[i])!=kCVReturnSuccess)return (id<MTLTexture>)nil;
    return CVMetalTextureGetTexture(refs.v[i]);
   };
   auto in=view(0,src,MTLPixelFormatBGRA8Unorm,width,height,0);
   auto y=view(1,out,MTLPixelFormatR8Unorm,width,height,0);
   auto uv=view(2,out,MTLPixelFormatRG8Unorm,width/2,height/2,1);
   if(!in||!y||!uv){CVPixelBufferRelease(out);return nullptr;}
   auto cb=[queue commandBuffer];auto enc=[cb computeCommandEncoder];
   if(!cb||!enc){CVPixelBufferRelease(out);return nullptr;}
   [enc setComputePipelineState:pipeline];[enc setTexture:in atIndex:0];[enc setTexture:y atIndex:1];[enc setTexture:uv atIndex:2];
   [enc dispatchThreads:MTLSizeMake(width/2,height/2,1) threadsPerThreadgroup:MTLSizeMake(16,8,1)];
   [enc endEncoding];const auto before=now();[cb commit];const auto returned=now();[cb waitUntilCompleted];const auto wake=now();
   timing.phase=GPUPhase::capture(cb,before,returned,wake);
   if(cb.status!=MTLCommandBufferStatusCompleted){fprintf(stderr,"NV12 command failed %s\n",cb.error.localizedDescription.UTF8String);CVPixelBufferRelease(out);return nullptr;}
   timing.gpu=(cb.GPUEndTime-cb.GPUStartTime)*1000;
   timing.wall=(now()-start)/1e6;
   return out;
  }
 }
};
