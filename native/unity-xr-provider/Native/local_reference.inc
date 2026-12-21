// Opt-in in-process diagnostic using the same Unity XR scene. No daemon,
// OpenXR calls, shared surfaces across processes, or physical scanout.
#import <CoreGraphics/CoreGraphics.h>
#import <ImageIO/ImageIO.h>
#import <mach/mach_time.h>
#include <algorithm>
#include <array>
#include <memory>

namespace local_reference {
NSString* const shader=@R"(
#include <metal_stdlib>
using namespace metal;
struct V { float4 position [[position]]; };
struct Params {
 float4 fov[2]; // left/right/up/down, tangent space
 float4 rotation;
 uint2 size; uint2 pad;
};
vertex V vertex_main(uint i [[vertex_id]]) {
 float2 p=float2((i<<1)&2,i&2);
 return V{float4(p*2-1,0,1)};
}
float3 linearize(float3 c) {
 return select(pow((c+0.055)/1.055,float3(2.4)),c/12.92,c<=float3(0.04045));
}
float2 eyeUV(V in,constant Params& p,thread uint& eye) {
 float ew=float(p.size.x)/2.0;
 eye=in.position.x>=ew?1:0;
 return float2((in.position.x-float(eye)*ew)/ew,in.position.y/float(p.size.y));
}
float3 rotate(float4 q,float3 v){return v+2.0*cross(q.xyz,cross(q.xyz,v)+q.w*v);}
float2 warpedUV(float2 uv,float4 f,float4 q) {
 float3 ray=rotate(q,float3(mix(f.x,f.y,uv.x),mix(f.z,f.w,uv.y),-1));
 if(ray.z>=-0.00001)return float2(-1);
 float2 a=ray.xy/-ray.z;
 return float2((a.x-f.x)/(f.y-f.x),(a.y-f.z)/(f.w-f.z));
}
fragment float4 compose_main(V in [[stage_in]],texture2d<float> left [[texture(0)]],
 texture2d<float> right [[texture(1)]],constant Params& p [[buffer(0)]]) {
 constexpr sampler s(coord::normalized,filter::linear,address::clamp_to_edge);
 uint eye;float2 uv=eyeUV(in,p,eye);
 return float4(linearize(eye?right.sample(s,uv).rgb:left.sample(s,uv).rgb),1);
}
fragment float4 warp_main(V in [[stage_in]],texture2d<float> stereo [[texture(0)]],
 constant Params& p [[buffer(0)]]) {
 constexpr sampler s(coord::normalized,filter::linear,address::clamp_to_edge);
 uint eye;float2 uv=eyeUV(in,p,eye);
 uv=warpedUV(uv,p.fov[eye],p.rotation);
 if(any(uv<0.0)||any(uv>1.0))return float4(0,0,0,1);
 float2 halfPixel=float2(1.0/float(p.size.x),0.5/float(p.size.y));
 uv=clamp(uv,halfPixel,1.0-halfPixel);
 return float4(stereo.sample(s,float2((uv.x+float(eye))*0.5,uv.y)).rgb,1);
}
fragment float4 fused_main(V in [[stage_in]],texture2d<float> left [[texture(0)]],
 texture2d<float> right [[texture(1)]],constant Params& p [[buffer(0)]]) {
 constexpr sampler s(coord::normalized,filter::linear,address::clamp_to_edge);
 uint eye;float2 uv=eyeUV(in,p,eye);
 uv=warpedUV(uv,p.fov[eye],p.rotation);
 if(any(uv<0.0)||any(uv>1.0))return float4(0,0,0,1);
 return float4(linearize(eye?right.sample(s,uv).rgb:left.sample(s,uv).rgb),1);
}
)";
struct alignas(16) Params { float fov[2][4],rotation[4];uint32_t size[2],pad[2]; };
static_assert(sizeof(Params)==64);
static int64_t ns(){return (int64_t)clock_gettime_nsec_np(CLOCK_UPTIME_RAW);}
static double ms(int64_t delta){return delta/1e6;}
struct Record {
 int64_t target=0,wake=0,submit=0,complete=0;
 double gpu=-1,appGpu=-1,leaseWait=0,record=0;
 int error=0;uint64_t skipped=0;
};
struct Slot {
 id<MTLTexture> eye[2]{nil,nil};
 id<MTLTexture> intermediate=nil, output=nil;
 id<MTLCommandBuffer> last=nil;
};
struct State {
 int w=0,h=0;bool fused=false;
 id<MTLCommandQueue> queue=nil;
 id<MTLRenderPipelineState> compose=nil,warp=nil,fuse=nil;
 std::array<Slot,3> slots;
 std::array<Record,4096> records{};
 int frame=0;int64_t period=12500000,epoch=0,next=0,target=0;
 int64_t active=0,wake=0;
 int slot=0;bool pending=false;
 Params params{};
 mach_timebase_info_data_t tb{};
 double leaseWait=0;uint64_t skipped=0;
};
static std::unique_ptr<State> state;
static bool writePNG(id<MTLTexture> t,const char* path){
 if(!t||!path||!*path)return false;
 const size_t w=t.width,h=t.height,stride=w*4;
 std::vector<uint8_t> pixels(stride*h);
 [t getBytes:pixels.data() bytesPerRow:stride fromRegion:MTLRegionMake2D(0,0,w,h) mipmapLevel:0];
 CGColorSpaceRef space=CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
 CGContextRef c=CGBitmapContextCreate(pixels.data(),w,h,8,stride,space,
    kCGImageAlphaNoneSkipFirst|kCGBitmapByteOrder32Little);
 CGImageRef image=c?CGBitmapContextCreateImage(c):nullptr;
 NSURL* url=[NSURL fileURLWithPath:[NSString stringWithUTF8String:path]];
 auto dest=CGImageDestinationCreateWithURL((__bridge CFURLRef)url,CFSTR("public.png"),1,nullptr);
 bool ok=false;
 if(dest&&image){CGImageDestinationAddImage(dest,image,nullptr);ok=CGImageDestinationFinalize(dest);}
 if(dest)CFRelease(dest);if(image)CGImageRelease(image);if(c)CGContextRelease(c);if(space)CGColorSpaceRelease(space);
 return ok;
}
static id<MTLTexture> makeTexture(id<MTLDevice> dev,int w,int h,MTLPixelFormat fmt,MTLStorageMode storage){
 auto d=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:fmt width:w height:h mipmapped:NO];
 d.usage=MTLTextureUsageRenderTarget|MTLTextureUsageShaderRead;
 d.storageMode=storage;
 return [dev newTextureWithDescriptor:d];
}
static id<MTLRenderPipelineState> makePipeline(id<MTLDevice> dev,id<MTLLibrary> lib,NSString* frag){
 auto d=[MTLRenderPipelineDescriptor new];
 d.vertexFunction=[lib newFunctionWithName:@"vertex_main"];d.fragmentFunction=[lib newFunctionWithName:frag];
 d.colorAttachments[0].pixelFormat=MTLPixelFormatBGRA8Unorm_sRGB;
 NSError* error=nil;
 auto p=[dev newRenderPipelineStateWithDescriptor:d error:&error];
 if(!p)std::fprintf(stderr,"MVR local pipeline failed: %s\n",error.localizedDescription.UTF8String);
 return p;
}
static bool start(UnitySubsystemHandle handle,int w,int h,bool fused){
 state=std::make_unique<State>();
 auto& s=*state;s.w=w;s.h=h;s.fused=fused;s.queue=unityMetal->CommandQueue();
 auto dev=s.queue.device;
 if(!dev||mach_timebase_info(&s.tb)!=KERN_SUCCESS||!s.tb.numer||!s.tb.denom)return false;
 NSError* err=nil;auto lib=[dev newLibraryWithSource:shader options:nil error:&err];
 if(!lib){std::fprintf(stderr,"MVR local shader: %s\n",err.localizedDescription.UTF8String);return false;}
 s.compose=makePipeline(dev,lib,@"compose_main");s.warp=makePipeline(dev,lib,@"warp_main");s.fuse=makePipeline(dev,lib,@"fused_main");
 if(!s.compose||!s.warp||!s.fuse)return false;
 for(auto& slot:s.slots){
  for(int e=0;e<2;++e){
   slot.eye[e]=makeTexture(dev,w,h,MTLPixelFormatRGBA8Unorm,MTLStorageModeShared);
   if(!slot.eye[e])return false;
   UnityXRRenderTextureDesc d{};
   d.colorFormat=kUnityXRRenderTextureFormatRGBA32;
   d.color.nativePtr=(__bridge void*)slot.eye[e];
   d.depthFormat=kUnityXRDepthTextureFormat24bitOrGreater;
   d.width=w;d.height=h;d.textureArrayLength=1;
   d.flags=kUnityXRRenderTextureFlagsLockedWidthHeight|kUnityXRRenderTextureFlagsUVDirectionTopToBottom;
   UnityXRRenderTextureId id=0;
   if(display->CreateTexture(handle,&d,&id)!=ok||!id)return false;
   ids[e].push_back(id);++wrappedCount;
  }
  if(!fused)slot.intermediate=makeTexture(dev,w*2,h,MTLPixelFormatBGRA8Unorm_sRGB,MTLStorageModePrivate);
  slot.output=makeTexture(dev,w*2,h,MTLPixelFormatBGRA8Unorm_sRGB,MTLStorageModeShared);
  if(!slot.output||(!fused&&!slot.intermediate))return false;
 }
 s.params.size[0]=w*2;s.params.size[1]=h;
 const float angles[2][4]={{-.942f,.698f,.768f,-.960f},{-.698f,.942f,.768f,-.960f}};
 for(int e=0;e<2;e++)for(int j=0;j<4;j++)s.params.fov[e][j]=std::tan(angles[e][j]);
 s.period=(int64_t)(1e9/envInt("MVR_LIVE_HZ",80,30,144));
 s.epoch=ns();s.next=s.epoch+s.period;
 std::fprintf(stderr,"MVR local reference %s: three preallocated slots, no OpenXR or IPC\n",fused?"fused":"two-pass");
 return true;
}
static void sleepTo(State& s,int64_t target){
 for(;;){
  int64_t delta=target-ns();if(delta<=0)return;
  uint64_t ticks=(static_cast<__uint128_t>(delta)*s.tb.denom+s.tb.numer-1)/s.tb.numer;
  if(mach_wait_until(mach_absolute_time()+ticks)!=KERN_SUCCESS)std::this_thread::sleep_for(std::chrono::microseconds(100));
 }
}
static float yaw(float t){return .35f*std::sin(t*6.28318530718f*.2f);}
static bool populate(UnityXRNextFrameDesc* next){
 auto& s=*state;if(!next||s.pending||s.frame>=4096)return false;
 *next={};next->mirrorBlitMode=kUnityXRMirrorBlitNone;
 auto now=ns();uint64_t skipped=0;
 if(s.next<now){
  skipped=(now-s.next)/s.period+1;s.next+=skipped*s.period;
 }
 auto before=ns();
 sleepTo(s,s.next);
 s.wake=ns();s.target=s.next+s.period;s.next+=s.period;s.active=s.wake;
 s.slot=s.frame%3;auto& slot=s.slots[s.slot];
 auto leaseBegin=ns();
 if(slot.last){[slot.last waitUntilCompleted];if(slot.last.status!=MTLCommandBufferStatusCompleted)return false;slot.last=nil;}
 s.leaseWait=ms(ns()-leaseBegin);
 s.skipped=skipped;
 auto t=(float)((s.target-s.epoch)/1e9);
 auto angle=yaw(t);
 // Same simulated Index eye FOV and IPD; local origin is initial head
 // position. Full eye pose is supplied as in the existing diagnostic.
 for(int e=0;e<2;e++){
  auto& pass=next->renderPasses[e];pass.textureId=ids[e][s.slot];pass.cullingPassIndex=e;pass.renderParamsCount=1;
  auto& p=pass.renderParams[0];float offset=(e?1:-1)*.0315f;
  p.deviceAnchorToEyePose.position={offset*std::cos(angle),.01f*std::sin(t*3.14159265f),offset*std::sin(angle)};
  p.deviceAnchorToEyePose.rotation={0,-std::sin(angle*.5f),0,std::cos(angle*.5f)};
  p.projection.type=kUnityXRProjectionTypeHalfAngles;
  auto f=s.params.fov[e];p.projection.data.halfAngles={f[0],f[1],f[2],f[3]};p.viewportRect={0,0,1,1};
  next->cullingPasses[e].deviceAnchorToCullingPose=p.deviceAnchorToEyePose;
  next->cullingPasses[e].projection=p.projection;
 }
 // Simulate a small late pose correction (6 ms additional prediction).
 // The local path is a throughput reference, not a physical timewarp scheduler.
 float delta=yaw(t+.006f)-angle;
 s.params.rotation[0]=s.params.rotation[2]=0;
 s.params.rotation[1]=std::sin(delta*.5f);s.params.rotation[3]=std::cos(delta*.5f);
 s.pending=true;next->renderPassesCount=2;
 waitMs=ms(s.wake-before);
 return true;
}
static bool encode(id<MTLCommandBuffer> cb,id<MTLRenderPipelineState> pipeline,id<MTLTexture> out,
 id<MTLTexture> left,id<MTLTexture> right,const Params& p){
 auto pass=[MTLRenderPassDescriptor renderPassDescriptor];pass.colorAttachments[0].texture=out;
 pass.colorAttachments[0].loadAction=MTLLoadActionDontCare;pass.colorAttachments[0].storeAction=MTLStoreActionStore;
 auto e=[cb renderCommandEncoderWithDescriptor:pass];if(!e)return false;
 [e setRenderPipelineState:pipeline];[e setFragmentTexture:left atIndex:0];
 if(right)[e setFragmentTexture:right atIndex:1];
 [e setFragmentBytes:&p length:sizeof(p) atIndex:0];
 [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];[e endEncoding];return true;
}
static bool submit(){
 auto& s=*state;if(!s.pending)return true;
 if(unityMetal->CommandQueue()!=s.queue)return false;
 auto& slot=s.slots[s.slot];auto* row=&s.records[s.frame];
 row->target=s.target;row->wake=s.wake;row->leaseWait=s.leaseWait;row->skipped=s.skipped;
 unityMetal->EndCurrentCommandEncoder();
 auto unityCB=unityMetal->CommitCurrentCommandBuffer();
 auto cb=[s.queue commandBuffer];if(!cb)return false;
 cb.label=s.fused?@"MVR local fused":@"MVR local two-pass";
 if(s.fused){
  if(!encode(cb,s.fuse,slot.output,slot.eye[0],slot.eye[1],s.params))return false;
 }else{
  if(!encode(cb,s.compose,slot.intermediate,slot.eye[0],slot.eye[1],s.params)||
     !encode(cb,s.warp,slot.output,slot.intermediate,nil,s.params))return false;
 }
 // Queue ordering makes the two Unity render targets safe to sample.
 // Completion handler writes to stable storage; no per-frame CPU wait.
 [cb addCompletedHandler:^(id<MTLCommandBuffer> finished){
  row->complete=ns();
  double begin=finished.GPUStartTime,end=finished.GPUEndTime;
  if(begin>0&&end>=begin)row->gpu=(end-begin)*1000;
  if(unityCB){
   double a=unityCB.GPUStartTime,b=unityCB.GPUEndTime;
   if(a>0&&b>=a)row->appGpu=(b-a)*1000;
   if(unityCB.status!=MTLCommandBufferStatusCompleted)row->error=1;
  }
  if(finished.status!=MTLCommandBufferStatusCompleted)row->error=1;
  if(row->error)errors.fetch_add(1);
 }];
 row->submit=ns();row->record=ms(row->submit-s.active);
 slot.last=cb;[cb commit];
 s.pending=false;++s.frame;framesSubmitted.fetch_add(1);
 return true;
}
static void drainAndSave(){
 if(!state)return;
 auto& s=*state;
 for(auto& slot:s.slots)if(slot.last)[slot.last waitUntilCompleted];
 if(const char* path=std::getenv("MVR_LOCAL_TRACE");path&&*path){
  FILE* f=std::fopen(path,"w");if(!f)errors.fetch_add(1);
  else{
   std::fprintf(f,"frame,target_ns,wake_ns,submit_ns,complete_ns,compositor_gpu_ms,unity_cb_gpu_ms,lease_wait_ms,record_ms,skipped,error\n");
   for(int i=0;i<s.frame;i++){
    auto& r=s.records[i];
    std::fprintf(f,"%d,%lld,%lld,%lld,%lld,%.6f,%.6f,%.6f,%.6f,%llu,%d\n",i+1,
      (long long)r.target,(long long)r.wake,(long long)r.submit,(long long)r.complete,
      r.gpu,r.appGpu,r.leaseWait,r.record,(unsigned long long)r.skipped,r.error);
   }
   std::fclose(f);
  }
 }
 if(s.frame>0)if(auto path=std::getenv("MVR_LOCAL_SNAPSHOT");path&&*path){
  bool saved=writePNG(s.slots[(s.frame-1)%3].output,path);
  std::fprintf(stderr,"MVR local snapshot %s\n",saved?"written":"failed");
  if(!saved)errors.fetch_add(1);
 }
}
}
