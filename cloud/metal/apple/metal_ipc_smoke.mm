#import <steamvr_cloud/darwin_ipc/control.h>
#import <steamvr_cloud/metal/apple_stereo.h>
#import <dispatch/dispatch.h>

#include "harness_wire.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <thread>

using namespace steamvr_cloud;
using namespace steamvr_cloud::metal;
using namespace steamvr_cloud::metal::harness;

namespace {

using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

constexpr auto route = static_cast<std::uint8_t>(Route::index_native);
constexpr Geometry geometry{64, 64, 256};
constexpr std::size_t buffer_stride = 256;
using Pixel = std::array<std::uint8_t, 4>;
constexpr Pixel red{0, 0, 255, 255};
constexpr Pixel green{0, 255, 0, 255};
constexpr Pixel blue{255, 0, 0, 255};

NSData* data_for(const Record& record) {
    const auto bytes = encode(record);
    return [NSData dataWithBytes:bytes.data() length:bytes.size()];
}

dispatch_time_t dispatch_deadline(Clock::time_point deadline) {
    const auto remaining = std::chrono::duration_cast<std::chrono::nanoseconds>(deadline - Clock::now());
    return dispatch_time(DISPATCH_TIME_NOW, std::max<std::int64_t>(0, remaining.count()));
}

SVRCControlStatus request(Clock::time_point deadline, void (^start)(SVRCControlReply)) {
    const auto done = dispatch_semaphore_create(0);
    __block SVRCControlStatus status = SVRCControlTransportFailed;
    start(^(SVRCControlStatus response) {
        status = response;
        dispatch_semaphore_signal(done);
    });
    return dispatch_semaphore_wait(done, dispatch_deadline(deadline)) == 0 ? status : SVRCControlTransportFailed;
}

SVRCControlStatus as_control(Error error) {
    switch (error) {
    case Error::none:
        return SVRCControlOK;
    case Error::busy:
    case Error::pending:
        return SVRCControlBusy;
    case Error::wrong_phase:
        return SVRCControlWrongPhase;
    default:
        return SVRCControlRejected;
    }
}

bool expected_pixels(const void* content, std::uint64_t frame_id) {
    auto* bytes = static_cast<const std::uint8_t*>(content);
    const auto& left = frame_id == 1 ? red : blue;
    const auto& right = frame_id == 1 ? green : red;
    return bytes && std::equal(left.begin(), left.end(), bytes) &&
           std::equal(right.begin(), right.end(), bytes + buffer_stride);
}

void log_error(const char* operation, NSError* error) {
    const auto* reason = error.localizedDescription.UTF8String;
    std::fprintf(stderr, "%s: %s\n", operation, reason ? reason : "unavailable");
}

} // namespace

@interface StereoSmokeHandler : NSObject <SVRCControlHandler>
@end

@implementation StereoSmokeHandler {
    std::mutex _lock;
    std::unique_ptr<core::Service> _service;
    std::shared_ptr<StereoPool> _pool;
    std::shared_ptr<StereoPool> _quarantinedPool;
    SVRCMetalStereoSlot* _slot;
    SVRCMetalStereoSlot* _quarantinedSlot;
    id<MTLCommandQueue> _queue;
    SessionId _session;
    Epoch _epoch;
    Epoch _nextEpoch;
    std::optional<Frame> _validated;
}

- (instancetype)init {
    self = [super init];
    if (self) {
        _service = std::make_unique<core::Service>(1, 1);
        _nextEpoch = 1;
    }
    return self;
}

