#import <steamvr_cloud/darwin_ipc/control.h>
#import <dispatch/dispatch.h>

#include <steamvr_cloud/darwin_ipc/protocol.hpp>

#include <limits>
#include <mutex>
#include <optional>
#include <time.h>
#include <unistd.h>

using namespace steamvr_cloud::darwin_ipc;
using steamvr_cloud::Route;

namespace {

char server_queue_key;

static_assert(static_cast<SVRCControlKind>(Kind::close) == SVRCControlClose);
static_assert(static_cast<SVRCControlStatus>(Status::transport_failed) == SVRCControlTransportFailed);

bool invalid_configuration(NSError** error, NSString* message) {
    if (error != nullptr) {
        *error = [NSError errorWithDomain:@"SteamVRCloudControl" code:1
                                userInfo:@{NSLocalizedDescriptionKey: message}];
    }
    return false;
}

bool matches_characters(NSString* value, NSString* allowed, NSUInteger minimum, NSUInteger maximum) {
    return value.length >= minimum && value.length <= maximum &&
           [value rangeOfCharacterFromSet:
               [[NSCharacterSet characterSetWithCharactersInString:allowed] invertedSet]].location ==
                   NSNotFound;
}

NSString* hash_requirement(NSString* hash, NSError** error) {
    if (!matches_characters(hash, @"0123456789abcdefABCDEF", 40, 40)) {
        (void)invalid_configuration(error, @"An exact 40-hex-digit CDHash is required.");
        return nil;
    }
    return [NSString stringWithFormat:@"cdhash H\"%@\"", hash];
}

bool supports_transport(NSError** error) {
    const Class<NSSecureCoding> surface = (Class<NSSecureCoding>)[IOSurface class];
    const Class<NSSecureCoding> event = (Class<NSSecureCoding>)[MTLSharedEventHandle class];
    if (![NSXPCConnection instancesRespondToSelector:@selector(setCodeSigningRequirement:)] ||
        ![surface conformsToProtocol:@protocol(NSSecureCoding)] || ![surface supportsSecureCoding] ||
        ![event conformsToProtocol:@protocol(NSSecureCoding)] || ![event supportsSecureCoding]) {
        return invalid_configuration(error, @"The SDK runtime lacks signed XPC or secure handle coding.");
    }
    return true;
}

bool valid_service_name(NSString* serviceName, NSError** error) {
    if (!matches_characters(serviceName,
            @"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.-_", 1, 96)) {
        return invalid_configuration(error, @"A valid launchd Mach service name is required.");
    }
    return supports_transport(error);
}

bool valid_route(uint8_t route) {
    return route == static_cast<uint8_t>(Route::index_native) ||
           route == static_cast<uint8_t>(Route::pico_physical) ||
           route == static_cast<uint8_t>(Route::index_pico_external);
}

std::span<const std::byte> bytes_of(NSData* data) {
    return {static_cast<const std::byte*>(data.bytes), data.length};
}

bool valid_surface(IOSurfaceRef surface) {
    const auto width = IOSurfaceGetWidth(surface);
    const auto height = IOSurfaceGetHeight(surface);
    const auto row = IOSurfaceGetBytesPerRow(surface);
    const auto bytes = IOSurfaceGetAllocSize(surface);
    constexpr std::uint32_t bgra = 0x42475241;
    return IOSurfaceGetID(surface) != 0 && width > 0 && width <= 8192 &&
           height > 0 && height <= 8192 && row >= width * 4 && bytes / height >= row &&
           bytes <= 256 * 1024 * 1024 && IOSurfaceGetPlaneCount(surface) == 0 &&
           IOSurfaceGetBytesPerElement(surface) == 4 && IOSurfaceGetPixelFormat(surface) == bgra;
}

bool valid_handles(Kind kind, NSArray<IOSurface*>* surfaces, NSArray<MTLSharedEventHandle*>* events) {
    if (kind != Kind::register_slot) {
        return surfaces.count == 0 && events.count == 0;
    }
    if (surfaces.count != 2 || events.count != 2 ||
        ![surfaces[0] isKindOfClass:[IOSurface class]] || ![surfaces[1] isKindOfClass:[IOSurface class]] ||
        ![events[0] isKindOfClass:[MTLSharedEventHandle class]] ||
        ![events[1] isKindOfClass:[MTLSharedEventHandle class]] || events[0] == events[1]) {
        return false;
    }
    IOSurfaceRef left = (__bridge IOSurfaceRef)surfaces[0];
    IOSurfaceRef right = (__bridge IOSurfaceRef)surfaces[1];
    return valid_surface(left) && valid_surface(right) &&
           IOSurfaceGetID(left) != IOSurfaceGetID(right) &&
           IOSurfaceGetWidth(left) == IOSurfaceGetWidth(right) &&
           IOSurfaceGetHeight(left) == IOSurfaceGetHeight(right) &&
           IOSurfaceGetBytesPerRow(left) == IOSurfaceGetBytesPerRow(right);
}

} // namespace

