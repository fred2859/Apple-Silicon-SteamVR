#import <steamvr_cloud/metal/apple_stereo.h>
#import <IOSurface/IOSurface.h>

using namespace steamvr_cloud::metal;

namespace {

constexpr OSType surface_bgra = (std::uint32_t{'B'} << 24) | (std::uint32_t{'G'} << 16) |
                                (std::uint32_t{'R'} << 8) | std::uint32_t{'A'};

void set_error(NSError** error, NSString* reason) {
    if (error) {
        *error = [NSError errorWithDomain:@"SteamVRCloud.Metal" code:1
                                 userInfo:@{NSLocalizedDescriptionKey: reason}];
    }
}

bool valid_scope(id<MTLDevice> device, PoolKey pool, std::uint32_t slot, Geometry geometry) {
    return device && pool.device_registry_id != 0 && device.registryID == pool.device_registry_id &&
           pool.session != 0 && pool.epoch != 0 && pool.revision != 0 && slot < max_slots && geometry.valid();
}

IOSurface* make_surface(Geometry geometry) {
    NSDictionary* properties = @{
        (__bridge NSString*)kIOSurfaceWidth: @(geometry.width),
        (__bridge NSString*)kIOSurfaceHeight: @(geometry.height),
        (__bridge NSString*)kIOSurfaceBytesPerElement: @4,
        (__bridge NSString*)kIOSurfaceBytesPerRow: @(geometry.row_bytes),
        (__bridge NSString*)kIOSurfacePixelFormat: @(surface_bgra),
    };
    return CFBridgingRelease(IOSurfaceCreate((__bridge CFDictionaryRef)properties));
}

bool matches_geometry(IOSurfaceRef surface, Geometry expected) {
    return IOSurfaceGetPlaneCount(surface) == 0 && IOSurfaceGetPixelFormat(surface) == surface_bgra &&
           IOSurfaceGetWidth(surface) == expected.width && IOSurfaceGetHeight(surface) == expected.height &&
           IOSurfaceGetBytesPerElement(surface) == 4 && IOSurfaceGetBytesPerRow(surface) == expected.row_bytes &&
           IOSurfaceGetAllocSize(surface) >= std::uint64_t{expected.row_bytes} * expected.height &&
           IOSurfaceGetAllocSize(surface) <= max_eye_bytes;
}

GpuResult gpu_result(id<MTLCommandBuffer> command) {
    if (command.status == MTLCommandBufferStatusCompleted && command.error == nil) {
        return GpuResult::completed;
    }
    const auto error = command.error;
    if ([error.domain isEqualToString:MTLCommandBufferErrorDomain] && error.code == MTLCommandBufferErrorDeviceRemoved) {
        return GpuResult::device_removed;
    }
    return GpuResult::failed;
}

} // namespace

@interface SVRCMetalStereoSlot ()

- (nullable instancetype)initWithDevice:(id<MTLDevice>)device
                                   pool:(PoolKey)pool
                                   slot:(std::uint32_t)slot
                               geometry:(Geometry)geometry
                               surfaces:(NSArray<IOSurface*>*)surfaces
                                  ready:(id<MTLSharedEvent>)ready
                                retired:(id<MTLSharedEvent>)retired
                               producer:(BOOL)producer
                             eventHandles:(NSArray<MTLSharedEventHandle*>*)handles
                                  error:(NSError**)error;

- (BOOL)recordFrame:(const Frame&)frame
              queue:(id<MTLCommandQueue>)queue
              write:(BOOL)write
             encode:(SVRCMetalEncode)encode
         completion:(SVRCMetalCompletion)completion
              error:(NSError**)error;

@end

@implementation SVRCMetalStereoSlot {
    NSArray<id<MTLTexture>>* _views;
    id<MTLSharedEvent> _ready;
    id<MTLSharedEvent> _retired;
    BOOL _producer;
    BOOL _commandActive;
    BOOL _quarantined;
}