- (SVRCControlStatus)openSession:(SessionId)session epoch:(Epoch)epoch selector:(uint32_t)selector {
    if (_session != 0 || (_quarantinedPool && _service->slot_status(0).value.quarantined)) {
        return SVRCControlBusy;
    }
    if (session != epoch || epoch != _nextEpoch || epoch > 2 || selector != route) {
        return SVRCControlRejected;
    }
    constexpr std::array<core::Service::DeviceId, 1> offscreen_fixture{1};
    if (_service->start({session, epoch, Route::index_native}) != core::ServiceError::none ||
        _service->begin_negotiation(epoch) != core::ServiceError::none ||
        _service->mark_devices_ready(epoch, offscreen_fixture) != core::ServiceError::none ||
        _service->mark_display_ready(epoch) != core::ServiceError::none ||
        _service->run(epoch) != core::ServiceError::none) {
        if (_service->begin_drain(epoch) == core::ServiceError::none) {
            (void)_service->finish_drain(epoch);
        }
        return SVRCControlRejected;
    }
    _quarantinedPool.reset();
    _quarantinedSlot = nil;
    _session = session;
    _epoch = epoch;
    ++_nextEpoch;
    return SVRCControlOK;
}

- (void)endSession:(Failure)failure {
    [_slot invalidate];
    if (_pool) {
        _pool->invalidate(failure);
    }
    if (_service->begin_drain(_epoch) == core::ServiceError::none) {
        (void)_service->finish_drain(_epoch);
    }
    if (_service->slot_status(0).value.quarantined) {
        _quarantinedPool = _pool;
        _quarantinedSlot = _slot;
        std::fprintf(stderr, "QUARANTINED epoch=%llu\n", static_cast<unsigned long long>(_epoch));
        std::fflush(stderr);
    }
    _pool.reset();
    _slot = nil;
    _queue = nil;
    _session = 0;
    _epoch = 0;
    _validated.reset();
}

- (SVRCControlStatus)registerRecord:(const Record&)record
                           surfaces:(NSArray<IOSurface*>*)surfaces events:(NSArray<MTLSharedEventHandle*>*)events {
    if (_pool || record.geometry != geometry || record.frame.pool.revision != 1) {
        return SVRCControlRejected;
    }
    const auto key = record.frame.pool;
    id<MTLDevice> device = SVRCMetalDeviceForRegistryID(key.device_registry_id);
    const auto grant = _service->route_grant(key.epoch);
    if (!device || !grant) {
        return SVRCControlRejected;
    }
    NSError* error = nil;
    SVRCMetalStereoSlot* slot = [SVRCMetalStereoSlot importOnDevice:device pool:key slot:record.frame.slot
                                                      geometry:record.geometry surfaces:surfaces events:events error:&error];
    id<MTLCommandQueue> queue = [device newCommandQueue];
    if (!slot || !queue) {
        log_error("compositor slot import", error);
        return SVRCControlRejected;
    }
    auto pool = std::make_shared<StereoPool>(*_service, grant.value, key, 1);
    if (const auto result = pool->register_slot(slot.registration); result != Error::none) {
        return as_control(result);
    }
    _pool = std::move(pool);
    _slot = slot;
    _queue = queue;
    return SVRCControlOK;
}

- (SVRCControlStatus)reserveRecord:(const Frame&)frame {
    if (frame.pool != _slot.registration.pool || frame.id > 2 ||
        _slot.timeline != Timeline{frame.values.ready - 1, frame.values.retired - 1}) {
        return SVRCControlRejected;
    }
    const auto reservation = _pool->reserve(frame.id, frame.target_ns, frame.pose_sequence);
    if (reservation.error != Error::none) {
        return as_control(reservation.error);
    }
    if (reservation.frame != frame) {
        _pool->invalidate(Failure::bad_event);
        return SVRCControlRejected;
    }
    return as_control(_pool->submit(frame, _slot.timeline));
}

