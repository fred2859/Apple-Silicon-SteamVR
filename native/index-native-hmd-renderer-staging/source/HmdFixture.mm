#import <AppKit/AppKit.h>
#import <Metal/Metal.h>
#import <objc/runtime.h>
#include <atomic>
#include <memory>
#include <cstdio>
#include <cmath>
#include <cstring>
#include <chrono>
#include <signal.h>
namespace metalvr {bool g_verbose=false;volatile sig_atomic_t g_snapshot_requested=0;void* indexHmdFixtureCreate(const char*,id<MTLDevice>);bool indexHmdFixtureEncode(void*,id<MTLCommandBuffer>,id<MTLTexture>,bool);void indexHmdFixtureDestroy(void*);}
static const char* calibration=nullptr;
@protocol IndexDevice
-(unsigned long long)vendorID;
-(unsigned long long)productID;
-(BOOL)isAttached;
-(BOOL)isAwake;
@end
@protocol IndexDrawable <MTLDrawable>
-(id<MTLTexture>)texture;
@end
@protocol IndexSession
-(instancetype)initWithDevice:(id)d error:(NSError**)e;
-(BOOL)isValid;
-(BOOL)isDrawableAvailable;
-(CGSize)drawableSize;
-(id<MTLDevice>)metalDevice;
-(id<IndexDrawable>)nextDrawable;
-(NSColorSpace*)drawableColorSpace;
-(void)setDrawableColorSpace:(NSColorSpace*)colorSpace;
-(void)invalidate;
@end
static uint64_t now(){return clock_gettime_nsec_np(CLOCK_UPTIME_RAW);}
static bool abi(Class c,const char* n,const char* e){Method m=c?class_getInstanceMethod(c,sel_registerName(n)):nullptr;return m&&strcmp(method_getTypeEncoding(m),e)==0;}
struct Receipt{
 std::atomic<unsigned> gpu{0},callbacks{0};
 std::atomic<uint64_t> done{0},received{0};
 std::atomic<double> timestamp{0};
};
@interface App : NSObject<NSApplicationDelegate>{
 id<IndexSession> session;
 void* fixture;
 id<MTLDevice> device;
 id<MTLCommandQueue> queue;
 id<IndexDrawable> outstanding;
 id<MTLCommandBuffer> command;
 std::shared_ptr<Receipt> receipt;
 NSTimer* timer;
 uint64_t started,submittedAt,previousReceipt;
 unsigned attempts,nilDrawables,unavailable,submitted,completed,calibrated,black;
 bool stopping;
 int result;
}
-(void)finish:(int)r;
-(void)tick:(NSTimer*)sender;
@property(readonly) int result;
@end
@implementation App
-(int)result{return result;}
-(void)finish:(int)r{
 if(stopping)return;stopping=true;result=r;[timer invalidate];timer=nil;
 printf("SUMMARY attempts=%u nil=%u unavailable=%u submitted=%u retired=%u elapsed_ms=%.3f calibrated=%u black=%u optical_verified=0\n",attempts,nilDrawables,unavailable,submitted,completed,started?double(now()-started)/1e6:0,calibrated,black);
 if(session){[session invalidate];session=nil;puts("SESSION invalidated");}
 outstanding=nil;command=nil;receipt.reset();queue=nil;device=nil;
 if(fixture){metalvr::indexHmdFixtureDestroy(fixture);fixture=nullptr;}
 fflush(stdout);[NSApp stop:nil];
 [NSApp postEvent:[NSEvent otherEventWithType:NSEventTypeApplicationDefined location:NSZeroPoint modifierFlags:0 timestamp:0 windowNumber:0 context:nil subtype:0 data1:0 data2:0] atStart:NO];
}
-(void)applicationDidFinishLaunching:(NSNotification*)note{
 dispatch_after(dispatch_time(DISPATCH_TIME_NOW,250*NSEC_PER_MSEC),dispatch_get_main_queue(),^{
 @try {
  Class dc=objc_lookUpClass("NSHMDDevice"),sc=objc_lookUpClass("NSHMDMetalSession"),dr=objc_lookUpClass("NSHMDMetalSessionDrawable");
  if(!dc||!sc||!dr||!abi(sc,"initWithDevice:error:","@32@0:8@16^@24")||!abi(sc,"nextDrawable","@16@0:8")||!abi(dr,"texture","@16@0:8")||!abi(dr,"addPresentedHandler:","v24@0:8@?16")){[self finish:2];return;}
  id list=[(id)dc performSelector:@selector(devices)];
  if((![list isKindOfClass:NSArray.class]&&![list isKindOfClass:NSSet.class])||[list count]!=1){[self finish:3];return;}
  id<IndexDevice> d=nil;for(id x in list)d=x;
  if(![(id)d isKindOfClass:dc]||d.vendorID!=0x5996||d.productID!=0x91a8||!d.isAttached||!d.isAwake){[self finish:4];return;}
  NSError* err=nil;session=[(id<IndexSession>)[sc alloc] initWithDevice:d error:&err];
  if(!session){printf("SESSION_FAIL code=%ld\n",(long)err.code);[self finish:5];return;}
  auto size=session.drawableSize;device=session.metalDevice;
  if(!session.isValid||!device||size.width!=2880||size.height!=1600){[self finish:6];return;}
  queue=[device newCommandQueue];if(!queue){[self finish:7];return;}
  // Set the normal session-local colour space explicitly, verify its exact
  // ICC profile. No display-wide setting or profile is altered.
  if(!abi(sc,"drawableColorSpace","@16@0:8")||!abi(sc,"setDrawableColorSpace:","v24@0:8@16")){[self finish:18];return;}
  NSColorSpace* srgb=NSColorSpace.sRGBColorSpace;
  [session setDrawableColorSpace:srgb];
  NSColorSpace* actual=session.drawableColorSpace;
  NSData* wanted=srgb.ICCProfileData,*got=actual.ICCProfileData;
  bool colourOK=wanted.length>0&&[wanted isEqualToData:got];
  printf("COLORSPACE verified_srgb=%d icc_bytes=%lu\n",int(colourOK),(unsigned long)got.length);fflush(stdout);
  if(!colourOK){[self finish:19];return;}
  fixture=metalvr::indexHmdFixtureCreate(calibration,device);
  if(!fixture){[self finish:20];return;}
  printf("SESSION valid=1 actual_app_loop=%d size=2880x1600 calibrated_fixture=1 no_physical_tracking=1\n",int(NSApp.running));fflush(stdout);
  started=now();timer=[NSTimer scheduledTimerWithTimeInterval:.016 target:self selector:@selector(tick:) userInfo:nil repeats:YES];
 }@catch(NSException* e){printf("INIT_EXCEPTION %s\n",e.name.UTF8String);[self finish:8];}
 });
}
-(void)tick:(NSTimer*)sender{@autoreleasepool{
 if(stopping)return;
 @try{
  uint64_t t=now();
  if(receipt){
   unsigned g=receipt->gpu.load(),c=receipt->callbacks.load();
   if(g&&g!=MTLCommandBufferStatusCompleted){printf("GPU_FAIL status=%u\n",g);[self finish:9];return;}
   if(g==MTLCommandBufferStatusCompleted&&c){
    auto at=receipt->received.load(),done=receipt->done.load();auto ts=receipt->timestamp.load();
    printf("RETIRE frame=%u gpu_complete=1 callbacks=%u presented=%.9f host_submit=%llu host_gpu_done=%llu host_callback=%llu callback_interval_ms=%.6f\n",submitted,c,ts,(unsigned long long)submittedAt,(unsigned long long)done,(unsigned long long)at,previousReceipt?double(at-previousReceipt)/1e6:0);fflush(stdout);
    if(c!=1||!std::isfinite(ts)||ts<=0||at<submittedAt||done<submittedAt){[self finish:10];return;}
    previousReceipt=at;++completed;
    // Release every lease before leaving this callback. Next request only
    // on a later top-level run-loop tick (no nested run-loop pumping).
    outstanding=nil;command=nil;receipt.reset();
    if(completed==12){[self finish:0];return;}return;
   }
   if(t-submittedAt>1000000000ull){puts("RETIRE timeout");[self finish:11];}return;
  }
  if(t-started>4000000000ull||attempts>=100){[self finish:12];return;}
  if(!session.isValid){[self finish:13];return;}
  if(!session.isDrawableAvailable){++unavailable;return;}
  ++attempts;
  id<IndexDrawable> draw=[session nextDrawable];
  if(!draw){
    ++nilDrawables;if(nilDrawables<=5||nilDrawables%10==0)printf("NIL attempt=%u completed=%u\n",attempts,completed);
    fflush(stdout);return;
  }
  if(![(id)draw conformsToProtocol:@protocol(MTLDrawable)]||![(id)draw respondsToSelector:@selector(texture)]){[self finish:14];return;}
  auto tex=draw.texture;
  if(!tex||tex.device!=device||tex.width!=2880||tex.height!=1600||tex.pixelFormat!=MTLPixelFormatBGRA8Unorm||tex.sampleCount!=1){[self finish:15];return;}
  auto cb=[queue commandBuffer];
  bool isBlack=submitted>=10;
  if(!metalvr::indexHmdFixtureEncode(fixture,cb,tex,isBlack)){[self finish:16];return;}
  printf("RENDER frame=%u calibrated=%d black=%d\n",submitted+1,int(!isBlack),int(isBlack));
  if(isBlack)++black;else ++calibrated;
  auto r=std::make_shared<Receipt>();
  [draw addPresentedHandler:^(id<MTLDrawable> x){r->timestamp.store(x.presentedTime);r->received.store(now());r->callbacks.fetch_add(1);}];
  [cb addCompletedHandler:^(id<MTLCommandBuffer> x){r->done.store(now());r->gpu.store(unsigned(x.status));}];
  outstanding=draw;command=cb;receipt=r;submittedAt=now();++submitted;
  printf("SUBMIT frame=%u attempt=%u drawable_id=%llu\n",submitted,attempts,(unsigned long long)draw.drawableID);fflush(stdout);
  [cb presentDrawable:draw];[cb commit];
 }@catch(NSException* e){printf("TICK_EXCEPTION %s\n",e.name.UTF8String);[self finish:17];}
}}
@end
int main(int argc,char**argv){@autoreleasepool{if(argc!=2)return 1;calibration=argv[1];[NSApplication sharedApplication];[NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];App* a=[App new];NSApp.delegate=a;[NSApp run];printf("APP stopped result=%d\n",a.result);return a.result;}}
