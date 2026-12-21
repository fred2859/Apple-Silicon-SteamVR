// Two synthetic eyes, independent sessions. This tests local capacity only. Check returned media, never infer success from a settings write.
#import <Foundation/Foundation.h>
#import <VideoToolbox/VideoToolbox.h>
#include <charconv>
#include <cstring>
#include <vector>
#include <memory>
#include "StereoMetalCheck.hpp"
#ifdef DIRECT_CODEC_TEST
#include "DirectCodecFixture.hpp"
#endif
#define CHECK(x) do { OSStatus status=(x); if(status){fprintf(stderr,"%s %d\n",#x,(int)status);return 3;} }while(0)
struct Session {
    VTCompressionSessionRef encoder=nullptr;
    VTDecompressionSessionRef decoder=nullptr;
    ~Session(){
        if(encoder){VTCompressionSessionInvalidate(encoder); CFRelease(encoder);}
        if(decoder){VTDecompressionSessionInvalidate(decoder); CFRelease(decoder);}
    }
};
// Each callback owns its exact frame even if a different eye fails or times out.
struct Resources {
    dispatch_semaphore_t compressed=dispatch_semaphore_create(0);
    dispatch_semaphore_t decompressed=dispatch_semaphore_create(0);
    CVPixelBufferRef input=nullptr;
    CMSampleBufferRef encoded=nullptr;
    CVPixelBufferRef decoded=nullptr;
    CMVideoFormatDescriptionRef receiverFormat=nullptr;
    CMBlockBufferRef payload=nullptr;
    CMSampleBufferRef received=nullptr;
    ~Resources(){
        if(input) CFRelease(input);
        if(encoded) CFRelease(encoded);
        if(decoded) CFRelease(decoded);
        if(received) CFRelease(received);
        if(payload) CFRelease(payload);
        if(receiverFormat) CFRelease(receiverFormat);
    }
};
static bool ready(dispatch_semaphore_t signal){
    return dispatch_semaphore_wait(signal,dispatch_time(DISPATCH_TIME_NOW,2*NSEC_PER_SEC))==0;
}
int main(int argc,char **argv){@autoreleasepool{
    if(argc!=6&&argc!=7)return 2;
    int hz=144;
    if(argc==7){
        auto end=argv[6]+strlen(argv[6]);
        auto parsed=std::from_chars(argv[6],end,hz);
        if(parsed.ec!=std::errc()||parsed.ptr!=end||
           (hz!=72&&hz!=80&&hz!=90&&hz!=120&&hz!=144))return 2;
    }
    int sizes[4]={};
    for(int i=0;i<4;++i){
        auto s=argv[i+1],end=s+strlen(s);
        auto result=std::from_chars(s,end,sizes[i]);
        if(result.ec!=std::errc()||result.ptr!=end||sizes[i]<2||sizes[i]>8192||sizes[i]%2)return 2;
    }
    auto [w,h,dw,dh]=sizes;
    if(w*h>16777216||dw*dh>16777216)return 2;
    if(strcmp(argv[5],"hevc")&&strcmp(argv[5],"avc"))return 2;
    auto codec=!strcmp(argv[5],"hevc")?kCMVideoCodecType_HEVC:kCMVideoCodecType_H264;
    Session sessions[2];
#ifdef DIRECT_CODEC_TEST
    fixture::DirectCodecFixture source(w,h,hz,codec);
#endif
    std::shared_ptr<Resources> ring[3][2];
    StereoMetalCheck metal;
    if(!metal.prepare(dw,dh))return 16;
    // One pair encoding, one decoding and one retiring. Never drain the entire
    // session at a frame boundary. Keep submission ordered for interframe codecs.
    constexpr int frames=8;
    for(int tick=0;tick<frames+2;++tick){@autoreleasepool{
            if(tick<frames){
                int frame=tick;
                const CMTime timestamp=CMTimeMake(123+frame,hz);
                const int markers[]={40+frame*14,192-frame*14};
#ifdef DIRECT_CODEC_TEST
                const char* fault=std::getenv("DIRECT_CODEC_FAULT");
                const int stale[]={40,192};
                auto left=ring[frame%3][0]=std::make_shared<Resources>();
                auto right=ring[frame%3][1]=std::make_shared<Resources>();
                source.frame(fault&&!strcmp(fault,"stale")?stale:markers,timestamp,
                    fault&&!strcmp(fault,"swap"),[left,right](auto a,auto b){
                        if(a&&b){
                            left->encoded=(CMSampleBufferRef)CFRetain(a);
                            right->encoded=(CMSampleBufferRef)CFRetain(b);
                        }
                        dispatch_semaphore_signal(left->compressed);
                        dispatch_semaphore_signal(right->compressed);
                    });
#else
                for(int eye=0;eye<2;++eye){
                    auto p=ring[frame%3][eye]=std::make_shared<Resources>();
                    auto &r=*p;
                    auto &session=sessions[eye];
                    NSDictionary *attrs=@{(id)kCVPixelBufferPixelFormatTypeKey:@(kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange),
                            (id)kCVPixelBufferIOSurfacePropertiesKey:@{}};
                    NSDictionary *spec=@{(id)kVTVideoEncoderSpecification_RequireHardwareAcceleratedVideoEncoder:@YES};
                    if(!session.encoder){
                        CHECK(VTCompressionSessionCreate(NULL,w,h,codec,(__bridge CFDictionaryRef)spec,
                            (__bridge CFDictionaryRef)attrs,NULL,NULL,NULL,&session.encoder));
                        CHECK(VTSessionSetProperty(session.encoder,kVTCompressionPropertyKey_AllowFrameReordering,kCFBooleanFalse));
                        CHECK(VTSessionSetProperty(session.encoder,kVTCompressionPropertyKey_RealTime,kCFBooleanTrue));
                        CHECK(VTSessionSetProperty(session.encoder,kVTCompressionPropertyKey_ExpectedFrameRate,(__bridge CFNumberRef)@(hz)));
                        CHECK(VTCompressionSessionPrepareToEncodeFrames(session.encoder));
                    }
                    CHECK(CVPixelBufferCreate(NULL,w,h,kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange,
                        (__bridge CFDictionaryRef)attrs,&r.input));
                    CHECK(CVPixelBufferLockBaseAddress(r.input,0));
                    auto y=(uint8_t*)CVPixelBufferGetBaseAddressOfPlane(r.input,0);
                    auto stride=CVPixelBufferGetBytesPerRowOfPlane(r.input,0);
                    for(int row=0;row<h;row++)memset(y+row*stride,markers[eye]+(row<h/2?20:0),w);
                    auto uv=(uint8_t*)CVPixelBufferGetBaseAddressOfPlane(r.input,1);
                    auto pitch=CVPixelBufferGetBytesPerRowOfPlane(r.input,1);
                    for(int row=0;row<h/2;row++)for(int x=0;x<w;x+=2){
                        uv[row*pitch+x]=eye?140:116;
                        uv[row*pitch+x+1]=eye?116:140;
                    }
                    CHECK(CVPixelBufferUnlockBaseAddress(r.input,0));
                    CHECK(VTCompressionSessionEncodeFrameWithOutputHandler(session.encoder,r.input,timestamp,CMTimeMake(1,hz),NULL,NULL,
                        ^(OSStatus err,VTEncodeInfoFlags flags,CMSampleBufferRef sample){
                        if(!err&&!(flags&kVTEncodeInfo_FrameDropped)&&sample&&CMSampleBufferDataIsReady(sample))p->encoded=(CMSampleBufferRef)CFRetain(sample);
                        dispatch_semaphore_signal(p->compressed);
                    }));
                }
#endif
            }
            if(tick>=1&&tick<=frames){
                int frame=tick-1;
                const CMTime timestamp=CMTimeMake(123+frame,hz);
                for(int eye=0;eye<2;++eye){
                    auto p=ring[frame%3][eye];
                    auto &r=*p;
                    auto &session=sessions[eye];
                    if(!ready(r.compressed))return 18;
                    if(!r.encoded||!CMSampleBufferGetTotalSampleSize(r.encoded))return 4;
                    if(CMTimeCompare(CMSampleBufferGetPresentationTimeStamp(r.encoded),timestamp))return 9;
                    auto fmt=CMSampleBufferGetFormatDescription(r.encoded);
                    auto actual=CMVideoFormatDescriptionGetDimensions(fmt);
                    if(actual.width!=w||actual.height!=h)return 5;
                    if(CMFormatDescriptionGetMediaSubType(fmt)!=codec)return 5;
                    // Transfer codec configuration as raw NAL units. The receiver has no encoder objects.
                    auto getSet=codec==kCMVideoCodecType_HEVC
                    ? CMVideoFormatDescriptionGetHEVCParameterSetAtIndex
                    : CMVideoFormatDescriptionGetH264ParameterSetAtIndex;
                    size_t count=0;
                    int prefix=0;
                    CHECK(getSet(fmt,0,nullptr,nullptr,&count,&prefix));
                    if(!count||count>64||(prefix!=1&&prefix!=2&&prefix!=4))return 13;
                    std::vector<std::vector<uint8_t>> sets(count);
                    std::vector<const uint8_t*> params(count);
                    std::vector<size_t> lengths(count);
                    for(size_t i=0;i<count;i++){
                        const uint8_t *ptr=nullptr;
                        CHECK(getSet(fmt,i,&ptr,&lengths[i],nullptr,nullptr));
                        if(!ptr||!lengths[i])return 14;
                        sets[i].assign(ptr,ptr+lengths[i]);
                        params[i]=sets[i].data();
                    }
                    if(codec==kCMVideoCodecType_HEVC){
                        CHECK(CMVideoFormatDescriptionCreateFromHEVCParameterSets(NULL,count,params.data(),lengths.data(),prefix,NULL,&r.receiverFormat));
                    }else{
                        CHECK(CMVideoFormatDescriptionCreateFromH264ParameterSets(NULL,count,params.data(),lengths.data(),prefix,&r.receiverFormat));
                    }
                    fmt=r.receiverFormat;
                    auto rebuilt=CMVideoFormatDescriptionGetDimensions(fmt);
                    if(rebuilt.width!=w||rebuilt.height!=h||CMFormatDescriptionGetMediaSubType(fmt)!=codec)return 15;
                    auto data=CMSampleBufferGetDataBuffer(r.encoded);
                    size_t bytes=CMSampleBufferGetTotalSampleSize(r.encoded);
                    if(!data||CMSampleBufferGetNumSamples(r.encoded)!=1||CMBlockBufferGetDataLength(data)!=bytes)return 11;
                    CMSampleTimingInfo timing={CMTimeMake(1,hz),timestamp,kCMTimeInvalid};
                    CHECK(CMBlockBufferCreateContiguous(NULL,data,NULL,NULL,0,bytes,kCMBlockBufferAlwaysCopyDataFlag,&r.payload));
                    CHECK(CMSampleBufferCreateReady(NULL,r.payload,fmt,1,1,&timing,1,&bytes,&r.received));
                    if(!session.decoder){
                        NSMutableDictionary *dst=[@{(id)kCVPixelBufferPixelFormatTypeKey:@(kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange),
                                (id)kCVPixelBufferIOSurfacePropertiesKey:@{}} mutableCopy];
                        dst[(id)kCVPixelBufferMetalCompatibilityKey]=@YES;
                        dst[(id)kCVPixelBufferWidthKey]=@(dw);
                        dst[(id)kCVPixelBufferHeightKey]=@(dh);
                        NSDictionary *ds=@{(id)kVTVideoDecoderSpecification_RequireHardwareAcceleratedVideoDecoder:@YES};
                        CHECK(VTDecompressionSessionCreate(NULL,fmt,(__bridge CFDictionaryRef)ds,(__bridge CFDictionaryRef)dst,NULL,&session.decoder));
                    }else if(!VTDecompressionSessionCanAcceptFormatDescription(session.decoder,fmt))return 12;
                    CFRelease(r.encoded);
                    r.encoded=nullptr;
                    CHECK(VTDecompressionSessionDecodeFrameWithOutputHandler(session.decoder,r.received,kVTDecodeFrame_EnableAsynchronousDecompression,NULL,
                        ^(OSStatus err,VTDecodeInfoFlags flags,CVImageBufferRef image,CMTime pts,CMTime duration){
                        if(!err&&!(flags&kVTDecodeInfo_FrameDropped)&&image&&CMTimeCompare(pts,timestamp)==0)p->decoded=CVPixelBufferRetain(image);
                        dispatch_semaphore_signal(p->decompressed);
                    }));
                }
            }
            if(tick>=2){
                int frame=tick-2;
                const int markers[]={40+frame*14,192-frame*14};
                auto &eyes=ring[frame%3];
                for(int eye=0;eye<2;++eye){
                    auto &r=*eyes[eye];
                    if(!ready(r.decompressed))return 19;
                    if(!r.decoded||!CVPixelBufferGetIOSurface(r.decoded)||
                        CVPixelBufferGetPixelFormatType(r.decoded)!=kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange)return 6;
                    auto width=CVPixelBufferGetWidth(r.decoded),height=CVPixelBufferGetHeight(r.decoded);
                    if(width!=size_t(dw)||height!=size_t(dh))return 7;
                }
                if(CVPixelBufferGetIOSurface(eyes[0]->decoded)==CVPixelBufferGetIOSurface(eyes[1]->decoded))return 10;
                if(!metal.submit(eyes[0]->decoded,eyes[1]->decoded,markers))return 17;
                for(auto &r:eyes)r.reset();
        }}
    }
    if(!metal.drain())return 17;
    printf("stereo %s %dx%d %dx%d\n",argv[5],w,h,dw,dh);
    return 0;
}}