- (SVRCControlStatus)receiveProducer:(Frame)frame result:(GpuResult)result {
    auto pool = _pool;
    const auto observed = _slot.timeline;
    if (const auto error = pool->complete_producer(frame, result, observed); error != Error::none) {
        return as_control(error);
    }
    if (const auto error = pool->claim_reader(frame, observed); error != Error::none) {
        return as_control(error);
    }
    id<MTLBuffer> pixels = [_slot.device newBufferWithLength:buffer_stride * 2 options:MTLResourceStorageModeShared];
    if (!pixels) {
        pool->invalidate(Failure::gpu_error);
        return SVRCControlRejected;
    }
    NSError* error = nil;
    const auto started = [_slot readFrame:frame queue:_queue encode:^BOOL(id<MTLCommandBuffer> command,
                                                                         id<MTLTexture> left, id<MTLTexture> right) {
        id<MTLBlitCommandEncoder> blit = [command blitCommandEncoder];
        if (!blit) {
            return NO;
        }
        [blit copyFromTexture:left sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0)
                   sourceSize:MTLSizeMake(1, 1, 1) toBuffer:pixels destinationOffset:0
        destinationBytesPerRow:buffer_stride destinationBytesPerImage:buffer_stride];
        [blit copyFromTexture:right sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0)
                   sourceSize:MTLSizeMake(1, 1, 1) toBuffer:pixels destinationOffset:buffer_stride
        destinationBytesPerRow:buffer_stride destinationBytesPerImage:buffer_stride];
        [blit endEncoding];
        return YES;
    } completion:^(GpuResult completed, Timeline signaled, NSError* completionError) {
        const std::lock_guard lock(self->_lock);
        if (completed == GpuResult::completed && !expected_pixels(pixels.contents, frame.id)) {
            pool->invalidate(Failure::invalid_output);
            std::fprintf(stderr, "Unexpected stereo readback for frame %llu\n",
                         static_cast<unsigned long long>(frame.id));
        }
        const auto completion = pool->complete_reader(frame, completed, signaled);
        if (completion == Error::none && self->_pool == pool) {
            self->_validated = frame;
        } else if (completion != Error::quarantined) {
            log_error("compositor GPU completion", completionError);
        }
    } error:&error];
    if (!started) {
        pool->invalidate(Failure::gpu_error);
        log_error("compositor GPU submission", error);
        return SVRCControlRejected;
    }
    return SVRCControlOK;
}

- (SVRCControlStatus)releaseFrame:(const Frame&)frame {
    if (_pool->failure()) {
        return SVRCControlRejected;
    }
    if (_validated != frame) {
        const auto state = _pool->inspect(frame.slot);
        return state && state->frame == frame && state->phase == Phase::reading
                   ? SVRCControlBusy : SVRCControlRejected;
    }
    const auto result = _pool->release_output(frame, _slot.timeline);
    if (result == Error::none) {
        _validated.reset();
        std::fprintf(stderr, "STEREO VERIFIED epoch=%llu frame=%llu\n", static_cast<unsigned long long>(_epoch),
                     static_cast<unsigned long long>(frame.id));
        std::fflush(stderr);
    }
    return as_control(result);
}

- (SVRCControlStatus)controlRequest:(SVRCControlKind)kind session:(std::uint64_t)session
                             epoch:(std::uint64_t)epoch slot:(std::uint32_t)slot metadata:(NSData*)metadata
                          surfaces:(NSArray<IOSurface*>*)surfaces events:(NSArray<MTLSharedEventHandle*>*)events {
    const std::lock_guard lock(_lock);
    if (kind == SVRCControlOpen) {
        return [self openSession:session epoch:epoch selector:slot];
    }
    if (_session != session || _epoch != epoch) {
        return SVRCControlRejected;
    }
    if (kind == SVRCControlClose) {
        [self endSession:Failure::route_revoked];
        return SVRCControlOK;
    }
    const auto record = decode({static_cast<const std::byte*>(metadata.bytes), metadata.length});
    if (!record || record->frame.pool.session != session || record->frame.pool.epoch != epoch ||
        record->frame.slot != slot || slot != 0) {
        return SVRCControlInvalidWire;
    }
    if (record->operation == Operation::register_slot && kind == SVRCControlRegisterSlot) {
        return [self registerRecord:*record surfaces:surfaces events:events];
    }
    if (!_pool || !_slot || _slot.registration.pool != record->frame.pool) {
        return SVRCControlWrongPhase;
    }
    if (kind == SVRCControlReleaseSlot && record->operation == Operation::release) {
        return [self releaseFrame:record->frame];
    }
    if (kind == SVRCControlSubmitSlot) {
        switch (record->operation) {
        case Operation::reserve_submit:
            return [self reserveRecord:record->frame];
        case Operation::producer_completed:
            return [self receiveProducer:record->frame result:GpuResult::completed];
        case Operation::producer_failed:
            return [self receiveProducer:record->frame result:GpuResult::failed];
        case Operation::producer_device_removed:
            return [self receiveProducer:record->frame result:GpuResult::device_removed];
        default:
            break;
        }
    }
    return SVRCControlInvalidWire;
}

