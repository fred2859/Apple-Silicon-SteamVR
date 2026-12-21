#pragma once
#import <Metal/Metal.h>
#include "DashboardFocus.hpp"
#include "compositor.h"
#include <simd/simd.h>
namespace mvridle {
using namespace metalvr;
constexpr uint32_t Eye=1472;
inline bool validFov(mvr_fov f){
 return std::isfinite(f.left)&&std::isfinite(f.right)&&std::isfinite(f.up)&&std::isfinite(f.down)&&
  f.left> -1.55f&&f.left<0&&f.right>0&&f.right<1.55f&&f.down> -1.55f&&f.down<0&&f.up>0&&f.up<1.55f;
}
inline bool validTracking(const mvr_tracking_response& r){
 if(!(r.flags&MVR_TRACKING_HMD_CONNECTED)||!(r.flags&MVR_TRACKING_HEAD_VALID)||!r.sample_id||r.time_ns<=0||!mvrdb::validPose(r.head))return false;
 for(auto& v:r.views)if(!mvrdb::validPose(v.pose)||!validFov(v.fov))return false;
 return true;
}
static const char* shaderSource=R"METAL(
#include <metal_stdlib>
using namespace metal;
struct Uniforms {float4 orientation;float4 origin;float4 tangents;float4 state;};
struct Vertex {float4 pos [[position]];float2 uv;};
vertex Vertex envVertex(uint i [[vertex_id]]){
 float2 p[4]={{-1,-1},{1,-1},{-1,1},{1,1}};
 return {float4(p[i],0,1),float2(p[i].x*.5+.5,.5-p[i].y*.5)};
}
float3 rotateVector(float4 q,float3 v){return v+2*q.w*cross(q.xyz,v)+2*cross(q.xyz,cross(q.xyz,v));}
fragment float4 envFragment(Vertex in [[stage_in]],constant Uniforms& u [[buffer(0)]]){
 if(u.state.y<.5||u.state.x<=0)return float4(0,0,0,1);
 float2 uv=in.uv;
 float3 ray=normalize(rotateVector(u.orientation,float3(mix(u.tangents.x,u.tangents.y,uv.x),mix(u.tangents.z,u.tangents.w,uv.y),-1)));
 float y=ray.y;
 float horizon=exp(-abs(y)*12.0);
 float3 sky=mix(float3(.009,.018,.047),float3(.018,.055,.145),horizon);
 // Original diagnostic design, not Valve's proprietary skybox or chaperone.
 float ribbon=exp(-pow((y-.12)*9.0,2.0))*(.5+.5*cos(atan2(ray.x,-ray.z)*3.0+.7));
 sky+=float3(.006,.019,.041)*ribbon;
 if(y<-.002&&u.origin.y>0){
  float t=-u.origin.y/y;
  float2 p=u.origin.xz+ray.xz*t;
  float2 q=abs(fract(p/.5+.5)-.5)*.5;
  float distance=min(q.x,q.y);
  float width=clamp(fwidth(p.x)+fwidth(p.y),.008,.12);
  float grid=1-smoothstep(width*.25,width,distance);
  float2 major=abs(fract(p/2.0+.5)-.5)*2.0;
  float heavy=1-smoothstep(width*.25,width,min(major.x,major.y));
  float radius=length(p);
  float ring=1-smoothstep(width*.3,width,abs(fract(radius/2.0+.5)-.5)*2.0);
  float fog=exp(-t*.067);
  float3 floorColor=float3(.008,.017,.034)+(float3(.009,.053,.115)*grid+float3(.012,.095,.185)*heavy+float3(.012,.06,.13)*ring);
  sky=mix(sky,floorColor,fog);
 }
 return float4(clamp(sky*u.state.x,0.0,1.0),1);
}
)METAL";
struct alignas(16) Uniforms{simd_float4 orientation,origin,tangents,state;};
class Renderer {
 id<MTLCommandQueue> q_=nil;
 id<MTLRenderPipelineState> pipeline_=nil;
 id<MTLTexture> eyes_[2]{nil,nil};
 uint64_t draws_=0;
public:
 bool setup(id<MTLDevice> dev){
  if(!dev||pipeline_)return false;
  NSError* error=nil;auto lib=[dev newLibraryWithSource:[NSString stringWithUTF8String:shaderSource] options:nil error:&error];
  if(!lib){fprintf(stderr,"MVR_IDLE_SHADER_FAILED %s\n",error.localizedDescription.UTF8String);return false;}
  auto desc=[MTLRenderPipelineDescriptor new];desc.vertexFunction=[lib newFunctionWithName:@"envVertex"];desc.fragmentFunction=[lib newFunctionWithName:@"envFragment"];
  desc.colorAttachments[0].pixelFormat=MTLPixelFormatRGBA8Unorm_sRGB;
  if(!desc.vertexFunction||!desc.fragmentFunction)return false;
  pipeline_=[dev newRenderPipelineStateWithDescriptor:desc error:&error];q_=[dev newCommandQueue];
  if(!pipeline_||!q_){fprintf(stderr,"MVR_IDLE_PIPELINE_FAILED %s\n",error.localizedDescription.UTF8String);return false;}
  q_.label=@"MetalVR owned idle scene";
  for(auto& eye:eyes_){
   auto td=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm_sRGB width:Eye height:Eye mipmapped:NO];
   td.storageMode=MTLStorageModePrivate;td.usage=MTLTextureUsageRenderTarget|MTLTextureUsageShaderRead;
   eye=[dev newTextureWithDescriptor:td];if(!eye||eye.iosurface)return false;
  }
  return true;
 }
 uint64_t draws()const{return draws_;}
 bool render(const mvr_tracking_response& tracking,float gain,bool valid,ComposeFrame& out){
  if(!pipeline_||!q_||!std::isfinite(gain)||gain<0||gain>1||valid!=validTracking(tracking))return false;
  out={};ComposeLayer layer{};layer.type=MVR_LAYER_PROJECTION;layer.eye_mask=3;
  if(valid)out.head_pose=tracking.head;
  auto cb=[q_ commandBuffer];if(!cb)return false;
  for(int i=0;i<2;i++){
   auto pass=[MTLRenderPassDescriptor renderPassDescriptor];pass.colorAttachments[0].texture=eyes_[i];pass.colorAttachments[0].loadAction=MTLLoadActionClear;
   pass.colorAttachments[0].storeAction=MTLStoreActionStore;pass.colorAttachments[0].clearColor=MTLClearColorMake(0,0,0,1);
   auto e=[cb renderCommandEncoderWithDescriptor:pass];if(!e)return false;
   Uniforms u{};u.state={gain,valid?1.f:0.f,0,0};
   if(valid){
    auto& v=tracking.views[i];out.eye_pose[i]=v.pose;out.eye_fov[i]=v.fov;
    auto& p=v.pose;
    u.orientation={p.orientation.x,p.orientation.y,p.orientation.z,p.orientation.w};
    u.origin={p.position.x,p.position.y,p.position.z,0};
    u.tangents={tanf(v.fov.left),tanf(v.fov.right),tanf(v.fov.up),tanf(v.fov.down)};
   }
   [e setRenderPipelineState:pipeline_];[e setFragmentBytes:&u length:sizeof(u) atIndex:0];[e drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];[e endEncoding];
   layer.views[i].texture=eyes_[i];layer.views[i].rect={0,0,int32_t(Eye),int32_t(Eye)};
  }
  [cb commit];[cb waitUntilCompleted];
  if(cb.status!=MTLCommandBufferStatusCompleted)return false;
  out.layers.push_back(layer);++draws_;return true;
 }
};
}