@protocol SVRCWireEndpoint
- (void)receiveFrame:(NSData*)frame
            surfaces:(NSArray<IOSurface*>*)surfaces
              events:(NSArray<MTLSharedEventHandle*>*)events
               reply:(void (^)(uint16_t))reply;
@end

namespace {

NSXPCInterface* wire_interface() {
    NSXPCInterface* interface = [NSXPCInterface interfaceWithProtocol:@protocol(SVRCWireEndpoint)];
    const auto selector = @selector(receiveFrame:surfaces:events:reply:);
    [interface setClasses:[NSSet setWithObjects:[NSArray class], [IOSurface class], nil]
              forSelector:selector argumentIndex:1 ofReply:NO];
    [interface setClasses:[NSSet setWithObjects:[NSArray class], [MTLSharedEventHandle class], nil]
              forSelector:selector argumentIndex:2 ofReply:NO];
    return interface;
}

} // namespace

@interface SVRCPeerIdentity ()
@property(nonatomic, copy, readonly) NSString* requirement;
- (instancetype)initWithRequirement:(NSString*)requirement;
@end

@implementation SVRCPeerIdentity

- (instancetype)initWithRequirement:(NSString*)requirement {
    if ((self = [super init])) {
        _requirement = [requirement copy];
    }
    return self;
}

+ (instancetype)identityWithTeamID:(NSString*)teamID
                 signingIdentifier:(NSString*)identifier error:(NSError**)error {
    if (!matches_characters(teamID, @"ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789", 10, 10) ||
        !matches_characters(identifier,
            @"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.-_", 1, 200)) {
        (void)invalid_configuration(error, @"Supply an Apple Team ID and an exact signing identifier.");
        return nil;
    }
    NSString* requirement = [NSString stringWithFormat:
        @"anchor apple generic and identifier \"%@\" and certificate leaf[subject.OU] = \"%@\"",
        identifier, teamID];
    return [[self alloc] initWithRequirement:requirement];
}

@end

@interface SVRCControlServer () <NSXPCListenerDelegate>
- (instancetype)initWithListener:(NSXPCListener*)listener requirement:(NSString*)requirement
                     sameProcess:(BOOL)sameProcess route:(uint8_t)route
                         handler:(id<SVRCControlHandler>)handler;
- (void)receivePeer:(Peer)peer frame:(NSData*)frame surfaces:(NSArray<IOSurface*>*)surfaces
              events:(NSArray<MTLSharedEventHandle*>*)events reply:(void (^)(uint16_t))reply;
@end

@interface SVRCReceiver : NSObject <SVRCWireEndpoint>
@property(nonatomic, weak) SVRCControlServer* server;
@property(nonatomic) Peer peer;
@end

@implementation SVRCReceiver
- (void)receiveFrame:(NSData*)frame surfaces:(NSArray<IOSurface*>*)surfaces
              events:(NSArray<MTLSharedEventHandle*>*)events reply:(void (^)(uint16_t))reply {
    SVRCControlServer* server = self.server;
    if (server == nil) {
        reply(SVRCControlDisconnected);
        return;
    }
    [server receivePeer:self.peer frame:frame surfaces:surfaces events:events reply:reply];
}
@end

@implementation SVRCControlServer {
    NSXPCListener* _listener;
    NSString* _requirement;
    BOOL _sameProcess;
    id<SVRCControlHandler> _handler;
    dispatch_queue_t _queue;
    NSMutableDictionary<NSNumber*, NSXPCConnection*>* _connections;
    std::optional<PeerGate> _gate;
    Peer _nextPeer;
    BOOL _running;
    BOOL _closed;
}

- (instancetype)initWithListener:(NSXPCListener*)listener requirement:(NSString*)requirement
                     sameProcess:(BOOL)sameProcess route:(uint8_t)route
                         handler:(id<SVRCControlHandler>)handler {
    if ((self = [super init])) {
        _listener = listener;
        _listener.delegate = self;
        _requirement = [requirement copy];
        _sameProcess = sameProcess;
        _handler = handler;
        _queue = dispatch_queue_create("SteamVRCloudControl.server", DISPATCH_QUEUE_SERIAL);
        dispatch_queue_set_specific(_queue, &server_queue_key, (__bridge void*)self, nullptr);
        _connections = [NSMutableDictionary dictionary];
        _gate.emplace(static_cast<Route>(route));
    }
    return self;
}

