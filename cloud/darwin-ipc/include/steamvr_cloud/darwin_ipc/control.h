#pragma once

#if !defined(__APPLE__) || !defined(__OBJC__)
#error Darwin control requires the Apple SDK and Objective-C or Objective-C++.
#endif

#import <Foundation/Foundation.h>
#import <IOSurface/IOSurface.h>
#import <IOSurface/IOSurfaceObjC.h>
#import <Metal/Metal.h>

NS_ASSUME_NONNULL_BEGIN

typedef NS_ENUM(uint16_t, SVRCControlKind) {
    SVRCControlOpen = 2,
    SVRCControlRegisterSlot,
    SVRCControlSubmitSlot,
    SVRCControlReleaseSlot,
    SVRCControlClose,
};

typedef NS_ENUM(uint16_t, SVRCControlStatus) {
    SVRCControlOK,
    SVRCControlInvalidWire,
    SVRCControlUnsupportedVersion,
    SVRCControlInvalidHandles,
    SVRCControlInvalidIdentity,
    SVRCControlStaleEpoch,
    SVRCControlWrongPeer,
    SVRCControlReplay,
    SVRCControlBusy,
    SVRCControlWrongPhase,
    SVRCControlRejected,
    SVRCControlDisconnected,
    SVRCControlTransportFailed,
};

typedef void (^SVRCControlReply)(SVRCControlStatus status);

@interface SVRCPeerIdentity : NSObject
+ (nullable instancetype)identityWithTeamID:(NSString *)teamID
                           signingIdentifier:(NSString *)identifier
                                        error:(NSError * _Nullable * _Nullable)error;
- (instancetype)init NS_UNAVAILABLE;
+ (instancetype)new NS_UNAVAILABLE;
@end

@protocol SVRCControlHandler <NSObject>
// Called on the server's serial queue. The slot argument contains the route
// selector for Open. The handler must authorize the session and epoch against
// the local route manager and validate all app-specific metadata and timelines.
// Return OK after admission. A retryable or rejected result must leave no
// admitted work, resource ownership changes or timeline side effects.
- (SVRCControlStatus)controlRequest:(SVRCControlKind)kind
                            session:(uint64_t)session
                              epoch:(uint64_t)epoch
                               slot:(uint32_t)slot
                           metadata:(NSData *)metadata
                           surfaces:(NSArray<IOSurface *> *)surfaces
                             events:(NSArray<MTLSharedEventHandle *> *)events;
// Revokes admission to the old session. Retire objects only after actual GPU
// completion or quarantine them. Runs before the next peer can open a session.
- (void)controlDisconnectedSession:(uint64_t)session epoch:(uint64_t)epoch;
@end

@interface SVRCControlServer : NSObject
+ (nullable instancetype)serverWithMachService:(NSString *)serviceName
                                clientIdentity:(SVRCPeerIdentity *)clientIdentity
                                         route:(uint8_t)route
                                       handler:(id<SVRCControlHandler>)handler
                                         error:(NSError * _Nullable * _Nullable)error;
// Test-only endpoint. Requires the exact 40-hex-digit code directory hash of
// the caller and accepts a connection from this process only.
+ (nullable instancetype)anonymousServerWithClientCDHash:(NSString *)clientCDHash
                                                    route:(uint8_t)route
                                                  handler:(id<SVRCControlHandler>)handler
                                                    error:(NSError * _Nullable * _Nullable)error;
@property(nonatomic, strong, readonly, nullable) NSXPCListenerEndpoint *endpoint;
- (void)resume;
- (void)invalidate;
- (instancetype)init NS_UNAVAILABLE;
+ (instancetype)new NS_UNAVAILABLE;
@end

@interface SVRCControlClient : NSObject
+ (nullable instancetype)clientWithMachService:(NSString *)serviceName
                                serverIdentity:(SVRCPeerIdentity *)serverIdentity
                                         error:(NSError * _Nullable * _Nullable)error;
+ (nullable instancetype)clientWithEndpoint:(NSXPCListenerEndpoint *)endpoint
                                serverCDHash:(NSString *)serverCDHash
                                       error:(NSError * _Nullable * _Nullable)error;
- (void)openSession:(uint64_t)session epoch:(uint64_t)epoch route:(uint8_t)route
             reply:(SVRCControlReply)reply;
- (void)registerSlot:(uint32_t)slot metadata:(NSData *)metadata
           surfaces:(NSArray<IOSurface *> *)surfaces
             events:(NSArray<MTLSharedEventHandle *> *)events
              reply:(SVRCControlReply)reply;
- (void)submitSlot:(uint32_t)slot metadata:(NSData *)metadata reply:(SVRCControlReply)reply;
- (void)releaseSlot:(uint32_t)slot metadata:(NSData *)metadata reply:(SVRCControlReply)reply;
- (void)closeWithReply:(SVRCControlReply)reply;
- (void)invalidate;
- (instancetype)init NS_UNAVAILABLE;
+ (instancetype)new NS_UNAVAILABLE;
@end

NS_ASSUME_NONNULL_END
