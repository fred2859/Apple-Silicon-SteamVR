// Local diagnostic only. Synthetic NV12 video-range BT.709, no headset presentation.
#import <Metal/Metal.h>
#import <CoreVideo/CoreVideo.h>
struct StereoMetalCheck {
    id<MTLDevice> device=MTLCreateSystemDefaultDevice();
    id<MTLCommandQueue> queue=[device newCommandQueue];
    id<MTLComputePipelineState> pipeline;
    CVMetalTextureCacheRef cache=nullptr;
    // Single submitting thread. The decoder may recycle images only after GPU completion.
    struct Slot {
        id<MTLTexture> outputs[2]={nil,nil};
        CVMetalTextureRef planes[4]={};
        CVPixelBufferRef images[2]={};
        id<MTLCommandBuffer> pending=nil;
        int markers[2]={};
        void releaseInputs(){
            for(auto &p:planes)if(p){CFRelease(p);p=nullptr;}
            for(auto &p:images)if(p){CVPixelBufferRelease(p);p=nullptr;}
        }
        ~Slot(){[pending waitUntilCompleted];releaseInputs();}
    } slots[2];
    unsigned next=0;
    StereoMetalCheck()=default;
    StereoMetalCheck(const StereoMetalCheck&)=delete;
    StereoMetalCheck& operator=(const StereoMetalCheck&)=delete;
    ~StereoMetalCheck(){drain();if(cache) CFRelease(cache);}
    bool prepare(int w,int h){
        if(!queue||CVMetalTextureCacheCreate(NULL,NULL,device,NULL,&cache))return false;
        NSString *source=@R"metal(
#include <metal_stdlib>
using namespace metal;
kernel void convert(texture2d<float,access::read> y [[texture(0)]],
                    texture2d<float,access::read> uv [[texture(1)]],
                    texture2d<float,access::write> dst [[texture(2)]],
                    uint2 p [[thread_position_in_grid]]) {
    if(p.x>=dst.get_width()||p.y>=dst.get_height())return;
    float l=(y.read(p).r*255-16)/219;
    float2 c=(uv.read(p/2).rg*255-128)/224;
    dst.write(float4(l+1.5748*c.y,l-0.187324*c.x-0.468124*c.y,l+1.8556*c.x,1),p);
}
)metal";
        NSError *error=nil;
        id<MTLLibrary> lib=[device newLibraryWithSource:source options:nil error:&error];
        if(lib)pipeline=[device newComputePipelineStateWithFunction:[lib newFunctionWithName:@"convert"] error:&error];
        if(!pipeline){NSLog(@"Stereo pipeline error %@",error);return false;}
        auto desc=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:w height:h mipmapped:NO];
        desc.usage=MTLTextureUsageShaderWrite|MTLTextureUsageShaderRead;
        desc.storageMode=MTLStorageModeShared;
        for(auto &slot:slots)for(auto &out:slot.outputs)if(!(out=[device newTextureWithDescriptor:desc]))return false;
        return true;
    }
    bool submit(CVPixelBufferRef left,CVPixelBufferRef right,const int *markers){
        auto &slot=slots[next];
        if(!left||!right||!markers||!pipeline||!retire(slot))return false;
        slot.images[0]=CVPixelBufferRetain(left);
        slot.images[1]=CVPixelBufferRetain(right);
        for(int i=0;i<2;i++)slot.markers[i]=markers[i];
        auto cmd=[queue commandBuffer];
        auto enc=[cmd computeCommandEncoder];
        if(!enc){slot.releaseInputs();return false;}
        [enc setComputePipelineState:pipeline];
        for(int i=0;i<2;i++){
            auto out=slot.outputs[i];
            for(int p=0;p<2;p++){
                auto &ref=slot.planes[2*i+p];
                if(CVMetalTextureCacheCreateTextureFromImage(NULL,cache,slot.images[i],NULL,
                    p?MTLPixelFormatRG8Unorm:MTLPixelFormatR8Unorm,out.width>>p,out.height>>p,p,&ref)
                    ||!ref||!CVMetalTextureGetTexture(ref)){[enc endEncoding];slot.releaseInputs();return false;}
                [enc setTexture:CVMetalTextureGetTexture(ref) atIndex:p];
            }
            [enc setTexture:out atIndex:2];
            [enc dispatchThreadgroups:MTLSizeMake((out.width+15)/16,(out.height+15)/16,1)
                threadsPerThreadgroup:MTLSizeMake(16,16,1)];
        }
        [enc endEncoding];
        slot.pending=cmd;
        [cmd commit];
        next^=1;
        return true;
    }
    bool drain(){
        bool ok=retire(slots[next]);
        return retire(slots[next^1])&&ok;
    }
private:
    static bool retire(Slot &slot){
        auto cmd=slot.pending;
        if(!cmd)return true;
        [cmd waitUntilCompleted];
        slot.pending=nil;
        bool ok=cmd.status==MTLCommandBufferStatusCompleted && verify(slot);
        slot.releaseInputs();
        return ok;
    }
    static bool verify(const Slot &slot){
        auto markers=slot.markers;
        for(int i=0;i<2;i++){
            auto out=slot.outputs[i];
            auto image=slot.images[i];
            auto height=out.height,width=out.width;
            if(CVPixelBufferLockBaseAddress(image,kCVPixelBufferLock_ReadOnly))return false;
            int luma=((uint8_t*)CVPixelBufferGetBaseAddressOfPlane(image,0))[height*3/4*CVPixelBufferGetBytesPerRowOfPlane(image,0)+width/2];
            if(CVPixelBufferUnlockBaseAddress(image,kCVPixelBufferLock_ReadOnly))return false;
            if(abs(luma-markers[i])>6)return false;
            for(int bottom=0;bottom<2;bottom++){
                uint8_t pixel[4]={};
                [out getBytes:pixel bytesPerRow:4 fromRegion:MTLRegionMake2D(out.width/2,bottom?out.height*3/4:out.height/4,1,1) mipmapLevel:0];
                double l=(markers[i]+(bottom?0:20)-16)*255./219;
                double c=(i?12:-12)*255./224;
                double expected[]={l+1.8556*c,l+0.2808*c,l-1.5748*c,255};
                for(int k=0;k<4;k++)if(fabs(pixel[k]-expected[k])>10)return false;
            }
        }
        return true;
    }
};
