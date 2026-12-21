// Independent native source for the managed compositor ABI test.
#import <Metal/Metal.h>
#define API extern "C" __attribute__((visibility("default")))
static id<MTLCommandQueue> q=nil;
static id<MTLTexture> textures[2];
API bool source_open(uint32_t w,uint32_t h){@autoreleasepool{
 if(q||w!=1440||h!=1600)return false;
 auto d=MTLCreateSystemDefaultDevice();q=[d newCommandQueue];if(!q)return false;
 for(int i=0;i<2;i++){
  auto desc=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm width:w height:h mipmapped:NO];
  desc.usage=MTLTextureUsageRenderTarget|MTLTextureUsageShaderRead;desc.storageMode=MTLStorageModePrivate;
  textures[i]=[d newSharedTextureWithDescriptor:desc];if(!textures[i]||![textures[i] newSharedTextureHandle])return false;
 }
 return true;
}}
API bool source_draw(){@autoreleasepool{
 if(!q||!textures[0]||!textures[1])return false;
 auto cb=[q commandBuffer];if(!cb)return false;
 for(int i=0;i<2;i++){
  auto p=[MTLRenderPassDescriptor renderPassDescriptor];p.colorAttachments[0].texture=textures[i];p.colorAttachments[0].loadAction=MTLLoadActionClear;p.colorAttachments[0].storeAction=MTLStoreActionStore;
  p.colorAttachments[0].clearColor=i?MTLClearColorMake(.08,.20,.80,1):MTLClearColorMake(.80,.12,.08,1);
  auto e=[cb renderCommandEncoderWithDescriptor:p];if(!e)return false;[e endEncoding];
 }
 [cb commit];[cb waitUntilCompleted];return cb.status==MTLCommandBufferStatusCompleted;
}}
API void* source_texture(int i){return i>=0&&i<2?(__bridge void*)textures[i]:nullptr;}
API void source_close(){textures[0]=nil;textures[1]=nil;q=nil;}
static id<MTLTexture> overlayTex=nil;
API bool overlay_source_open(){@autoreleasepool{
 if(!q)return false;
 auto d=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm width:256 height:128 mipmapped:NO];
 d.usage=MTLTextureUsageRenderTarget|MTLTextureUsageShaderRead;d.storageMode=MTLStorageModePrivate;
 overlayTex=[q.device newTextureWithDescriptor:d];if(!overlayTex)return false;
 auto cb=[q commandBuffer];auto p=[MTLRenderPassDescriptor renderPassDescriptor];p.colorAttachments[0].texture=overlayTex;p.colorAttachments[0].loadAction=MTLLoadActionClear;p.colorAttachments[0].storeAction=MTLStoreActionStore;p.colorAttachments[0].clearColor=MTLClearColorMake(0,1,1,1);
 auto e=[cb renderCommandEncoderWithDescriptor:p];if(!cb||!e)return false;
 [e endEncoding];[cb commit];[cb waitUntilCompleted];return cb.status==MTLCommandBufferStatusCompleted;
}}
API void* overlay_source_texture(){return (__bridge void*)overlayTex;}
