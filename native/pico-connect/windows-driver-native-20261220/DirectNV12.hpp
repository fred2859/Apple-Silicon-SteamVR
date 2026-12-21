#pragma once
#include <memory>
#include <functional>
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
namespace pico::native_bridge {
class DirectNV12 {
 id<MTLDevice> dev=nil;

 id<MTLComputePipelineState> pipeline=nil;

 CVMetalTextureCacheRef cache=nullptr;
 CVPixelBufferPoolRef pool=nullptr;
 unsigned width=0,height=0;
 static constexpr unsigned bound=8;
 bool ready=false;
 struct Pair {
  struct Eye {
   CVPixelBufferRef output=nullptr;
   std::array<CVMetalTextureRef,2> refs{};
   id<MTLTexture> y=nil,uv=nil;
   ~Eye(){for(auto ref:refs)if(ref)CFRelease(ref);if(output)CVPixelBufferRelease(output);}
  } eyes[2];
 };
 bool prepare(Pair::Eye& p){
  if(!allocate(&p.output))return false;
  CVBufferSetAttachment(p.output,kCVImageBufferColorPrimariesKey,kCVImageBufferColorPrimaries_ITU_R_709_2,kCVAttachmentMode_ShouldPropagate);
  CVBufferSetAttachment(p.output,kCVImageBufferTransferFunctionKey,kCVImageBufferTransferFunction_ITU_R_709_2,kCVAttachmentMode_ShouldPropagate);
  CVBufferSetAttachment(p.output,kCVImageBufferYCbCrMatrixKey,kCVImageBufferYCbCrMatrix_ITU_R_709_2,kCVAttachmentMode_ShouldPropagate);
  if(CVMetalTextureCacheCreateTextureFromImage(kCFAllocatorDefault,cache,p.output,nullptr,MTLPixelFormatR8Unorm,width,height,0,&p.refs[0])!=kCVReturnSuccess||
     CVMetalTextureCacheCreateTextureFromImage(kCFAllocatorDefault,cache,p.output,nullptr,MTLPixelFormatRG8Unorm,width/2,height/2,1,&p.refs[1])!=kCVReturnSuccess)return false;
  p.y=CVMetalTextureGetTexture(p.refs[0]);p.uv=CVMetalTextureGetTexture(p.refs[1]);
  return p.y&&p.uv;
 }
public:
 // One serial broker owner. Producer completion precedes consume. Buffers
 // are borrowed during delivery only. Retain them for asynchronous use.
 using Delivery=std::function<void(CVPixelBufferRef,CVPixelBufferRef)>;
 bool stereo(id<MTLCommandBuffer> cb,id<MTLTexture> left,id<MTLTexture> right,Delivery deliver){
  if(!ready||!deliver||!cb||cb.device!=dev||cb.status!=MTLCommandBufferStatusNotEnqueued||
     !left||!right||left==right||(left.iosurface&&left.iosurface==right.iosurface))return false;
  id<MTLTexture> inputs[]={left,right};
  for(auto t:inputs)if(t.device!=dev||t.width!=width||t.height!=height||t.framebufferOnly||
      t.textureType!=MTLTextureType2D||t.pixelFormat!=MTLPixelFormatBGRA8Unorm||
      (t.usage!=MTLTextureUsageUnknown&&!(t.usage&MTLTextureUsageShaderRead)))return false;
  auto pair=std::make_shared<Pair>();
  for(auto& eye:pair->eyes)if(!prepare(eye))return false;
  auto enc=[cb computeCommandEncoder];if(!enc)return false;
  [enc setComputePipelineState:pipeline];
  for(int i=0;i<2;++i){
   auto& p=pair->eyes[i];
   [enc setTexture:inputs[i] atIndex:0];[enc setTexture:p.y atIndex:1];[enc setTexture:p.uv atIndex:2];
   [enc dispatchThreads:MTLSizeMake(width/2,height/2,1) threadsPerThreadgroup:MTLSizeMake(16,8,1)];
  }
  [enc endEncoding];
  [cb addCompletedHandler:^(id<MTLCommandBuffer> done){
   if(done.status==MTLCommandBufferStatusCompleted)deliver(pair->eyes[0].output,pair->eyes[1].output);
   else deliver(nullptr,nullptr);
  }];
  return true;
 }
 ~DirectNV12(){if(cache){CVMetalTextureCacheFlush(cache,0);CFRelease(cache);}if(pool)CFRelease(pool);}
 DirectNV12()=default;
 DirectNV12(const DirectNV12&)=delete;
 DirectNV12& operator=(const DirectNV12&)=delete;
 bool setup(id<MTLDevice> device,unsigned w,unsigned h){
  @autoreleasepool {
   if(dev)return ready&&dev==device&&width==w&&height==h;
   if(!device||w<2||h<2||w>8192||h>8192||(w|h)&1||w*h>16777216)return false;
   dev=device;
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
   ready=ok&&ids.size()==bound;return ready;
  }
 }
private:
 bool allocate(CVPixelBufferRef* p){
  NSDictionary* aux=@{(id)kCVPixelBufferPoolAllocationThresholdKey:@(bound)};
  return CVPixelBufferPoolCreatePixelBufferWithAuxAttributes(kCFAllocatorDefault,pool,(__bridge CFDictionaryRef)aux,p)==kCVReturnSuccess&&*p;
 }
};
}
