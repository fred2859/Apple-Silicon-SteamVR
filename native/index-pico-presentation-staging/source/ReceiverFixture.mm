#import <Foundation/Foundation.h>
#import <VideoToolbox/VideoToolbox.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <vector>
#include <thread>
#include <deque>
#include <string>
#include <fstream>
#include <sys/stat.h>
#include <time.h>
#include <mach/mach_time.h>
#import <IOSurface/IOSurface.h>
#include <CommonCrypto/CommonDigest.h>

static int64_t now(){static mach_timebase_info_data_t t=[](){mach_timebase_info_data_t v{};mach_timebase_info(&v);return v;}();return (int64_t)((__uint128_t)mach_continuous_time()*t.numer/t.denom);}
[[noreturn]]static void fail(const char* what,int code=0){
 fprintf(stderr,"decode failure: %s (%d)\n",what,code);fflush(stderr);std::_Exit(1);
}
template<class T>static T readScalar(FILE* f){T x{};if(fread(&x,sizeof(x),1,f)!=1)fail("scalar read");return x;}
static std::vector<uint8_t> readBytes(FILE* f,size_t n){
 if(n>64u*1024u*1024u)fail("record bound");std::vector<uint8_t> v(n);
 if(n&&fread(v.data(),1,n,f)!=n)fail("record bytes");return v;
}
struct Nal{const uint8_t* data;size_t size;unsigned type;};
static std::vector<Nal> split(const std::vector<uint8_t>& v,bool hevc){
 auto start=[&](size_t i)->size_t{
  if(i+4<=v.size()&&!v[i]&&!v[i+1]&&!v[i+2]&&v[i+3]==1)return 4;
  if(i+3<=v.size()&&!v[i]&&!v[i+1]&&v[i+2]==1)return 3;
  return 0;
 };
 std::vector<Nal> nals;
 for(size_t i=0;i<v.size();){
  auto len=start(i);if(!len)fail("start code");
  size_t b=i+len,e=b;while(e<v.size()&&!start(e))++e;
  if(e-b<(hevc?2u:1u)||(v[b]&128)||(hevc&&!(v[b+1]&7)))fail("NAL header");
  nals.push_back({v.data()+b,e-b,hevc?unsigned((v[b]>>1)&63):unsigned(v[b]&31)});
  if(nals.size()>1024)fail("NAL count");i=e;
 }
 if(nals.empty())fail("empty NALs");return nals;
}
struct Session{
 VTDecompressionSessionRef decoder=nullptr;
 CMVideoFormatDescriptionRef format=nullptr;
 std::vector<uint8_t> config;
 unsigned rebuilds=0,formatReuses=0;bool hardware=false;
 void drain(){
  if(decoder){
   auto rc=VTDecompressionSessionWaitForAsynchronousFrames(decoder);if(rc)fail("drain",rc);
   VTDecompressionSessionInvalidate(decoder);CFRelease(decoder);decoder=nullptr;
  }
  if(format){CFRelease(format);format=nullptr;}
 }
 ~Session(){drain();}
 void configure(const std::vector<uint8_t>& v,bool hevc,unsigned w,unsigned h){
  if(decoder&&config==v)return;
  auto nals=split(v,hevc);std::vector<const uint8_t*> pointers;std::vector<size_t> sizes;unsigned mask=0;
  for(auto n:nals){
   if(hevc&&n.type==32)mask|=1;else if(n.type==(hevc?33u:7u))mask|=2;else if(n.type==(hevc?34u:8u))mask|=4;
   else fail("non-parameter-set in config");
   pointers.push_back(n.data);sizes.push_back(n.size);
  }
  if(mask!=(hevc?7u:6u))fail("missing parameter set");
  CMVideoFormatDescriptionRef incoming=nullptr;
  OSStatus rc=hevc?CMVideoFormatDescriptionCreateFromHEVCParameterSets(kCFAllocatorDefault,pointers.size(),pointers.data(),sizes.data(),4,nullptr,&incoming):CMVideoFormatDescriptionCreateFromH264ParameterSets(kCFAllocatorDefault,pointers.size(),pointers.data(),sizes.data(),4,&incoming);
  if(rc||!incoming)fail("format description",rc);
  auto dims=CMVideoFormatDescriptionGetDimensions(incoming);if(dims.width!=int(w)||dims.height!=int(h))fail("format dimensions");
  // The warmup uses locally generated HEVC. Only reuse its hardware session
  // when VideoToolbox accepts the genuine incoming format description.
  // All incoming parameter sets are used, never replaced with fixture sets.
  if(decoder&&VTDecompressionSessionCanAcceptFormatDescription(decoder,incoming)){
   if(VTDecompressionSessionWaitForAsynchronousFrames(decoder))fail("format transition drain");
   CFRelease(format);format=incoming;config=v;++formatReuses;
   return;
  }
  drain();hardware=false;format=incoming;
  auto spec=@{(__bridge NSString*)kVTVideoDecoderSpecification_RequireHardwareAcceleratedVideoDecoder:@YES};
  auto attrs=@{(__bridge NSString*)kCVPixelBufferPixelFormatTypeKey:@(kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange),(__bridge NSString*)kCVPixelBufferIOSurfacePropertiesKey:@{},(__bridge NSString*)kCVPixelBufferMetalCompatibilityKey:@YES};
  rc=VTDecompressionSessionCreate(kCFAllocatorDefault,format,(__bridge CFDictionaryRef)spec,(__bridge CFDictionaryRef)attrs,nullptr,&decoder);
  if(rc||!decoder)fail("hardware decoder create",rc);
  rc=VTSessionSetProperty(decoder,kVTDecompressionPropertyKey_RealTime,kCFBooleanTrue);if(rc)fail("realtime property",rc);
  config=v;++rebuilds;
 }
 void verifyHardware(){
  if(hardware)return;CFTypeRef value=nullptr;
  auto rc=VTSessionCopyProperty(decoder,kVTDecompressionPropertyKey_UsingHardwareAcceleratedVideoDecoder,kCFAllocatorDefault,&value);
  hardware=rc==noErr&&value&&CFGetTypeID(value)==CFBooleanGetTypeID()&&CFBooleanGetValue(static_cast<CFBooleanRef>(value));
  if(value)CFRelease(value);if(!hardware)fail("hardware decoder readback",rc);
  fprintf(stderr,"hardware decoder confirmed, session %u\n",rebuilds);
 }
};
struct Ticket{
 std::mutex mu;std::condition_variable cv;bool done=false;OSStatus status=0;VTDecodeInfoFlags flags=0;
 CVPixelBufferRef image=nullptr;CMTime pts=kCMTimeInvalid;int64_t callback=0;
 ~Ticket(){if(image)CVPixelBufferRelease(image);}
};
static void check(bool x,const char* what){if(!x)fail(what);}
static void append(std::vector<uint8_t>& b,const uint8_t*p,size_t n,bool annex){
 check(n>0&&n<=8*1024*1024,"NAL bound");
 if(annex)b.insert(b.end(),{0,0,0,1});
 else for(int k=3;k>=0;k--)b.push_back(uint8_t(n>>(8*k)));
 b.insert(b.end(),p,p+n);
}
static std::string sha(const std::vector<uint8_t>& v){
 unsigned char digest[CC_SHA256_DIGEST_LENGTH];CC_SHA256(v.data(),(CC_LONG)v.size(),digest);
 static const char* hex="0123456789abcdef";std::string out;
 for(auto x:digest){out+=hex[x>>4];out+=hex[x&15];}return out;
}
static void validateCache(const std::vector<uint8_t>& cfg){
 check(cfg.size()>12&&cfg.size()<=4096,"bounded codec configuration only");
 auto nals=split(cfg,true);
 check(nals.size()==3&&nals[0].type==32&&nals[1].type==33&&nals[2].type==34,"cache contains only VPS/SPS/PPS");
}
struct Eye {
 Session session;
 bool retainForIndex=false;
 CVPixelBufferRef indexImage=nullptr;
 unsigned indexSide=2,indexFrame=0;
 ~Eye(){if(indexImage)CVPixelBufferRelease(indexImage);}
 std::string cachePath;
 std::vector<uint8_t> preloaded;
 void preconfigure(const char* dir,unsigned eye,unsigned w,unsigned h){
  if(!dir||!*dir)return;
  cachePath=std::string(dir)+"/eye-"+std::to_string(eye)+".hevc-config";
  std::ifstream in(cachePath,std::ios::binary);
  if(!in)return;
  in.seekg(0,std::ios::end);auto n=in.tellg();check(n>12&&n<=4096,"configuration file bound");in.seekg(0);
  preloaded.resize(size_t(n));in.read((char*)preloaded.data(),n);check(bool(in),"cache read");
  validateCache(preloaded);
  session.configure(preloaded,true,w,h);session.verifyHardware();
  printf("MVR_FORMAT_PRECONFIGURED eye=%u bytes=%zu sha256=%s\n",eye,preloaded.size(),sha(preloaded).c_str());fflush(stdout);
  liveRebuilds=session.rebuilds;liveFormatReuses=session.formatReuses;
 }
 void observeConfig(const std::vector<uint8_t>& cfg,unsigned eye){
  validateCache(cfg);
  bool match=!preloaded.empty()&&preloaded==cfg;
  printf("MVR_FORMAT_LIVE eye=%u bytes=%zu cache_match=%u sha256=%s\n",eye,cfg.size(),match,sha(cfg).c_str());fflush(stdout);
  if(cachePath.empty()||match)return;
  // The only retained bytes are codec parameter sets from this explicitly
  // synthetic local session. No VCL NAL, pixel, pose or account data.
  auto temp=cachePath+".tmp";
  {std::ofstream out(temp,std::ios::binary|std::ios::trunc);check(bool(out),"config cache create");out.write((const char*)cfg.data(),cfg.size());check(bool(out),"config cache write");}
  check(chmod(temp.c_str(),0600)==0&&rename(temp.c_str(),cachePath.c_str())==0,"config cache atomic commit");
 }
 std::array<std::vector<uint8_t>,3> ps;
 unsigned decoded=0,packets=0,lastFrame=0,gaps=0;
 bool keySeen=false,warming=false;
 unsigned liveRebuilds=0,liveFormatReuses=0;
 void resetAfterWarmup(){
  check(decoded==1&&packets==1&&lastFrame==1&&session.hardware,"warmup terminal");
  decoded=packets=lastFrame=gaps=0;keySeen=false;
  for(auto&x:ps)x.clear();
  warming=false;liveRebuilds=session.rebuilds;liveFormatReuses=session.formatReuses;
 }
 void consume(const std::vector<uint8_t>& payload,unsigned w,unsigned h,unsigned hz,unsigned eye,unsigned frame){
  check(frame>lastFrame&&frame<=2700,"bounded monotonic actual frame ID");
  if(frame!=lastFrame+1){gaps+=frame-lastFrame-1;printf("MVR_DECODE_GAP eye=%u expected=%u received=%u\n",eye,lastFrame+1,frame);fflush(stdout);}
  lastFrame=frame;
  ++packets;check(packets<=2700,"bounded decoder packet count");
  std::vector<uint8_t> data;bool vcl=false,key=false;
  for(auto n:split(payload,true)){
   if(n.type>=32&&n.type<=34){ps[n.type-32].assign(n.data,n.data+n.size);continue;}
   vcl|=n.type<32;key|=n.type>=16&&n.type<=23;
   append(data,n.data,n.size,false);
  }
  if(!vcl)return;
  if(!keySeen)check(key,"actual initial IDR gate");
  if(!session.decoder||key){
   std::vector<uint8_t> cfg;
   for(auto&p:ps){check(!p.empty(),"missing genuine parameter set");append(cfg,p.data(),p.size(),true);}
   session.configure(cfg,true,w,h);
   if(!warming&&!keySeen)observeConfig(cfg,eye);
  }
  check(session.decoder!=nullptr&&(keySeen||key),"keyframe gate");
  keySeen=true;
  CMBlockBufferRef block=nullptr;
  auto rc=CMBlockBufferCreateWithMemoryBlock(kCFAllocatorDefault,nullptr,data.size(),kCFAllocatorDefault,nullptr,0,data.size(),kCMBlockBufferAssureMemoryNowFlag,&block);
  if(rc||!block)fail("block",rc);
  rc=CMBlockBufferReplaceDataBytes(data.data(),block,0,data.size());if(rc)fail("block bytes",rc);
  CMSampleBufferRef sb=nullptr;size_t sampleSize=data.size();
  // Actual header index correlated with submitted frame index in the\n  // bounded synthetic fixture, not an assumed vendor clock timestamp.
  CMSampleTimingInfo timing{CMTimeMake(1,hz),CMTimeMake(warming?-1:int64_t(frame)-1,hz),kCMTimeInvalid};
  rc=CMSampleBufferCreateReady(kCFAllocatorDefault,block,session.format,1,1,&timing,1,&sampleSize,&sb);
  CFRelease(block);if(rc||!sb)fail("sample",rc);
  if(!key){
   auto arr=CMSampleBufferGetSampleAttachmentsArray(sb,true);
   check(arr&&CFArrayGetCount(arr),"attachments");
   CFDictionarySetValue((CFMutableDictionaryRef)CFArrayGetValueAtIndex(arr,0),kCMSampleAttachmentKey_NotSync,kCFBooleanTrue);
  }
  auto ticket=std::make_shared<Ticket>();VTDecodeInfoFlags flags=0;
  int64_t begin=now();
  rc=VTDecompressionSessionDecodeFrameWithOutputHandler(session.decoder,sb,kVTDecodeFrame_EnableAsynchronousDecompression,&flags,^(OSStatus status,VTDecodeInfoFlags info,CVImageBufferRef image,CMTime pts,CMTime duration){
   (void)duration;std::lock_guard<std::mutex> lock(ticket->mu);
   if(ticket->done)fail("duplicate decode callback");
   ticket->status=status;ticket->flags=info;ticket->callback=now();ticket->pts=pts;
   if(image)ticket->image=CVPixelBufferRetain(image);
   ticket->done=true;ticket->cv.notify_one();
  });
  CFRelease(sb);if(rc||(flags&kVTDecodeInfo_FrameDropped))fail("submit",rc);
  {std::unique_lock<std::mutex> lock(ticket->mu);if(!ticket->cv.wait_for(lock,std::chrono::seconds(2),[&]{return ticket->done;}))fail("decode timeout");}
  auto image=ticket->image;
  check(ticket->status==0&&!(ticket->flags&kVTDecodeInfo_FrameDropped)&&image&&ticket->callback>=begin&&CMTimeCompare(ticket->pts,timing.presentationTimeStamp)==0,"decode terminal");
  check(CVPixelBufferGetWidth(image)==w&&CVPixelBufferGetHeight(image)==h&&CVPixelBufferGetIOSurface(image)&&CVPixelBufferGetPlaneCount(image)==2,"actual decoded IOSurface");
  session.verifyHardware();
  if(retainForIndex){if(indexImage)CVPixelBufferRelease(indexImage);indexImage=CVPixelBufferRetain(image);indexSide=eye;indexFrame=frame;}
  check(CVPixelBufferLockBaseAddress(image,kCVPixelBufferLock_ReadOnly)==kCVReturnSuccess,"decoded lock");
  uint64_t sums[3]{};uint64_t counts[3]{};
  // Sample central half, away from any edge projection/foveation. Receipt
  // contains only aggregate synthetic color values, never image pixels.
  for(unsigned plane=0;plane<2;plane++){
   auto p=(const uint8_t*)CVPixelBufferGetBaseAddressOfPlane(image,plane);auto stride=CVPixelBufferGetBytesPerRowOfPlane(image,plane);
   auto ph=plane?h/2:h;
   check(p&&stride>=w,"plane");
   for(unsigned y=ph/4;y<ph*3/4;y+=16)for(unsigned x=w/4;x<w*3/4;x++){unsigned k=plane?1+(x&1):0;sums[k]+=p[y*stride+x];counts[k]++;}
  }
  check(CVPixelBufferUnlockBaseAddress(image,kCVPixelBufferLock_ReadOnly)==kCVReturnSuccess,"decoded unlock");
  check(counts[0]&&counts[1]&&counts[2],"all color planes sampled");
  ++decoded;
  printf("%s eye=%u frame=%u ordinal=%u width=%u height=%u key=%u hw=1 y=%.3f u=%.3f v=%.3f decode_ms=%.6f decode_begin_ns=%llu decode_callback_ns=%llu\n",warming?"MVR_WARMUP":"MVR_DECODE",eye,frame,decoded,w,h,key,double(sums[0])/counts[0],double(sums[1])/counts[1],double(sums[2])/counts[2],double(ticket->callback-begin)/1e6,(unsigned long long)begin,(unsigned long long)ticket->callback);fflush(stdout);
 }
};
static uint8_t fixtureY(unsigned side,unsigned x,unsigned y,unsigned w,unsigned h,unsigned frame){
 return uint8_t((side?173:63)+((x>=w/2)?8:0)+((y>=h/2)?8:0)+int(frame%4)*3);
}
static void fixture(Eye&eye,unsigned side,unsigned w,unsigned h,unsigned hz,unsigned frame=1){
 // Generate a real hardware-encoded keyframe at the offered resolution,
 // then feed the exact same receiver path. No vendor payload simulated here.
 CVPixelBufferRef image=nullptr;
 auto attrs=@{(__bridge NSString*)kCVPixelBufferIOSurfacePropertiesKey:@{}};
 auto rc=CVPixelBufferCreate(kCFAllocatorDefault,w,h,kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange,(__bridge CFDictionaryRef)attrs,&image);
 check(rc==0&&image,"fixture buffer");
 check(CVPixelBufferLockBaseAddress(image,0)==0,"fixture lock");
 for(unsigned plane=0;plane<2;plane++){
  auto base=(uint8_t*)CVPixelBufferGetBaseAddressOfPlane(image,plane);size_t stride=CVPixelBufferGetBytesPerRowOfPlane(image,plane);
  for(unsigned y=0;y<(plane?h/2:h);y++)for(unsigned x=0;x<w;x++)base[y*stride+x]=plane?(x&1?(side?26:240):(side?42:102)):(eye.retainForIndex?fixtureY(side,x,y,w,h,frame):(side?173:63));
 }
 CVPixelBufferUnlockBaseAddress(image,0);
 VTCompressionSessionRef enc=nullptr;
 auto spec=@{(__bridge NSString*)kVTVideoEncoderSpecification_RequireHardwareAcceleratedVideoEncoder:@YES};
 rc=VTCompressionSessionCreate(kCFAllocatorDefault,w,h,kCMVideoCodecType_HEVC,(__bridge CFDictionaryRef)spec,nullptr,nullptr,nullptr,nullptr,&enc);
 if(rc||!enc)fail("fixture encoder",rc);
 check(VTSessionSetProperty(enc,kVTCompressionPropertyKey_RealTime,kCFBooleanTrue)==0,"fixture realtime");
 check(VTSessionSetProperty(enc,kVTCompressionPropertyKey_AllowFrameReordering,kCFBooleanFalse)==0,"fixture reorder");
 check(VTSessionSetProperty(enc,kVTCompressionPropertyKey_ProfileLevel,kVTProfileLevel_HEVC_Main_AutoLevel)==0,"fixture profile");
 check(VTCompressionSessionPrepareToEncodeFrames(enc)==0,"fixture prepare");
 auto packet=std::make_shared<std::vector<uint8_t>>();
 VTEncodeInfoFlags flags=0;
 rc=VTCompressionSessionEncodeFrameWithOutputHandler(enc,image,CMTimeMake(0,hz),CMTimeMake(1,hz),nullptr,&flags,^(OSStatus status,VTEncodeInfoFlags info,CMSampleBufferRef sample){
  check(!status&&sample&&!(info&kVTEncodeInfo_FrameDropped),"fixture output");
  auto fmt=CMSampleBufferGetFormatDescription(sample);size_t count=0;int len=0;
  check(CMVideoFormatDescriptionGetHEVCParameterSetAtIndex(fmt,0,nullptr,nullptr,&count,&len)==0&&len==4&&count>=3&&count<=16,"fixture format");
  for(size_t i=0;i<count;i++){const uint8_t*p=nullptr;size_t n=0;check(CMVideoFormatDescriptionGetHEVCParameterSetAtIndex(fmt,i,&p,&n,nullptr,nullptr)==0,"fixture parameter set");append(*packet,p,n,true);}
  auto block=CMSampleBufferGetDataBuffer(sample);std::vector<uint8_t> bytes(CMBlockBufferGetDataLength(block));
  check(CMBlockBufferCopyDataBytes(block,0,bytes.size(),bytes.data())==0,"fixture bytes");
  for(size_t i=0;i<bytes.size();){check(bytes.size()-i>=4,"fixture size field");unsigned n=0;for(int k=0;k<4;k++)n=(n<<8)|bytes[i++];check(n&&n<=bytes.size()-i,"fixture NAL");append(*packet,bytes.data()+i,n,true);i+=n;}
 });
 check(rc==0&&VTCompressionSessionCompleteFrames(enc,kCMTimeInvalid)==0,"fixture encode completion");
 if(eye.retainForIndex){
  CFTypeRef v=nullptr;auto e=VTSessionCopyProperty(enc,kVTCompressionPropertyKey_UsingHardwareAcceleratedVideoEncoder,kCFAllocatorDefault,&v);
  check(e==0&&v&&CFGetTypeID(v)==CFBooleanGetTypeID()&&CFBooleanGetValue(static_cast<CFBooleanRef>(v)),"fixture actual hardware encoder");
  CFRelease(v);
 }
 VTCompressionSessionInvalidate(enc);CFRelease(enc);CVPixelBufferRelease(image);
 check(!packet->empty(),"fixture packet");eye.consume(*packet,w,h,hz,side,frame);
}
struct DecodeLane {
 std::mutex mu;std::condition_variable cv;
 struct Job{unsigned frame;std::vector<uint8_t> payload;uint64_t enqueue;};
 std::deque<Job> queue;bool closed=false;
 unsigned peak=0;std::thread worker;
 void start(Eye& eye,unsigned side,unsigned w,unsigned h,unsigned hz){
  worker=std::thread([&,side,w,h,hz]{
   for(;;){
    Job job;
    {
     std::unique_lock<std::mutex> lock(mu);
     cv.wait(lock,[&]{return closed||!queue.empty();});
     if(queue.empty())return;
     job=std::move(queue.front());queue.pop_front();
    }
    @autoreleasepool{
     auto begin=now();
     printf("MVR_DECODE_QUEUE eye=%u frame=%u enqueue_ns=%llu dequeue_ns=%llu\n",side,job.frame,(unsigned long long)job.enqueue,(unsigned long long)begin);fflush(stdout);
     eye.consume(job.payload,w,h,hz,side,job.frame);
    }
   }
  });
 }
 void push(unsigned frame,std::vector<uint8_t>&& bytes){
  std::lock_guard<std::mutex> lock(mu);
  check(!closed&&queue.size()<24,"bounded independent eye queue overflow");
  queue.push_back({frame,std::move(bytes),uint64_t(now())});
  peak=std::max(peak,unsigned(queue.size()));cv.notify_one();
 }
 void finish(){
  {std::lock_guard<std::mutex> lock(mu);closed=true;}
  cv.notify_all();if(worker.joinable())worker.join();
 }
};
int main(int argc,char**argv){
 @autoreleasepool{
  if(argc!=5)return 2;
  unsigned w=atoi(argv[1]),h=atoi(argv[2]),hz=atoi(argv[3]);
  check(w>=64&&h>=64&&w<=2400&&h<=2400&&!(w&1)&&!(h&1)&&(hz==72||hz==90),"decoder mode");
  Eye eyes[2];
  if(!strcmp(argv[4],"--selftest")){
   for(unsigned i=0;i<2;i++)fixture(eyes[i],i,w,h,hz);
  }else{
   // Warm actual decoder instances before the original media start. No
   // synthetic frame is counted in live receipts; both live eyes require
   // their own real keyframe and real codec parameter sets.
   auto warmBegin=now();
   for(unsigned i=0;i<2;i++){eyes[i].warming=true;fixture(eyes[i],i,w,h,hz);eyes[i].resetAfterWarmup();}
   for(unsigned i=0;i<2;i++)eyes[i].preconfigure(getenv("MVR_SYNTHETIC_FORMAT_CACHE"),i,w,h);
   DecodeLane lanes[2];
   for(unsigned i=0;i<2;i++)lanes[i].start(eyes[i],i,w,h,hz);
   printf("MVR_RECEIVER_READY warmup_ms=%.6f eyes=2 hw=1 workers=2\n",double(now()-warmBegin)/1e6);fflush(stdout);
   // Own local pipe records: eye byte + 4-byte BE length + original
   // dynamic packet (48 byte header followed by compressed payload).
   // No guesses about semantic header fields or timestamp clock domain.
   for(unsigned k=0;k<6000;k++){
    unsigned char hdr[5];size_t got=fread(hdr,1,5,stdin);
    if(!got&&feof(stdin))break;
    check(got==5&&hdr[0]<2,"pipe record header");unsigned n=0;for(int i=1;i<5;i++)n=(n<<8)|hdr[i];
    check(n>48&&n<=8*1024*1024,"dynamic packet size");
    auto packet=readBytes(stdin,n);
    std::vector<uint8_t> payload(packet.begin()+48,packet.end());
    unsigned frame=0;for(int i=0;i<4;i++)frame=(frame<<8)|packet[i];
    lanes[hdr[0]].push(frame,std::move(payload));
   }
   for(auto& lane:lanes)lane.finish();
   printf("MVR_RECEIVER_LANES peak_left=%u peak_right=%u live_rebuilds_left=%u live_rebuilds_right=%u live_format_reuse_left=%u live_format_reuse_right=%u\n",lanes[0].peak,lanes[1].peak,eyes[0].session.rebuilds-eyes[0].liveRebuilds,eyes[1].session.rebuilds-eyes[1].liveRebuilds,eyes[0].session.formatReuses-eyes[0].liveFormatReuses,eyes[1].session.formatReuses-eyes[1].liveFormatReuses);fflush(stdout);
  }
  for(auto&e:eyes)e.session.drain();
  printf("MVR_RECEIVER decoded_left=%u decoded_right=%u packets_left=%u packets_right=%u hardware_left=%d hardware_right=%d gaps_left=%u gaps_right=%u last_left=%u last_right=%u\n",eyes[0].decoded,eyes[1].decoded,eyes[0].packets,eyes[1].packets,eyes[0].session.hardware,eyes[1].session.hardware,eyes[0].gaps,eyes[1].gaps,eyes[0].lastFrame,eyes[1].lastFrame);fflush(stdout);
  unsigned expected=!strcmp(argv[4],"--selftest")?1:2700;
  return eyes[0].decoded==expected&&eyes[1].decoded==expected&&eyes[0].lastFrame==expected&&eyes[1].lastFrame==expected&&!eyes[0].gaps&&!eyes[1].gaps&&eyes[0].session.hardware&&eyes[1].session.hardware?0:3;
 }
}
