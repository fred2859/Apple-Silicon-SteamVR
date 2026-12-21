#import <steamvr_cloud/darwin_ipc/control.h>
#import <dispatch/dispatch.h>

#include <cstdint>
#include <cstdlib>
#include <iostream>

namespace {

void check(bool condition, const char* message) {
    if (!condition) {
        std::cerr << message << '\n';
        std::exit(EXIT_FAILURE);
    }
}

bool wait(dispatch_semaphore_t semaphore) {
    return dispatch_semaphore_wait(semaphore, dispatch_time(DISPATCH_TIME_NOW, 10 * NSEC_PER_SEC)) == 0;
}

SVRCControlStatus call(void (^start)(SVRCControlReply)) {
    dispatch_semaphore_t done = dispatch_semaphore_create(0);
    __block SVRCControlStatus status = SVRCControlTransportFailed;
    start(^(SVRCControlStatus result) {
        status = result;
        dispatch_semaphore_signal(done);
    });
    check(wait(done), "XPC reply timed out");
    return status;
}

IOSurface* make_surface() {
    constexpr std::uint32_t bgra = 0x42475241;
    NSDictionary* properties = @{
        (__bridge NSString*)kIOSurfaceWidth: @16,
        (__bridge NSString*)kIOSurfaceHeight: @8,
        (__bridge NSString*)kIOSurfaceBytesPerElement: @4,
        (__bridge NSString*)kIOSurfaceBytesPerRow: @64,
        (__bridge NSString*)kIOSurfacePixelFormat: @(bgra),
        (__bridge NSString*)kIOSurfaceAllocSize: @512,
    };
    return (__bridge_transfer IOSurface*)IOSurfaceCreate((__bridge CFDictionaryRef)properties);
}

} // namespace

@interface SmokeHandler : NSObject <SVRCControlHandler>
@property(nonatomic, strong) id<MTLDevice> device;
@property(nonatomic, strong) dispatch_semaphore_t disconnected;
@property(nonatomic) IOSurfaceID left;
@property(nonatomic) IOSurfaceID right;
@end

@implementation SmokeHandler
- (SVRCControlStatus)controlRequest:(SVRCControlKind)kind session:(uint64_t)session
                              epoch:(uint64_t)epoch slot:(uint32_t)slot metadata:(NSData*)metadata
                           surfaces:(NSArray<IOSurface*>*)surfaces
                             events:(NSArray<MTLSharedEventHandle*>*)events {
    if (session != 42 || epoch != 1) {
        return SVRCControlRejected;
    }
    if (kind == SVRCControlOpen) {
        return slot == 1 ? SVRCControlOK : SVRCControlRejected;
    }
    if (kind == SVRCControlRegisterSlot) {
        if (slot != 0 || metadata.length != 1 ||
            IOSurfaceGetID((__bridge IOSurfaceRef)surfaces[0]) != self.left ||
            IOSurfaceGetID((__bridge IOSurfaceRef)surfaces[1]) != self.right) {
            return SVRCControlRejected;
        }
        id<MTLSharedEvent> ready = [self.device newSharedEventWithHandle:events[0]];
        id<MTLSharedEvent> retired = [self.device newSharedEventWithHandle:events[1]];
        if (ready == nil || retired == nil || ready.signaledValue != 8 || retired.signaledValue != 0) {
            return SVRCControlRejected;
        }
        retired.signaledValue = 9;
    }
    return SVRCControlOK;
}

- (void)controlDisconnectedSession:(uint64_t)session epoch:(uint64_t)epoch {
    check(session == 42 && epoch == 1, "cleanup must identify the disconnected session");
    dispatch_semaphore_signal(self.disconnected);
}
@end

int main(int argc, const char** argv) {
    @autoreleasepool {
        check(argc == 2, "pass the test process's exact CDHash");
        NSString* hash = [NSString stringWithUTF8String:argv[1]];
        SmokeHandler* handler = [SmokeHandler new];
        handler.device = MTLCreateSystemDefaultDevice();
        handler.disconnected = dispatch_semaphore_create(0);
        check(handler.device != nil, "a Metal device is required");
        IOSurface* left = make_surface();
        IOSurface* right = make_surface();
        check(left != nil && right != nil, "IOSurface creation failed");
        handler.left = IOSurfaceGetID((__bridge IOSurfaceRef)left);
        handler.right = IOSurfaceGetID((__bridge IOSurfaceRef)right);
        id<MTLSharedEvent> ready = [handler.device newSharedEvent];
        id<MTLSharedEvent> retired = [handler.device newSharedEvent];
        check(ready != nil && retired != nil, "Metal shared events are required");
        ready.signaledValue = 8;
        MTLSharedEventHandle* readyHandle = [ready newSharedEventHandle];
        MTLSharedEventHandle* retiredHandle = [retired newSharedEventHandle];
        check(readyHandle != nil && retiredHandle != nil, "Metal shared event handles are required");

        NSError* error = nil;
        SVRCControlServer* server = [SVRCControlServer anonymousServerWithClientCDHash:hash
                                                                               route:1 handler:handler
                                                                               error:&error];
        if (server == nil) {
            std::cerr << error.localizedDescription.UTF8String << '\n';
        }
        check(server != nil, "signed anonymous server setup failed");
        [server resume];
        check([SVRCControlClient clientWithEndpoint:server.endpoint serverCDHash:@"*"
                                             error:&error] == nil, "wildcard requirement accepted");
        SVRCControlClient* wrong = [SVRCControlClient clientWithEndpoint:server.endpoint
          serverCDHash:@"0000000000000000000000000000000000000000" error:&error];
        check(wrong != nil, "well-formed wrong requirement did not create a test client");
        const auto denied = call(^(SVRCControlReply reply) {
            [wrong openSession:42 epoch:1 route:1 reply:reply];
        });
        check(denied == SVRCControlDisconnected || denied == SVRCControlTransportFailed,
              "peer with the wrong code identity was admitted");
        [wrong invalidate];

        SVRCControlClient* client = [SVRCControlClient clientWithEndpoint:server.endpoint
                                                           serverCDHash:hash error:&error];
        check(client != nil, "signed anonymous client setup failed");
        check(call(^(SVRCControlReply reply) {
            [client openSession:42 epoch:1 route:1 reply:reply];
        }) == SVRCControlOK, "signed session open failed");
        const std::uint8_t marker = 1;
        NSData* metadata = [NSData dataWithBytes:&marker length:sizeof(marker)];
        check(call(^(SVRCControlReply reply) {
            [client submitSlot:0 metadata:metadata reply:reply];
        }) == SVRCControlWrongPhase, "unregistered slot accepted");
        check(call(^(SVRCControlReply reply) {
            [client registerSlot:0 metadata:metadata surfaces:@[left, right]
                            events:@[readyHandle, retiredHandle] reply:reply];
        }) == SVRCControlOK, "native handle transfer failed");
        check(retired.signaledValue == 9, "remote event did not share the original timeline");
        check(call(^(SVRCControlReply reply) {
            [client submitSlot:0 metadata:metadata reply:reply];
        }) == SVRCControlOK, "registered slot was not available to its owner");
        [client invalidate];
        check(wait(handler.disconnected), "peer disconnect cleanup did not run");
        [server invalidate];
        std::cout << "Darwin signed XPC handle smoke test passed\n";
    }
}