+ (instancetype)serverWithMachService:(NSString*)serviceName
                       clientIdentity:(SVRCPeerIdentity*)clientIdentity route:(uint8_t)route
                              handler:(id<SVRCControlHandler>)handler error:(NSError**)error {
    if (!valid_service_name(serviceName, error)) {
        return nil;
    }
    if (clientIdentity.requirement.length == 0 || handler == nil || !valid_route(route)) {
        (void)invalid_configuration(error, @"Supply the client identity, route, and control handler.");
        return nil;
    }
    NSXPCListener* listener = [[NSXPCListener alloc] initWithMachServiceName:serviceName];
    return [[self alloc] initWithListener:listener requirement:clientIdentity.requirement
                            sameProcess:NO route:route handler:handler];
}

+ (instancetype)anonymousServerWithClientCDHash:(NSString*)clientCDHash route:(uint8_t)route
                                         handler:(id<SVRCControlHandler>)handler error:(NSError**)error {
    NSString* requirement = hash_requirement(clientCDHash, error);
    if (requirement == nil || !supports_transport(error)) {
        return nil;
    }
    if (handler == nil || !valid_route(route)) {
        (void)invalid_configuration(error, @"Supply the test route and control handler.");
        return nil;
    }
    return [[self alloc] initWithListener:[NSXPCListener anonymousListener] requirement:requirement
                            sameProcess:YES route:route handler:handler];
}

- (NSXPCListenerEndpoint*)endpoint {
    return _sameProcess ? _listener.endpoint : nil;
}

- (void)resume {
    if (dispatch_get_specific(&server_queue_key) == (__bridge void*)self) {
        return;
    }
    dispatch_sync(_queue, ^{
        if (!self->_closed && !self->_running) {
            self->_running = YES;
            [self->_listener resume];
        }
    });
}

- (void)disconnectPeer:(Peer)peer {
    [_connections removeObjectForKey:@(peer)];
    const auto owner = _gate->disconnect(peer);
    if (owner.peer != 0) {
        [_handler controlDisconnectedSession:owner.session epoch:owner.epoch];
    }
}

- (void)invalidate {
    dispatch_async(_queue, ^{
        if (self->_closed) {
            return;
        }
        self->_closed = YES;
        [self->_listener invalidate];
        for (NSNumber* peer in self->_connections.allKeys) {
            [self->_connections[peer] invalidate];
            [self disconnectPeer:peer.unsignedLongLongValue];
        }
    });
}

- (void)dealloc {
    [_listener invalidate];
    for (NSNumber* peer in _connections) {
        [_connections[peer] invalidate];
        const auto owner = _gate->disconnect(peer.unsignedLongLongValue);
        if (owner.peer != 0) {
            [_handler controlDisconnectedSession:owner.session epoch:owner.epoch];
        }
    }
}

- (BOOL)listener:(NSXPCListener*)listener shouldAcceptNewConnection:(NSXPCConnection*)connection {
    if (listener != _listener) {
        return NO;
    }
    __block BOOL accepted = NO;
    dispatch_sync(_queue, ^{
        constexpr NSUInteger max_connections = 4;
        if (self->_closed || !self->_running || self->_connections.count >= max_connections ||
            self->_nextPeer == std::numeric_limits<Peer>::max()) {
            return;
        }
        const Peer peer = ++self->_nextPeer;
        SVRCReceiver* receiver = [SVRCReceiver new];
        receiver.peer = peer;
        receiver.server = self;
        [connection setCodeSigningRequirement:self->_requirement];
        connection.exportedInterface = wire_interface();
        connection.exportedObject = receiver;
        __weak SVRCControlServer* weakServer = self;
        dispatch_queue_t queue = self->_queue;
        dispatch_block_t disconnect = ^{
            dispatch_async(queue, ^{
                SVRCControlServer* server = weakServer;
                if (server != nil) {
                    [server->_connections[@(peer)] invalidate];
                    [server disconnectPeer:peer];
                }
            });
        };
        connection.interruptionHandler = disconnect;
        connection.invalidationHandler = disconnect;
        self->_connections[@(peer)] = connection;
        [connection resume];
        accepted = YES;
    });
    return accepted;
}

