#pragma once

#if defined(__APPLE__) && defined(__OBJC__) && defined(__cplusplus)

#import <Foundation/Foundation.h>
#import <IOSurface/IOSurfaceObjC.h>
#import <Metal/Metal.h>

#include <steamvr_cloud/metal/stereo_pool.hpp>

NS_ASSUME_NONNULL_BEGIN

using SVRCMetalEncode = BOOL (^)(id<MTLCommandBuffer> command, id<MTLTexture> left, id<MTLTexture> right);
using SVRCMetalCompletion = void (^)(steamvr_cloud::metal::GpuResult result,
                                     steamvr_cloud::metal::Timeline observed, NSError* _Nullable error);

// Retains two BGRA8 IOSurfaces and their texture views on one matching device.
// Callers must present a frame admitted by their existing route/lease owner.
@interface SVRCMetalStereoSlot : NSObject

@property(nonatomic, readonly) id<MTLDevice> device;
@property(nonatomic, readonly) NSArray<IOSurface*>* surfaces;
@property(nonatomic, readonly) NSArray<MTLSharedEventHandle*>* eventHandles;
@property(nonatomic, readonly) steamvr_cloud::metal::SlotRegistration registration;
@property(nonatomic, readonly) steamvr_cloud::metal::Timeline timeline;

+ (nullable instancetype)createOnDevice:(id<MTLDevice>)device
                                   pool:(steamvr_cloud::metal::PoolKey)pool
                                   slot:(std::uint32_t)slot
                               geometry:(steamvr_cloud::metal::Geometry)geometry
                                  error:(NSError* _Nullable* _Nullable)error;

+ (nullable instancetype)importOnDevice:(id<MTLDevice>)device
                                    pool:(steamvr_cloud::metal::PoolKey)pool
                                    slot:(std::uint32_t)slot
                                geometry:(steamvr_cloud::metal::Geometry)geometry
                                surfaces:(NSArray<IOSurface*>*)surfaces
                                  events:(NSArray<MTLSharedEventHandle*>*)events
                                   error:(NSError* _Nullable* _Nullable)error;

// Encode blocks record work into the supplied command buffer. They may return
// NO before commit. Completion runs asynchronously after the GPU terminates.
- (BOOL)writeFrame:(const steamvr_cloud::metal::Frame&)frame
             queue:(id<MTLCommandQueue>)queue
            encode:(SVRCMetalEncode)encode
        completion:(SVRCMetalCompletion)completion
             error:(NSError* _Nullable* _Nullable)error;

- (BOOL)readFrame:(const steamvr_cloud::metal::Frame&)frame
            queue:(id<MTLCommandQueue>)queue
           encode:(SVRCMetalEncode)encode
       completion:(SVRCMetalCompletion)completion
            error:(NSError* _Nullable* _Nullable)error;

// Closes command admission. Previously committed commands retain their objects
// and deliver their own completion callbacks.
- (void)invalidate;

+ (instancetype)new NS_UNAVAILABLE;
- (instancetype)init NS_UNAVAILABLE;

@end

[[nodiscard]] id<MTLDevice> _Nullable SVRCMetalDeviceForRegistryID(std::uint64_t registryID);

NS_ASSUME_NONNULL_END

#endif
