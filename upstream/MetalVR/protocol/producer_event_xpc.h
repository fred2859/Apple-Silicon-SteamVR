// Optional local-only diagnostic transport. Both trusted test processes
// use a fresh ephemeral broker and secret; never serialise Mach rights
// into a TCP payload. No permanent service or system permission changes.
#pragma once
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <cstdlib>
#include <cstring>
#include <cstdint>

@protocol MVRProducerEventBroker
- (void)prepare:(NSString*)secret nonce:(NSString*)nonce producer:(NSNumber*)pid reply:(void(^)(BOOL))reply;
- (void)publish:(NSString*)secret nonce:(NSString*)nonce handle:(MTLSharedEventHandle*)handle reply:(void(^)(BOOL))reply;
- (void)take:(NSString*)secret nonce:(NSString*)nonce reply:(void(^)(MTLSharedEventHandle*))reply;
- (void)cancel:(NSString*)secret nonce:(NSString*)nonce reply:(void(^)(BOOL))reply;
@end

static inline NSXPCInterface* mvrEventInterface(){
 auto i=[NSXPCInterface interfaceWithProtocol:@protocol(MVRProducerEventBroker)];
 auto allowed=[NSSet setWithObject:[MTLSharedEventHandle class]];
 [i setClasses:allowed forSelector:@selector(publish:nonce:handle:reply:) argumentIndex:2 ofReply:NO];
 [i setClasses:allowed forSelector:@selector(take:nonce:reply:) argumentIndex:0 ofReply:YES];
 return i;
}
namespace metalvr {
static inline NSString* mvrEventSecret(){
 const char* v=std::getenv("MVR_EVENT_BROKER_SECRET");
 if(!v||strlen(v)!=64)return nil;
 return [NSString stringWithUTF8String:v];
}
static inline NSXPCConnection* mvrEventConnect(const char* service){
 if(!service||strlen(service)>=128||strncmp(service,"com.mvr.eventbroker.",20))return nil;
 auto c=[[NSXPCConnection alloc] initWithMachServiceName:[NSString stringWithUTF8String:service] options:0];
 c.remoteObjectInterface=mvrEventInterface();[c resume];return c;
}
static inline BOOL mvrEventPrepare(const char* service,const char* nonce,uint32_t producer){
 @autoreleasepool{
  auto secret=mvrEventSecret();auto c=mvrEventConnect(service);
  if(!secret||!c||!nonce)return NO;
  __block BOOL ok=NO;auto sem=dispatch_semaphore_create(0);
  id<MVRProducerEventBroker> proxy=[c remoteObjectProxyWithErrorHandler:^(NSError*){dispatch_semaphore_signal(sem);}];
  [proxy prepare:secret nonce:[NSString stringWithUTF8String:nonce] producer:@(producer) reply:^(BOOL valid){ok=valid;dispatch_semaphore_signal(sem);}];
  auto rc=dispatch_semaphore_wait(sem,dispatch_time(DISPATCH_TIME_NOW,2*NSEC_PER_SEC));
  [c invalidate];return rc==0&&ok;
 }
}
static inline BOOL mvrEventPublish(const char* service,const char* nonce,MTLSharedEventHandle* handle){
 @autoreleasepool{
  auto secret=mvrEventSecret();auto c=mvrEventConnect(service);
  if(!secret||!c||!nonce||!handle)return NO;
  __block BOOL ok=NO;auto sem=dispatch_semaphore_create(0);
  id<MVRProducerEventBroker> proxy=[c remoteObjectProxyWithErrorHandler:^(NSError*){dispatch_semaphore_signal(sem);}];
  [proxy publish:secret nonce:[NSString stringWithUTF8String:nonce] handle:handle reply:^(BOOL valid){ok=valid;dispatch_semaphore_signal(sem);}];
  auto rc=dispatch_semaphore_wait(sem,dispatch_time(DISPATCH_TIME_NOW,2*NSEC_PER_SEC));
  [c invalidate];return rc==0&&ok;
 }
}
static inline MTLSharedEventHandle* mvrEventTake(const char* service,const char* nonce){
 @autoreleasepool{
  auto secret=mvrEventSecret();auto c=mvrEventConnect(service);
  if(!secret||!c||!nonce)return nil;
  __block MTLSharedEventHandle* handle=nil;auto sem=dispatch_semaphore_create(0);
  id<MVRProducerEventBroker> proxy=[c remoteObjectProxyWithErrorHandler:^(NSError*){dispatch_semaphore_signal(sem);}];
  [proxy take:secret nonce:[NSString stringWithUTF8String:nonce] reply:^(MTLSharedEventHandle* h){handle=h;dispatch_semaphore_signal(sem);}];
  auto rc=dispatch_semaphore_wait(sem,dispatch_time(DISPATCH_TIME_NOW,2*NSEC_PER_SEC));
  [c invalidate];return rc==0?handle:nil;
 }
}
static inline void mvrEventCancel(const char* service,const char* nonce){
 @autoreleasepool{
  auto secret=mvrEventSecret();auto c=mvrEventConnect(service);
  if(!secret||!c||!nonce)return;
  auto sem=dispatch_semaphore_create(0);
  id<MVRProducerEventBroker> proxy=[c remoteObjectProxyWithErrorHandler:^(NSError*){dispatch_semaphore_signal(sem);}];
  [proxy cancel:secret nonce:[NSString stringWithUTF8String:nonce] reply:^(BOOL){dispatch_semaphore_signal(sem);}];
  dispatch_semaphore_wait(sem,dispatch_time(DISPATCH_TIME_NOW,2*NSEC_PER_SEC));[c invalidate];
 }
}
}