+ (instancetype)createOnDevice:(id<MTLDevice>)device
                           pool:(PoolKey)pool
                           slot:(std::uint32_t)slot
                       geometry:(Geometry)geometry
                          error:(NSError**)error {
    if (!valid_scope(device, pool, slot, geometry)) {
        set_error(error, @"Invalid stereo pool scope, device or geometry");
        return nil;
    }
    IOSurface* left = make_surface(geometry);
    IOSurface* right = make_surface(geometry);
    id<MTLSharedEvent> ready = [device newSharedEvent];
    id<MTLSharedEvent> retired = [device newSharedEvent];
    if (!left || !right || !ready || !retired) {
        set_error(error, @"Could not allocate two IOSurfaces and two Metal shared events");
        return nil;
    }
    const auto base = timeline_base(slot);
    ready.signaledValue = base.ready;
    retired.signaledValue = base.retired;
    MTLSharedEventHandle* readyHandle = [ready newSharedEventHandle];
    MTLSharedEventHandle* retiredHandle = [retired newSharedEventHandle];
    if (!readyHandle || !retiredHandle) {
        set_error(error, @"Could not create both Metal shared event handles");
        return nil;
    }
    return [[self alloc] initWithDevice:device pool:pool slot:slot geometry:geometry
                               surfaces:@[left, right] ready:ready retired:retired
                                producer:YES eventHandles:@[readyHandle, retiredHandle] error:error];
}

+ (instancetype)importOnDevice:(id<MTLDevice>)device
                            pool:(PoolKey)pool
                            slot:(std::uint32_t)slot
                        geometry:(Geometry)geometry
                        surfaces:(NSArray<IOSurface*>*)surfaces
                          events:(NSArray<MTLSharedEventHandle*>*)events
                           error:(NSError**)error {
    if (!valid_scope(device, pool, slot, geometry) || surfaces.count != 2 || events.count != 2 ||
        ![surfaces[0] isKindOfClass:[IOSurface class]] || ![surfaces[1] isKindOfClass:[IOSurface class]] ||
        ![events[0] isKindOfClass:[MTLSharedEventHandle class]] ||
        ![events[1] isKindOfClass:[MTLSharedEventHandle class]]) {
        set_error(error, @"Invalid imported stereo slot or handle count");
        return nil;
    }
    id<MTLSharedEvent> ready = [device newSharedEventWithHandle:events[0]];
    id<MTLSharedEvent> retired = [device newSharedEventWithHandle:events[1]];
    if (!ready || !retired) {
        set_error(error, @"Could not import both Metal shared event handles");
        return nil;
    }
    return [[self alloc] initWithDevice:device pool:pool slot:slot geometry:geometry
                               surfaces:surfaces ready:ready retired:retired producer:NO
                           eventHandles:events error:error];
}

- (instancetype)initWithDevice:(id<MTLDevice>)device
                           pool:(PoolKey)pool
                           slot:(std::uint32_t)slot
                       geometry:(Geometry)geometry
                       surfaces:(NSArray<IOSurface*>*)surfaces
                          ready:(id<MTLSharedEvent>)ready
                        retired:(id<MTLSharedEvent>)retired
                       producer:(BOOL)producer
                   eventHandles:(NSArray<MTLSharedEventHandle*>*)handles
                          error:(NSError**)error {
    const Timeline initial{ready.signaledValue, retired.signaledValue};
    IOSurfaceRef left = (__bridge IOSurfaceRef)surfaces[0];
    IOSurfaceRef right = (__bridge IOSurfaceRef)surfaces[1];
    const auto leftID = IOSurfaceGetID(left);
    const auto rightID = IOSurfaceGetID(right);
    if (initial != timeline_base(slot) || leftID == 0 || rightID == 0 || leftID == rightID ||
        !matches_geometry(left, geometry) || !matches_geometry(right, geometry)) {
        set_error(error, @"Stereo surfaces or newly imported event baselines do not match registration");
        return nil;
    }

    MTLTextureDescriptor* view = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                                    width:geometry.width height:geometry.height mipmapped:NO];
    view.storageMode = MTLStorageModeShared;
    view.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
    id<MTLTexture> leftView = [device newTextureWithDescriptor:view iosurface:left plane:0];
    id<MTLTexture> rightView = [device newTextureWithDescriptor:view iosurface:right plane:0];
    if (!leftView || !rightView || leftView.device != device || rightView.device != device) {
        set_error(error, @"Could not create both IOSurface texture views on the requested device");
        return nil;
    }

    self = [super init];
    if (self) {
        _device = device;
        _surfaces = [surfaces copy];
        _eventHandles = [handles copy];
        _views = @[leftView, rightView];
        _ready = ready;
        _retired = retired;
        _producer = producer;
        _registration = SlotRegistration{pool, slot, geometry, {leftID, rightID},
                                         {IOSurfaceGetAllocSize(left), IOSurfaceGetAllocSize(right)}, initial};
    }
    return self;
}

