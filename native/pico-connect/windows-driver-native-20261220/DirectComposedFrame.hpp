#pragma once
#include "Direct008Broker.hpp"
#include "compositor.h"

namespace pico::native_bridge {
// Compose on the renderer thread. Only enqueue the two blits on the broker.
// Both views preserve the already encoded sRGB bytes, without sampling.
class DirectComposedFrame {
    id<MTLTexture> source_;
    std::shared_ptr<void> pin_;
    DirectComposedFrame(id<MTLTexture> t, std::shared_ptr<void> p): source_(t), pin_(std::move(p)) {}
public:
    static std::optional<DirectComposedFrame> compose(metalvr::Compositor& renderer,
        const metalvr::ComposeFrame& frame, id<MTLDevice> device, size_t w, size_t h) {
        if (!device || !w || !h || w > UINT32_MAX/2 || renderer.frameWidth()!=2*w ||
            renderer.frameHeight()!=h) return {};
        return adopt(renderer.compose(frame), device, w, h);
    }

    // Consume the completed compositor buffer's +1 lease, including on error.
    static std::optional<DirectComposedFrame> adopt(CVPixelBufferRef buffer, id<MTLDevice> device,
                                                      size_t w, size_t h) {
        if (!buffer) return {};
        std::shared_ptr<void> pin(buffer, [](void* p){ CFRelease(p); });
        if (!device || !w || !h || w > UINT32_MAX/2) return {};
        auto surface = CVPixelBufferGetIOSurface(buffer);
        if (!surface || CVPixelBufferGetPixelFormatType(buffer)!=kCVPixelFormatType_32BGRA ||
            CVPixelBufferGetWidth(buffer)!=2*w || CVPixelBufferGetHeight(buffer)!=h) return {};
        auto desc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
            width:2*w height:h mipmapped:NO];
        desc.storageMode = MTLStorageModeShared;
        desc.usage = MTLTextureUsageShaderRead;
        auto texture = [device newTextureWithDescriptor:desc iosurface:surface plane:0];
        if (!texture) return {};
        return DirectComposedFrame(texture, std::move(pin));
    }

#ifdef DIRECT_CODEC_TEST
    CVPixelBufferRef retainForTest() const {
        return CVPixelBufferRetain(static_cast<CVPixelBufferRef>(pin_.get()));
    }
#endif
    Direct008Host::EncodeEye eye(unsigned index) const {
        if (index > 1) return {};
        return [source=source_, pin=pin_, index](id<MTLCommandBuffer> cmd, id<MTLTexture> dst) {
            if (!cmd || !dst || cmd.device!=source.device || dst.device!=source.device ||
                dst.textureType!=MTLTextureType2D || dst.pixelFormat!=source.pixelFormat ||
                dst.width*2!=source.width || dst.height!=source.height ||
                dst.iosurface==source.iosurface || dst.framebufferOnly) return false;
            auto blit = [cmd blitCommandEncoder];
            if (!blit) return false;
            [blit copyFromTexture:source sourceSlice:0 sourceLevel:0
                sourceOrigin:MTLOriginMake(index*dst.width,0,0)
                sourceSize:MTLSizeMake(dst.width,dst.height,1)
                toTexture:dst destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(0,0,0)];
            [blit endEncoding];
            // Metal retains textures, but the pool can reuse a released CVPixelBuffer.
            auto hold = pin;
            [cmd addCompletedHandler:^(id<MTLCommandBuffer>){ (void)hold; }];
            return true;
        };
    }
};
}