- (void)controlDisconnectedSession:(std::uint64_t)session epoch:(std::uint64_t)epoch {
    const std::lock_guard lock(_lock);
    if (_session == session && _epoch == epoch) {
        [self endSession:Failure::peer_lost];
    }
}

@end

namespace {

bool encode_eye(id<MTLCommandBuffer> command, id<MTLTexture> texture, MTLClearColor color) {
    MTLRenderPassDescriptor* pass = [MTLRenderPassDescriptor renderPassDescriptor];
    pass.colorAttachments[0].texture = texture;
    pass.colorAttachments[0].loadAction = MTLLoadActionClear;
    pass.colorAttachments[0].storeAction = MTLStoreActionStore;
    pass.colorAttachments[0].clearColor = color;
    id<MTLRenderCommandEncoder> render = [command renderCommandEncoderWithDescriptor:pass];
    [render endEncoding];
    return render != nil;
}

Operation produce(SVRCMetalStereoSlot* slot, id<MTLCommandQueue> queue, Frame frame, Clock::time_point deadline) {
    const auto done = dispatch_semaphore_create(0);
    __block GpuResult result = GpuResult::pending;
    NSError* error = nil;
    const BOOL recorded = [slot writeFrame:frame queue:queue encode:^BOOL(id<MTLCommandBuffer> command,
                                                                          id<MTLTexture> left, id<MTLTexture> right) {
        return encode_eye(command, left, frame.id == 1 ? MTLClearColorMake(1, 0, 0, 1)
                                                       : MTLClearColorMake(0, 0, 1, 1)) &&
               encode_eye(command, right, frame.id == 1 ? MTLClearColorMake(0, 1, 0, 1)
                                                         : MTLClearColorMake(1, 0, 0, 1));
    } completion:^(GpuResult completed, Timeline observed, NSError* completionError) {
        if (completed == GpuResult::completed &&
            observed != Timeline{frame.values.ready, frame.values.retired - 1}) {
            completed = GpuResult::failed;
        }
        if (completed != GpuResult::completed) {
            log_error("producer GPU completion", completionError);
        }
        result = completed;
        dispatch_semaphore_signal(done);
    } error:&error];
    if (!recorded || dispatch_semaphore_wait(done, dispatch_deadline(deadline)) != 0) {
        log_error("producer GPU submission or deadline", error);
        return Operation::producer_failed;
    }
    if (result == GpuResult::completed) {
        return Operation::producer_completed;
    }
    return result == GpuResult::device_removed ? Operation::producer_device_removed : Operation::producer_failed;
}

bool run_producer(SVRCControlClient* client, bool abandon) {
    id<MTLDevice> device = MTLCreateSystemDefaultDevice();
    if (!device) {
        std::fprintf(stderr, "No default Metal device\n");
        return false;
    }
    const Epoch epoch = abandon ? 2 : 1;
    const PoolKey key{epoch, epoch, 1, device.registryID};
    NSError* error = nil;
    auto* slot = [SVRCMetalStereoSlot createOnDevice:device pool:key slot:0 geometry:geometry error:&error];
    id<MTLCommandQueue> queue = [device newCommandQueue];
    if (!slot || !queue) {
        log_error("producer slot allocation", error);
        return false;
    }
    if (request(Clock::now() + 5s, ^(SVRCControlReply reply) {
            [client openSession:key.session epoch:key.epoch route:route reply:reply];
        }) != SVRCControlOK) {
        std::fprintf(stderr, "Authenticated open failed or timed out\n");
        return false;
    }
    NSData* registration = data_for({Operation::register_slot, Frame{key}, geometry});
    if (request(Clock::now() + 5s, ^(SVRCControlReply reply) {
            [client registerSlot:0 metadata:registration surfaces:slot.surfaces events:slot.eventHandles reply:reply];
        }) != SVRCControlOK) {
        std::fprintf(stderr, "Stereo slot registration failed or timed out\n");
        return false;
    }

    const auto base = timeline_base(0);
    for (std::uint64_t id = 1; id <= 2; ++id) {
        const Frame frame{key, id, id * 1'000'000, id, 0, {base.ready + id, base.retired + id}};
        const auto deadline = Clock::now() + 10s;
        NSData* reserve = data_for({Operation::reserve_submit, frame, {}});
        if (request(deadline, ^(SVRCControlReply reply) {
                [client submitSlot:0 metadata:reserve reply:reply];
            }) != SVRCControlOK) {
            std::fprintf(stderr, "Stereo reservation or submission failed\n");
            return false;
        }
        if (abandon) {
            std::printf("Disconnected an admitted producer before any GPU completion\n");
            return true;
        }

        const auto outcome = produce(slot, queue, frame, deadline);
        NSData* done = data_for({outcome, frame, {}});
        const auto status = request(deadline, ^(SVRCControlReply reply) {
            [client submitSlot:0 metadata:done reply:reply];
        });
        if (outcome != Operation::producer_completed || status != SVRCControlOK) {
            std::fprintf(stderr, "Producer completion did not admit the compositor\n");
            return false;
        }
        NSData* release = data_for({Operation::release, frame, {}});
        SVRCControlStatus releaseStatus = SVRCControlBusy;
        while (releaseStatus == SVRCControlBusy && Clock::now() < deadline) {
            releaseStatus = request(deadline, ^(SVRCControlReply reply) {
                [client releaseSlot:0 metadata:release reply:reply];
            });
            if (releaseStatus == SVRCControlBusy) {
                std::this_thread::sleep_for(5ms);
            }
        }
        if (releaseStatus != SVRCControlOK || slot.timeline != frame.values) {
            std::fprintf(stderr, "Compositor retirement proof did not arrive before the deadline\n");
            return false;
        }
    }
    if (request(Clock::now() + 5s, ^(SVRCControlReply reply) { [client closeWithReply:reply]; }) != SVRCControlOK) {
        return false;
    }
    std::printf("Two offscreen stereo frames verified by a separate compositor process\n");
    return true;
}

} // namespace