- (Timeline)timeline {
    return {_ready.signaledValue, _retired.signaledValue};
}

- (void)invalidate {
    @synchronized(self) {
        _quarantined = YES;
    }
}

- (BOOL)writeFrame:(const Frame&)frame queue:(id<MTLCommandQueue>)queue encode:(SVRCMetalEncode)encode
        completion:(SVRCMetalCompletion)completion error:(NSError**)error {
    return [self recordFrame:frame queue:queue write:YES encode:encode completion:completion error:error];
}

- (BOOL)readFrame:(const Frame&)frame queue:(id<MTLCommandQueue>)queue encode:(SVRCMetalEncode)encode
       completion:(SVRCMetalCompletion)completion error:(NSError**)error {
    return [self recordFrame:frame queue:queue write:NO encode:encode completion:completion error:error];
}

- (BOOL)recordFrame:(const Frame&)frame queue:(id<MTLCommandQueue>)queue write:(BOOL)write
             encode:(SVRCMetalEncode)encode completion:(SVRCMetalCompletion)completion error:(NSError**)error {
    const auto base = timeline_base(_registration.slot);
    const auto readyOffset = frame.values.ready - base.ready;
    const auto retiredOffset = frame.values.retired - base.retired;
    if (frame.pool != _registration.pool || frame.slot != _registration.slot || frame.id == 0 ||
        readyOffset == 0 || readyOffset >= timeline_span || readyOffset != retiredOffset ||
        write != _producer || queue.device != _device || !encode || !completion) {
        set_error(error, @"Frame, queue or callbacks do not match this stereo slot");
        return NO;
    }

    const Timeline expected{write ? frame.values.ready - 1 : frame.values.ready, frame.values.retired - 1};
    @synchronized(self) {
        if (_quarantined || _commandActive || self.timeline != expected) {
            set_error(error, @"Stereo slot has an in-flight command or unexpected event values");
            return NO;
        }
        _commandActive = YES;
    }
    id<MTLCommandBuffer> command = [queue commandBuffer];
    if (command) {
        [command encodeWaitForEvent:(write ? _retired : _ready)
                             value:(write ? expected.retired : expected.ready)];
    }
    if (!command || !encode(command, _views[0], _views[1])) {
        @synchronized(self) {
            _commandActive = NO;
            _quarantined = YES;
        }
        set_error(error, @"Could not encode the stereo command buffer");
        return NO;
    }
    const Timeline expectedCompletion{frame.values.ready, write ? expected.retired : frame.values.retired};
    @synchronized(self) {
        if (_quarantined) {
            _commandActive = NO;
            set_error(error, @"Stereo slot was invalidated before command commit");
            return NO;
        }
        [command encodeSignalEvent:(write ? _ready : _retired)
                             value:(write ? frame.values.ready : frame.values.retired)];
        [command addCompletedHandler:^(id<MTLCommandBuffer> completed) {
            Timeline observed;
            const auto result = gpu_result(completed);
            @synchronized(self) {
                observed = self.timeline;
                self->_commandActive = NO;
                if (result != GpuResult::completed || observed != expectedCompletion) {
                    self->_quarantined = YES;
                }
            }
            completion(result, observed, completed.error);
        }];
        [command commit];
    }
    return YES;
}

@end

id<MTLDevice> SVRCMetalDeviceForRegistryID(std::uint64_t registryID) {
    for (id<MTLDevice> device in MTLCopyAllDevices()) {
        if (device.registryID == registryID) {
            return device;
        }
    }
    return nil;
}