- (void)receivePeer:(Peer)peer frame:(NSData*)frame surfaces:(NSArray<IOSurface*>*)surfaces
              events:(NSArray<MTLSharedEventHandle*>*)events reply:(void (^)(uint16_t))reply {
    __block SVRCControlStatus result = SVRCControlDisconnected;
    dispatch_sync(_queue, ^{
        NSXPCConnection* connection = self->_connections[@(peer)];
        if (self->_closed || connection == nil) {
            return;
        }
        if (self->_sameProcess && connection.processIdentifier != getpid()) {
            result = SVRCControlWrongPeer;
            [connection invalidate];
            [self disconnectPeer:peer];
            return;
        }
        Request request{};
        auto status = decode(bytes_of(frame), request);
        if (status == Status::ok) {
            status = self->_gate->check(peer, request);
        }
        if (status == Status::ok && !valid_handles(request.kind, surfaces, events)) {
            status = Status::invalid_handles;
        }
        result = static_cast<SVRCControlStatus>(status);
        if (status == Status::ok) {
            NSData* metadata = [NSData dataWithBytes:request.metadata.data()
                                             length:request.metadata.size()];
            result = [self->_handler controlRequest:static_cast<SVRCControlKind>(request.kind)
                                            session:request.session epoch:request.epoch
                                               slot:request.selector metadata:metadata
                                           surfaces:surfaces events:events];
            if (result == SVRCControlOK) {
                result = static_cast<SVRCControlStatus>(self->_gate->commit(peer, request));
            }
        }
    });
    reply(result);
}

@end

@interface SVRCControlClient ()
- (instancetype)initWithConnection:(NSXPCConnection*)connection requirement:(NSString*)requirement;
- (void)terminate:(SVRCControlStatus)status;
@end

@implementation SVRCControlClient {
    NSXPCConnection* _connection;
    std::mutex _mutex;
    std::uint64_t _sequence;
    std::uint64_t _pendingSequence;
    std::uint64_t _session;
    std::uint64_t _epoch;
    SVRCControlReply _pendingReply;
    BOOL _closed;
}

- (instancetype)initWithConnection:(NSXPCConnection*)connection requirement:(NSString*)requirement {
    if ((self = [super init])) {
        _connection = connection;
        [_connection setCodeSigningRequirement:requirement];
        _connection.remoteObjectInterface = wire_interface();
        __weak SVRCControlClient* weakClient = self;
        _connection.invalidationHandler = ^{ [weakClient terminate:SVRCControlDisconnected]; };
        _connection.interruptionHandler = ^{ [weakClient terminate:SVRCControlDisconnected]; };
        [_connection resume];
    }
    return self;
}

+ (instancetype)clientWithMachService:(NSString*)serviceName
                       serverIdentity:(SVRCPeerIdentity*)serverIdentity error:(NSError**)error {
    if (!valid_service_name(serviceName, error)) {
        return nil;
    }
    if (serverIdentity.requirement.length == 0) {
        (void)invalid_configuration(error, @"Supply the server's exact signing identity.");
        return nil;
    }
    NSXPCConnection* connection = [[NSXPCConnection alloc] initWithMachServiceName:serviceName options:0];
    return [[self alloc] initWithConnection:connection requirement:serverIdentity.requirement];
}

+ (instancetype)clientWithEndpoint:(NSXPCListenerEndpoint*)endpoint
                      serverCDHash:(NSString*)serverCDHash error:(NSError**)error {
    NSString* requirement = hash_requirement(serverCDHash, error);
    if (requirement == nil || !supports_transport(error)) {
        return nil;
    }
    if (endpoint == nil) {
        (void)invalid_configuration(error, @"Supply the same-process test listener endpoint.");
        return nil;
    }
    return [[self alloc] initWithConnection:[[NSXPCConnection alloc] initWithListenerEndpoint:endpoint]
                               requirement:requirement];
}

- (void)terminate:(SVRCControlStatus)status {
    SVRCControlReply reply = nil;
    {
        const std::lock_guard lock(_mutex);
        if (_closed) {
            return;
        }
        _closed = YES;
        reply = _pendingReply;
        _pendingReply = nil;
        _session = _epoch = 0;
    }
    [_connection invalidate];
    if (reply != nil) {
        reply(status);
    }
}

- (void)invalidate {
    [self terminate:SVRCControlDisconnected];
}

- (void)dealloc {
    [_connection invalidate];
}

- (void)finish:(std::uint64_t)sequence status:(uint16_t)status kind:(Kind)kind
        session:(uint64_t)session epoch:(uint64_t)epoch {
    if (status > SVRCControlTransportFailed) {
        [self terminate:SVRCControlTransportFailed];
        return;
    }
    SVRCControlReply reply = nil;
    {
        const std::lock_guard lock(_mutex);
        if (_closed || _pendingReply == nil || _pendingSequence != sequence) {
            return;
        }
        if (status == SVRCControlOK) {
            if (kind == Kind::open) {
                _session = session;
                _epoch = epoch;
            }
            if (kind == Kind::close) {
                _session = _epoch = 0;
            }
        }
        reply = _pendingReply;
        _pendingReply = nil;
    }
    reply(static_cast<SVRCControlStatus>(status));
}