int main(int argc, const char* argv[]) {
    @autoreleasepool {
        if (argc < 5 || argc > 6) {
            std::fprintf(stderr, "usage: metal_ipc_smoke server|producer MachService TeamID signing-id [abandon]\n");
            return EXIT_FAILURE;
        }
        NSString* command = @(argv[1]);
        NSString* name = @(argv[2]);
        NSError* error = nil;
        auto* identity = [SVRCPeerIdentity identityWithTeamID:@(argv[3]) signingIdentifier:@(argv[4]) error:&error];
        if (!identity) {
            log_error("peer identity", error);
            return EXIT_FAILURE;
        }
        if (argc == 5 && [command isEqualToString:@"server"]) {
            StereoSmokeHandler* handler = [StereoSmokeHandler new];
            __attribute__((objc_precise_lifetime)) SVRCControlServer* server =
                [SVRCControlServer serverWithMachService:name clientIdentity:identity route:route
                                                 handler:handler error:&error];
            if (!server) {
                log_error("Mach service", error);
                return EXIT_FAILURE;
            }
            [server resume];
            dispatch_main();
        }
        const bool abandon = argc == 6 && [@(argv[5]) isEqualToString:@"abandon"];
        if (![command isEqualToString:@"producer"] || (argc == 6 && !abandon)) {
            return EXIT_FAILURE;
        }
        auto* client = [SVRCControlClient clientWithMachService:name serverIdentity:identity error:&error];
        if (!client) {
            log_error("Mach service client", error);
            return EXIT_FAILURE;
        }
        const bool ok = run_producer(client, abandon);
        [client invalidate];
        return ok ? EXIT_SUCCESS : EXIT_FAILURE;
    }
}
