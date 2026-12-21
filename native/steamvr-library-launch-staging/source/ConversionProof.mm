#import "NV12.hpp"
#import "compositor.h"
#import <VideoToolbox/VideoToolbox.h>
#include <vector>
#include <mutex>
#include <cstdlib>
constexpr unsigned W=2944,H=1472,N=12;
using RGB=std::array<unsigned,3>;
static void ck(bool x,const char* m){if(!x){fprintf(stderr,"PROOF_FAIL %s\n",m);exit(2);}}
static RGB color(unsigned x,unsigned y,unsigned f){
 // Large flat regions for decoded fidelity, and mixed 2x2 blocks for
 // complete pre-encode validation of chroma subsampling.
 static const RGB palette[]={{0,0,0},{255,255,255},{255,0,0},{0,255,0},{0,0,255},{48,123,201},{194,34,117},{127,127,127}};
 if(y>=H-64)return palette[(x+y+f)%8];
 return palette[(x/(W/8)+y/(H/4)+f)%8];
}
static unsigned code(double x){return unsigned(std::lround(x));}
static std::array<unsigned,3> yuv(RGB p){
 double r=p[0]/255.,g=p[1]/255.,b=p[2]/255.;
 return {code(16+219*(.2126*r+.7152*g+.0722*b)),code(128+224*(-.114572*r-.385428*g+.5*b)),code(128+224*(.5*r-.454153*g-.045847*b))};
}
static CVPixelBufferRef make(unsigned f){
 CVPixelBufferRef p=nullptr;NSDictionary* a=@{(id)kCVPixelBufferIOSurfacePropertiesKey:@{},(id)kCVPixelBufferMetalCompatibilityKey:@YES};
 ck(CVPixelBufferCreate(kCFAllocatorDefault,W,H,kCVPixelFormatType_32BGRA,(__bridge CFDictionaryRef)a,&p)==0,"BGRA allocation");
 ck(CVPixelBufferLockBaseAddress(p,0)==0,"BGRA lock");
 auto data=(uint8_t*)CVPixelBufferGetBaseAddress(p);auto stride=CVPixelBufferGetBytesPerRow(p);
 for(unsigned y=0;y<H;y++)for(unsigned x=0;x<W;x++){auto c=color(x,y,f);auto t=data+y*stride+4*x;t[0]=c[2];t[1]=c[1];t[2]=c[0];t[3]=255;}
 ck(CVPixelBufferUnlockBaseAddress(p,0)==0,"BGRA unlock");return p;
}
static unsigned verify(CVPixelBufferRef p,unsigned f,bool full){
 ck(p&&CVPixelBufferGetWidth(p)==W&&CVPixelBufferGetHeight(p)==H&&CVPixelBufferGetPixelFormatType(p)==kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange&&CVPixelBufferGetPlaneCount(p)==2,"NV12 format");
 ck(CVPixelBufferLockBaseAddress(p,kCVPixelBufferLock_ReadOnly)==0,"NV12 lock");
 auto yb=(const uint8_t*)CVPixelBufferGetBaseAddressOfPlane(p,0),uv=(const uint8_t*)CVPixelBufferGetBaseAddressOfPlane(p,1);
 auto ys=CVPixelBufferGetBytesPerRowOfPlane(p,0),us=CVPixelBufferGetBytesPerRowOfPlane(p,1);
 unsigned worst=0;
 auto diff=[&](unsigned a,unsigned b){worst=std::max(worst,unsigned(abs(int(a)-int(b))));};
 if(full){
  for(unsigned y=0;y<H;y+=2)for(unsigned x=0;x<W;x+=2){
   double r=0,g=0,b=0;
   for(unsigned j=0;j<2;j++)for(unsigned i=0;i<2;i++){auto c=color(x+i,y+j,f);r+=c[0]/1020.;g+=c[1]/1020.;b+=c[2]/1020.;diff(yb[(y+j)*ys+x+i],yuv(c)[0]);}
   diff(uv[y/2*us+x],code(128+224*(-.114572*r-.385428*g+.5*b)));
   diff(uv[y/2*us+x+1],code(128+224*(.5*r-.454153*g-.045847*b)));
  }
 }else{
  for(unsigned row=0;row<4;row++)for(unsigned col=0;col<8;col++){
   unsigned x=col*(W/8)+W/16,y=row*(H/4)+H/8;
   auto v=yuv(color(x,y,f));diff(yb[y*ys+x],v[0]);diff(uv[y/2*us+(x&~1u)],v[1]);diff(uv[y/2*us+(x&~1u)+1],v[2]);
  }
 }
 ck(CVPixelBufferUnlockBaseAddress(p,kCVPixelBufferLock_ReadOnly)==0,"NV12 unlock");return worst;
}
struct State{
 std::array<CMSampleBufferRef,N> samples{};std::array<unsigned,N> decoded{};std::mutex lock;bool error=false;
 ~State(){for(auto s:samples)if(s)CFRelease(s);}
};
static void encoded(void* ref,void* ctx,OSStatus status,VTEncodeInfoFlags flags,CMSampleBufferRef sample){
 auto& s=*(State*)ref;unsigned f=unsigned(uintptr_t(ctx)-1);
 std::lock_guard<std::mutex> l(s.lock);
 if(f>=N||status||flags&kVTEncodeInfo_FrameDropped||!sample||s.samples[f]||!CMSampleBufferDataIsReady(sample)||CMTimeCompare(CMSampleBufferGetPresentationTimeStamp(sample),CMTimeMake(f,90))!=0){s.error=true;return;}
 s.samples[f]=(CMSampleBufferRef)CFRetain(sample);
}
static bool hardware(VTSessionRef s,CFStringRef k){
 CFTypeRef v=nullptr;auto rc=VTSessionCopyProperty(s,k,kCFAllocatorDefault,&v);bool ok=!rc&&v&&CFGetTypeID(v)==CFBooleanGetTypeID()&&CFBooleanGetValue((CFBooleanRef)v);if(v)CFRelease(v);return ok;
}
int main(){@autoreleasepool{
 PrivateNV12 converter;ck(converter.setup(W,H),"converter setup");
 auto dev=MTLCreateSystemDefaultDevice();metalvr::Compositor comp(dev);
 ck(comp.configure(W,H),"actual compositor configured");
 {PrivateNV12::Prepared abandoned;ck(converter.prepare(abandoned,dev),"abandoned preparation");ck(!abandoned.finish(nil),"premature completion rejected");}

 // Exhaustion test: all eight buffers held; ninth allocation must fail.
 std::array<CVPixelBufferRef,8> held{};for(auto& p:held)ck(converter.allocate(&p),"pool eight");
 CVPixelBufferRef extra=nullptr;ck(!converter.allocate(&extra)&&!extra,"pool ninth rejected");
 for(auto p:held)CVPixelBufferRelease(p);
 State s;VTCompressionSessionRef enc=nullptr;
 auto spec=@{(id)kVTVideoEncoderSpecification_RequireHardwareAcceleratedVideoEncoder:@YES};
 ck(VTCompressionSessionCreate(kCFAllocatorDefault,W,H,kCMVideoCodecType_HEVC,(__bridge CFDictionaryRef)spec,nullptr,kCFAllocatorDefault,encoded,&s,&enc)==0,"hardware encode create");
 auto set=[&](CFStringRef k,CFTypeRef v){ck(VTSessionSetProperty(enc,k,v)==0,"encoder property");};
 set(kVTCompressionPropertyKey_RealTime,kCFBooleanTrue);set(kVTCompressionPropertyKey_AllowFrameReordering,kCFBooleanFalse);
 set(kVTCompressionPropertyKey_ProfileLevel,kVTProfileLevel_HEVC_Main_AutoLevel);
 set(kVTCompressionPropertyKey_AverageBitRate,(__bridge CFTypeRef)@153600000);set(kVTCompressionPropertyKey_ExpectedFrameRate,(__bridge CFTypeRef)@90);
 set(kVTCompressionPropertyKey_ColorPrimaries,kCVImageBufferColorPrimaries_ITU_R_709_2);set(kVTCompressionPropertyKey_TransferFunction,kCVImageBufferTransferFunction_ITU_R_709_2);set(kVTCompressionPropertyKey_YCbCrMatrix,kCVImageBufferYCbCrMatrix_ITU_R_709_2);
 ck(VTCompressionSessionPrepareToEncodeFrames(enc)==0&&hardware(enc,kVTCompressionPropertyKey_UsingHardwareAcceleratedVideoEncoder),"hardware encoder ready");
 for(unsigned f=0;f<N;f++){@autoreleasepool{
  auto src=make(f);PrivateNV12::Timing t;
  auto desc=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:W height:H mipmapped:NO];
  desc.storageMode=MTLStorageModeShared;desc.usage=MTLTextureUsageShaderRead;
  auto tex=[dev newTextureWithDescriptor:desc iosurface:CVPixelBufferGetIOSurface(src) plane:0];ck(tex,"source texture");
  metalvr::ComposeFrame frame;metalvr::ComposeLayer layer;layer.type=MVR_LAYER_PROJECTION;
  for(int eye=0;eye<2;++eye){layer.views[eye].texture=tex;layer.views[eye].rect={int32_t(eye*W/2),0,int32_t(W/2),int32_t(H)};}
  frame.layers.push_back(layer);
  auto start=clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
  CVPixelBufferRef out=nullptr;auto bgra=comp.compose(frame,&converter,&out);
  t.wall=(clock_gettime_nsec_np(CLOCK_UPTIME_RAW)-start)/1e6;t.gpu=comp.lastGpuMs();
  CVPixelBufferRelease(src);ck(bgra&&out,"actual render+convert");
  PrivateNV12::Timing separateTiming;auto reference=converter.convert(bgra,separateTiming);ck(reference,"separate reference");
  ck(CVPixelBufferLockBaseAddress(out,kCVPixelBufferLock_ReadOnly)==0&&CVPixelBufferLockBaseAddress(reference,kCVPixelBufferLock_ReadOnly)==0,"comparison locks");
  for(int plane=0;plane<2;++plane){
    auto a=(const uint8_t*)CVPixelBufferGetBaseAddressOfPlane(out,plane),b=(const uint8_t*)CVPixelBufferGetBaseAddressOfPlane(reference,plane);
    auto as=CVPixelBufferGetBytesPerRowOfPlane(out,plane),bs=CVPixelBufferGetBytesPerRowOfPlane(reference,plane);
    for(unsigned y=0;y<(plane?H/2:H);++y)ck(!memcmp(a+y*as,b+y*bs,W),"fused versus separate plane exact");
  }
  ck(CVPixelBufferUnlockBaseAddress(out,kCVPixelBufferLock_ReadOnly)==0&&CVPixelBufferUnlockBaseAddress(reference,kCVPixelBufferLock_ReadOnly)==0,"comparison unlock");
  CVPixelBufferRelease(reference);CVPixelBufferRelease(bgra);
  printf("PROOF_BATCH_EQUAL frame=%u plane_bytes=%u\n",f,W*H*3/2);
  auto err=verify(out,f,true);ck(err<=1,"full-plane numerical correctness");
  ck(VTCompressionSessionEncodeFrame(enc,out,CMTimeMake(f,90),CMTimeMake(1,90),nullptr,(void*)uintptr_t(f+1),nullptr)==0,"encode submit");
  CVPixelBufferRelease(out);
  // Drain each 3 frames to test reuse without saturating diagnostic pool.
  if(f%3==2)ck(VTCompressionSessionCompleteFrames(enc,kCMTimeInvalid)==0,"bounded encoder drain");
  printf("PROOF_CONVERT frame=%u max_code_error=%u wall_ms=%.6f gpu_ms=%.6f\n",f,err,t.wall,t.gpu);
 }}
 ck(VTCompressionSessionCompleteFrames(enc,kCMTimeInvalid)==0,"encoder drain");VTCompressionSessionInvalidate(enc);CFRelease(enc);ck(!s.error,"encode callbacks");
 auto format=CMSampleBufferGetFormatDescription(s.samples[0]);ck(format,"actual format");
 auto dims=CMVideoFormatDescriptionGetDimensions(format);ck(dims.width==W&&dims.height==H&&CMFormatDescriptionGetMediaSubType(format)==kCMVideoCodecType_HEVC,"HEVC dimensions");
 VTDecompressionSessionRef dec=nullptr;
 auto ds=@{(id)kVTVideoDecoderSpecification_RequireHardwareAcceleratedVideoDecoder:@YES};
 auto attr=@{(id)kCVPixelBufferPixelFormatTypeKey:@(kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange),(id)kCVPixelBufferIOSurfacePropertiesKey:@{}};
 ck(VTDecompressionSessionCreate(kCFAllocatorDefault,format,(__bridge CFDictionaryRef)ds,(__bridge CFDictionaryRef)attr,nullptr,&dec)==0,"actual hardware decode create");
 State* state=&s;
 for(unsigned f=0;f<N;f++){
  ck(s.samples[f],"actual encoded sample");
  auto rc=VTDecompressionSessionDecodeFrameWithOutputHandler(dec,s.samples[f],kVTDecodeFrame_EnableAsynchronousDecompression,nullptr,^(OSStatus status,VTDecodeInfoFlags flags,CVImageBufferRef image,CMTime pts,CMTime duration){
   (void)duration;ck(!status&&!(flags&kVTDecodeInfo_FrameDropped)&&image&&CMTimeCompare(pts,CMTimeMake(f,90))==0,"decode callback identity");
   auto err=verify(image,f,false);ck(err<=8,"decoded center colors");state->decoded[f]=err+1;
  });
  ck(rc==0,"decode submit");
 }
 ck(VTDecompressionSessionWaitForAsynchronousFrames(dec)==0&&hardware(dec,kVTDecompressionPropertyKey_UsingHardwareAcceleratedVideoDecoder),"actual hardware decoder drain");
 VTDecompressionSessionInvalidate(dec);CFRelease(dec);
 for(unsigned f=0;f<N;f++){ck(s.decoded[f]>0,"decoded completion");printf("PROOF_DECODE frame=%u max_code_error=%u points=32\n",f,s.decoded[f]-1);}
 puts("PROOF_PASS frames=12 hardware_encode=1 hardware_decode=1 pool_bound=8 ninth_denied=1");
 puts("PROOF_BATCH_PASS exact_same_bgra=1 premature_finish_denied=1 abandoned_preparation=1");
}}