- (void)send:(Kind)kind session:(uint64_t)session epoch:(uint64_t)epoch selector:(uint32_t)selector
     metadata:(NSData*)metadata surfaces:(NSArray<IOSurface*>*)surfaces
       events:(NSArray<MTLSharedEventHandle*>*)events reply:(SVRCControlReply)reply {
    if (reply == nil) {
        return;
    }
    if (metadata.length > max_metadata) {
        reply(SVRCControlInvalidWire);
        return;
    }
    NSData* metadataSnapshot = [metadata copy];
    NSArray<IOSurface*>* surfaceSnapshot = [surfaces copy];
    NSArray<MTLSharedEventHandle*>* eventSnapshot = [events copy];
    if (!valid_handles(kind, surfaceSnapshot, eventSnapshot)) {
        reply(SVRCControlInvalidHandles);
        return;
    }

    SVRCControlStatus status = SVRCControlOK;
    Request request{};
    std::vector<std::byte> wire;
    {
        const std::lock_guard lock(_mutex);
        if (_closed) {
            status = SVRCControlDisconnected;
        } else if (_pendingReply != nil) {
            status = SVRCControlBusy;
        } else if ((kind == Kind::open) == (_session != 0)) {
            status = SVRCControlWrongPhase;
        } else if (_sequence == std::numeric_limits<std::uint64_t>::max()) {
            status = SVRCControlTransportFailed;
        } else {
            request = {kind, kind == Kind::open ? session : _session,
                       kind == Kind::open ? epoch : _epoch, ++_sequence,
                       clock_gettime_nsec_np(CLOCK_UPTIME_RAW), selector, bytes_of(metadataSnapshot)};
            status = static_cast<SVRCControlStatus>(encode(request, wire));
            if (status == SVRCControlOK) {
                _pendingSequence = request.sequence;
                _pendingReply = [reply copy];
            }
        }
    }
    if (status != SVRCControlOK) {
        reply(status);
        return;
    }
    const auto sequence = request.sequence;
    const auto request_session = request.session;
    const auto request_epoch = request.epoch;
    NSData* frame = [NSData dataWithBytes:wire.data() length:wire.size()];
    __weak SVRCControlClient* weakClient = self;
    id<SVRCWireEndpoint> remote = [_connection remoteObjectProxyWithErrorHandler:^(NSError* error) {
        (void)error;
        [weakClient terminate:SVRCControlTransportFailed];
    }];
    if (remote == nil) {
        [self terminate:SVRCControlTransportFailed];
        return;
    }
    @try {
        [remote receiveFrame:frame surfaces:surfaceSnapshot events:eventSnapshot reply:^(uint16_t result) {
            [weakClient finish:sequence status:result kind:kind session:request_session epoch:request_epoch];
        }];
    } @catch (NSException* exception) {
        (void)exception;
        [self terminate:SVRCControlTransportFailed];
    }
}

- (void)openSession:(uint64_t)session epoch:(uint64_t)epoch route:(uint8_t)route
             reply:(SVRCControlReply)reply {
    [self send:Kind::open session:session epoch:epoch selector:route
       metadata:[NSData data] surfaces:@[] events:@[] reply:reply];
}

- (void)registerSlot:(uint32_t)slot metadata:(NSData*)metadata surfaces:(NSArray<IOSurface*>*)surfaces
              events:(NSArray<MTLSharedEventHandle*>*)events reply:(SVRCControlReply)reply {
    [self send:Kind::register_slot session:0 epoch:0 selector:slot
       metadata:metadata surfaces:surfaces events:events reply:reply];
}

- (void)submitSlot:(uint32_t)slot metadata:(NSData*)metadata reply:(SVRCControlReply)reply {
    [self send:Kind::submit_slot session:0 epoch:0 selector:slot
       metadata:metadata surfaces:@[] events:@[] reply:reply];
}

- (void)releaseSlot:(uint32_t)slot metadata:(NSData*)metadata reply:(SVRCControlReply)reply {
    [self send:Kind::release_slot session:0 epoch:0 selector:slot
       metadata:metadata surfaces:@[] events:@[] reply:reply];
}

- (void)closeWithReply:(SVRCControlReply)reply {
    [self send:Kind::close session:0 epoch:0 selector:0
       metadata:[NSData data] surfaces:@[] events:@[] reply:reply];
}

@end
