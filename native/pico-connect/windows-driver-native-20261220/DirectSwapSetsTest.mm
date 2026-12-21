#import <Foundation/Foundation.h>
#import <IOSurface/IOSurface.h>

#include "Direct008Broker.hpp"
#ifdef DIRECT_COMPOSE_TEST
#include "DirectComposedFrame.hpp"
#include "DirectCompositionPool.hpp"
#include "DirectCompositionOrder.hpp"
#include "DirectNV12.hpp"
#endif

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <future>
#include <thread>
#include <utility>

using namespace pico::native_bridge;
using namespace std::chrono_literals;

namespace {
unsigned checks = 0;
void check(bool ok, const char* label) {
    ++checks;
    if (!ok) {
        std::fprintf(stderr, "FAIL %s\n", label);
        std::exit(1);
    }
}

#include "FixtureSet.hpp"

id<MTLTexture> renderTarget(id<MTLDevice> device, IOSurfaceRef surface) {
    MTLTextureDescriptor* desc =
        [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                                                          width:16 height:4 mipmapped:NO];
    desc.storageMode = MTLStorageModeShared;
    desc.usage = MTLTextureUsageRenderTarget;
    return [device newTextureWithDescriptor:desc iosurface:surface plane:0];
}

bool encodeClear(id<MTLCommandBuffer> command, id<MTLTexture> target, MTLClearColor color) {
    MTLRenderPassDescriptor* pass = [MTLRenderPassDescriptor renderPassDescriptor];
    pass.colorAttachments[0].texture = target;
    pass.colorAttachments[0].loadAction = MTLLoadActionClear;
    pass.colorAttachments[0].storeAction = MTLStoreActionStore;
    pass.colorAttachments[0].clearColor = color;
    id<MTLRenderCommandEncoder> encoder = [command renderCommandEncoderWithDescriptor:pass];
    [encoder endEncoding];
    return encoder != nil;
}

std::array<uint8_t, 4> firstPixel(id<MTLTexture> texture) {
    std::array<uint8_t, 4> pixel{};
    [texture getBytes:pixel.data() bytesPerRow:pixel.size()
            fromRegion:MTLRegionMake2D(0, 0, 1, 1) mipmapLevel:0];
    return pixel;
}

bool untilReady(const std::function<bool()>& ready) {
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (!ready()) {
        if (std::chrono::steady_clock::now() >= deadline) return false;
        std::this_thread::sleep_for(1ms);
    }
    return true;
}

mach_port_urefs_t sendRefs(mach_port_t right) {
    mach_port_urefs_t refs = 0;
    check(mach_port_get_refs(mach_task_self(), right, MACH_PORT_RIGHT_SEND, &refs) == KERN_SUCCESS,
          "send-right reference count");
    return refs;
}

using Receipt = std::pair<FrameTicket, ReleaseReason>;

void expect(std::future<Receipt>& result, FrameTicket ticket, ReleaseReason reason) {
    check(result.wait_for(10s) == std::future_status::ready, "terminal receipt deadline");
    check(result.get() == Receipt{ticket, reason}, "terminal receipt identity");
}

void verifyHost(id<MTLDevice> device, id<MTLCommandQueue> consumerQueue) {
    id<MTLCommandQueue> producerQueue = [device newCommandQueue];
    id<MTLSharedEvent> producerGate = [device newSharedEvent];
    id<MTLSharedEvent> consumerGate = [device newSharedEvent];
    id<MTLSharedEvent> shutdownGate = [device newSharedEvent];
    check(producerQueue && producerGate && consumerGate && shutdownGate, "host Metal fixtures");
    auto leases = std::make_shared<StereoLeases>(consumerQueue, 1);
    auto host = Direct008Host::open(leases, producerQueue, Route::physicalPico, 101, 102, 16, 4, 3);
    check(host != nullptr, "host owns physical PICO lease generation");
    const auto oldSession = host->session();
    FixtureSet left;
    FixtureSet right;
    FixtureSet unconsumed;
    const auto initialRefs = sendRefs(unconsumed.rights[0]);
    const auto leftSets = host->registerSet(left.rights);
    const auto rightSets = host->registerSet(right.rights);
    const auto unconsumedSets = host->registerSet(unconsumed.rights);
    check(leftSets && rightSets && unconsumedSets, "host registers real shared render targets");
    check(host->nextIndex((*leftSets)[2]) == 0, "host forwards swap index ownership");

    Direct008Host::Eye eyes[2]{};
    for (auto& eye : eyes) {
        eye.bounds.uMax = 1.0f;
        eye.bounds.vMax = 1.0f;
    }
    eyes[0].hTexture = (*leftSets)[0];
    eyes[1].hTexture = (*rightSets)[0];
    eyes[0].mProjection.m[1][2] = 3.25f;
    const Direct008Host::EncodeEye clearLeft = [](id<MTLCommandBuffer> command, id<MTLTexture> target) {
        return encodeClear(command, target, MTLClearColorMake(1, 0, 0, 1));
    };
    const Direct008Host::EncodeEye clearRight = [](id<MTLCommandBuffer> command, id<MTLTexture> target) {
        return encodeClear(command, target, MTLClearColorMake(0, 1, 0, 1));
    };
    check(host->submitLayer(eyes), "reserve before deadline with consumer capacity");
    const auto missed = host->beginPresent(clearLeft, clearRight);
    check(missed.has_value(), "begin frame that misses deadline");
    check(untilReady([&] {
        return host->dispatchPresent(*missed, 7, 7, [](FrameTicket, ReleaseReason) {
            std::abort();
        }).outcome == Direct008Host::Outcome::expired;
    }), "no late publication even when a lease is available");
    check(host->submitLayer(eyes), "host reserves both exact eye slots");
    check(!host->beginPresent(clearLeft, [](id<MTLCommandBuffer>, id<MTLTexture>) { return false; }),
          "host keeps reservation available after encoding failure");
    const auto fence = host->beginPresent(
        [&](id<MTLCommandBuffer> command, id<MTLTexture> target) {
            check(IOSurfaceGetID(target.iosurface) == IOSurfaceGetID(left.surfaces[0]), "exact producer left IOSurface");
            [command encodeWaitForEvent:producerGate value:1];
            return clearLeft(command, target);
        },
        [&](id<MTLCommandBuffer> command, id<MTLTexture> target) {
            check(IOSurfaceGetID(target.iosurface) == IOSurfaceGetID(right.surfaces[0]), "exact producer right IOSurface");
            return clearRight(command, target);
        });
    check(fence.has_value(), "host commits stereo transaction after retry");
    check(!host->submitLayer(eyes), "host preserves pending producer reservation");

    std::promise<Receipt> released;
    auto receipt = released.get_future();
    const Release terminal = [&](FrameTicket ticket, ReleaseReason reason) {
        released.set_value({ticket, reason});
    };
    check(!host->pollPresent(*fence, terminal), "host withholds readiness while producer is blocked");
    auto wrongFence = *fence;
    ++wrongFence.value;
    check(!host->pollPresent(wrongFence, terminal), "host rejects wrong fence");
    using Outcome = Direct008Host::Outcome;
    check(host->dispatchPresent(*fence, 8, 10, terminal).outcome == Outcome::pending, "deadline poll while writing");
    check(host->dispatchPresent(*fence, 9, 11, terminal).outcome == Outcome::rejected, "cannot extend cutoff");
    producerGate.signaledValue = 1;
    std::optional<DirectPresentGate::PublishedLayer> published;
    check(untilReady([&] {
        published = host->dispatchPresent(*fence, 9, 10, terminal).layer;
        return published.has_value();
    }), "host publishes verified producer completion");
    check(!host->pollPresent(*fence, terminal), "host rejects repeated publication");
    check(host->consume(published->ticket,
        [&](id<MTLCommandBuffer> command, id<MTLTexture> leftEye, id<MTLTexture> rightEye) {
            check(firstPixel(leftEye) == std::array<uint8_t, 4>{0, 0, 255, 255}, "host consumes exact left write");
            check(firstPixel(rightEye) == std::array<uint8_t, 4>{0, 255, 0, 255}, "host consumes exact right write");
            [command encodeWaitForEvent:consumerGate value:1];
            return true;
        }), "host acquires old generation consumer transaction");

    eyes[0].hTexture = (*leftSets)[1];
    eyes[1].hTexture = (*rightSets)[1];
    check(host->submitLayer(eyes), "host reserves alternate eyes while the consumer holds the first frame");
    const auto obsoleteFence = host->beginPresent(
        [&](id<MTLCommandBuffer> command, id<MTLTexture> target) {
            [command encodeWaitForEvent:producerGate value:2];
            return clearLeft(command, target);
        }, clearRight);
    check(obsoleteFence.has_value(), "host begins the backpressured stereo write");
    check(!host->discardPresent(*obsoleteFence), "discard keeps eyes pinned while the GPU can still write");
    check(host->nextIndex((*leftSets)[0]) == 2 && host->nextIndex((*rightSets)[0]) == 2,
          "both new slots remain pinned until producer completion");
    check(host->dispatchPresent(*obsoleteFence, 20, 20, terminal).outcome == Outcome::pending,
          "exact cutoff cannot release pending GPU writes");
    producerGate.signaledValue = 2;
    bool unexpectedlyPublished = false;
    bool discardedByStaleFence = false;
    check(untilReady([&] {
        unexpectedlyPublished = host->pollPresent(*obsoleteFence, terminal).has_value();
        discardedByStaleFence = host->discardPresent(*fence);
        return unexpectedlyPublished || discardedByStaleFence ||
            host->dispatchPresent(*obsoleteFence, 19, 20, terminal).outcome == Outcome::expired;
    }), "host discards the exact completed frame without waiting for consumer capacity");
    check(!unexpectedlyPublished, "full consumer cannot publish the obsolete frame");
    check(!discardedByStaleFence, "stale fence cannot discard a newer reservation");
    check(host->nextIndex((*leftSets)[0]) == 1 && host->nextIndex((*rightSets)[0]) == 1,
          "discard releases both producer slots while the first consumer lease stays pinned");
    check(!host->discardPresent(*obsoleteFence) && !host->pollPresent(*obsoleteFence, terminal),
          "late replies cannot discard or publish a retired fence");

    eyes[0].hTexture = (*unconsumedSets)[0];
    eyes[1].hTexture = (*rightSets)[1];
    check(host->submitLayer(eyes), "host admits a replacement while the consumer remains full");
    const auto lateFence = host->beginPresent(
        [&](id<MTLCommandBuffer> command, id<MTLTexture> target) {
            [command encodeWaitForEvent:shutdownGate value:1];
            return clearLeft(command, target);
        }, clearRight);
    check(lateFence && lateFence->value > obsoleteFence->value, "replacement gets a fresh producer fence");
    check(!host->discardPresent(*obsoleteFence), "retired fence cannot unpin the replacement frame");
    check(!host->closeAndPollDrained(), "host waits for producer and consumer at shutdown");
    check(!host->submitLayer(eyes) && !host->pollPresent(*lateFence, terminal), "callback admission closes immediately");
    const auto reopen = [&] {
        return Direct008Host::open(leases, producerQueue, Route::indexViaPico, 101, 102, 16, 4, 2);
    };
    check(!reopen(), "other route cannot reuse leases during producer drain");
    shutdownGate.signaledValue = 1;
    check(untilReady([&] {
        if (host->closeAndPollDrained()) return false;
        mach_port_urefs_t refs = 0;
        return mach_port_get_refs(mach_task_self(), unconsumed.rights[0], MACH_PORT_RIGHT_SEND, &refs) == KERN_SUCCESS &&
               refs == initialRefs;
    }), "host releases producer swap rights while consumer remains blocked");
    check(!reopen(), "other route cannot reuse leases during consumer drain");
    consumerGate.signaledValue = 1;
    expect(receipt, published->ticket, ReleaseReason::cancelled);
    check(untilReady([&] { return host->closeAndPollDrained(); }), "host completes ordered shutdown");
    host.reset();

    auto next = reopen();
    check(next && next->session().generation != oldSession.generation, "host reopens distinct route generation");
    check(!next->pollPresent(*lateFence, terminal), "new generation rejects previous fence");
    check(!next->consume(published->ticket, {}), "new generation rejects previous consumer ticket");
    const auto newLeft = next->registerSet(left.rights);
    const auto newRight = next->registerSet(right.rights);
    check(newLeft && newRight, "register fresh sets after drain");
    eyes[0].hTexture = (*newLeft)[0];
    eyes[1].hTexture = (*newRight)[0];
    check(next->submitLayer(eyes), "host queues another frame before owner drop");
    check(next->beginPresent(
        [&](id<MTLCommandBuffer> command, id<MTLTexture> target) {
            [command encodeWaitForEvent:shutdownGate value:2];
            return clearLeft(command, target);
        }, clearRight).has_value(), "host writes before owner drop");
    next.reset();
    check(!reopen(), "detached GPU work keeps generation reserved");
    shutdownGate.signaledValue = 2;
    check(untilReady([&] {
        next = reopen();
        return next != nullptr;
    }), "detached GPU completion retires old generation safely");
    check(next->closeAndPollDrained(), "idle replacement generation closes");
}

void verifyBroker(id<MTLDevice> device, id<MTLCommandQueue> consumerQueue) {
    using Broker = Direct008Broker;
    using Outcome = Broker::Outcome;
    struct Frame {
        Broker::Fence fence{};
        std::promise<std::pair<Broker::Fence, Broker::Dispatch>> sent;
        std::future<std::pair<Broker::Fence, Broker::Dispatch>> result = sent.get_future();
        std::promise<Receipt> released;
        std::future<Receipt> receipt = released.get_future();
        bool published = false;
        std::function<void()> beforeReturn;

        std::optional<DirectPresentGate::PublishedLayer> get(Outcome expected) {
            check(result.wait_for(5s) == std::future_status::ready, "broker terminal dispatch deadline");
            auto [completed, dispatch] = result.get();
            check(completed == fence && dispatch.outcome == expected, "broker terminal fence and outcome");
            check(dispatch.layer.has_value() == (expected == Outcome::published), "broker ticket ownership");
            return dispatch.layer;
        }
    };
    auto leases = std::make_shared<StereoLeases>(consumerQueue, 1);
    id<MTLCommandQueue> producer = [device newCommandQueue];
    id<MTLSharedEvent> writer = [device newSharedEvent];
    id<MTLSharedEvent> reader = [device newSharedEvent];
    auto open = [&](Route route) { return Broker::open(leases, producer, route, 10, 20, 16, 4, 2); };
    auto broker = open(Route::indexViaPico);
    check(broker && writer && reader, "broker session and GPU gates");
    const auto session = broker->session();
    FixtureSet left, right;
    SwapHandles l{}, r{};
    auto serial = [&](auto task) { dispatch_sync(broker->queue(), ^{ task(); }); };
    auto install = [&] {
        auto a = broker->registerSet(left.rights);
        auto b = broker->registerSet(right.rights);
        check(a && b, "broker registers two private sets");
        l = *a;
        r = *b;
    };
    serial(install);
#ifdef DIRECT_COMPOSE_TEST
    DirectNV12 converter;
    check(!converter.setup(device,15,4)&&!converter.setup(device,8192,8192)&&converter.setup(device,16,4),"NV12 dimensions");
    std::promise<bool> converted;
    auto delivered=converted.get_future();
    metalvr::Compositor renderer(device);
    check(renderer.configure(32,4), "configure real stereo compositor");
    metalvr::ComposeFrame scene;
    metalvr::ComposeLayer projection;
    projection.type = MVR_LAYER_PROJECTION;
    for (unsigned i=0; i<2; ++i) {
        auto desc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
            width:16 height:4 mipmapped:NO];
        desc.storageMode = MTLStorageModeShared;
        auto tex = [device newTextureWithDescriptor:desc];
        std::array<uint32_t,64> pixels;
        pixels.fill(i ? 0xff00ff00 : 0xffff0000);
        [tex replaceRegion:MTLRegionMake2D(0,0,16,4) mipmapLevel:0 withBytes:pixels.data() bytesPerRow:64];
        projection.views[i].texture = tex;
        projection.views[i].rect = {0,0,16,4};
    }
    {
        auto videoQueue=[device newCommandQueue];
        std::array<CVPixelBufferRef,8> held{};
        auto submitPair=[&](unsigned slot){
            auto cmd=[videoQueue commandBuffer];
            if(!converter.stereo(cmd,projection.views[0].texture,projection.views[1].texture,
                [&,slot](auto a,auto b){
                    if(a&&b){
                        held[slot]=CVPixelBufferRetain(a);
                        held[slot+1]=CVPixelBufferRetain(b);
                    }
                }))return false;
            [cmd commit];
            [cmd waitUntilCompleted];
            return held[slot]&&held[slot+1];
        };
        std::set<IOSurfaceID> leased;
        for(unsigned j=0;j<8;j+=2)check(submitPair(j),"lease NV12 pair");
        for(auto buffer:held)leased.insert(IOSurfaceGetID(CVPixelBufferGetIOSurface(buffer)));
        check(leased.size()==8,"distinct leased NV12 surfaces");
        auto exhausted=[&]{
            return !converter.stereo([videoQueue commandBuffer],projection.views[0].texture,
                projection.views[1].texture,[](auto,auto){std::abort();});
        };
        check(exhausted(),"full pool throttles");
        CVPixelBufferRelease(held[0]);held[0]=nullptr;
        check(exhausted(),"one free eye cannot publish");
        CVPixelBufferRelease(held[1]);held[1]=nullptr;
        check(submitPair(0),"recover both eyes after partial allocation");
        for(auto buffer:held)CVPixelBufferRelease(buffer);
    }
    scene.layers.push_back(projection);
    check(!DirectComposedFrame::compose(renderer,scene,device,15,4), "reject mismatched stereo width");
    auto solid = [](id<MTLTexture> texture, uint32_t expected) {
        std::array<uint32_t,64> pixels{};
        [texture getBytes:pixels.data() bytesPerRow:64 fromRegion:MTLRegionMake2D(0,0,16,4) mipmapLevel:0];
        for (auto pixel : pixels) if (pixel != expected) return false;
        return true;
    };
    auto delayed = [producer commandBuffer];
    auto outputDesc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
            width:16 height:4 mipmapped:NO];
    outputDesc.storageMode = MTLStorageModeShared;
    auto destination = [device newTextureWithDescriptor:outputDesc];
    {
        DirectCompositionOrder order(broker->queue(), *broker, device, 16, 4);
        std::array<DirectCompositionOrder::Completion,3> callbacks;
        int delivered = 0;
        const auto cutoff = brokerUptimeNs()+5000000000ULL;
        serial([&]{
            check(!order.reserve(brokerUptimeNs(), [](auto,auto,auto){}), "reject expired reservation");
            for (int i=0; i<3; ++i) {
                callbacks[i] = order.reserve(cutoff+i, [&,i](Session s, uint64_t deadline,
                                                          std::optional<DirectComposedFrame> frame){
                    check(s==session && deadline==cutoff+i && delivered==i && bool(frame)==(i!=0),
                          "ordered completion preserves session, deadline and failure");
                    ++delivered;
                });
                check(bool(callbacks[i]), "reserve ordered composition");
            }
            check(!order.reserve(cutoff, [](auto,auto,auto){}), "bound ordered backlog");
        });
        callbacks[2](renderer.compose(scene));
        callbacks[1](renderer.compose(scene));
        serial([&]{check(delivered==0, "hold until first GPU completion");});
        callbacks[0](nullptr);
        callbacks[0](nullptr);
        serial([&]{
            check(delivered==3, "failed head drains once");
        });
        auto held = renderer.compose(scene);
        check(held!=nullptr, "valid held surface");
        const auto shortDeadline = brokerUptimeNs()+100000000ULL;
        serial([&]{
            callbacks[0] = order.reserve(cutoff, [](auto,auto,auto){});
            callbacks[1] = order.reserve(shortDeadline, [&](auto,auto,auto frame){
                check(!frame, "discard expired held surface");
                ++delivered;
            });
        });
        callbacks[1](held);
        serial([&]{check(delivered==3 && brokerUptimeNs()<shortDeadline, "held before expiry");});
        std::this_thread::sleep_for(110ms);
        callbacks[0](nullptr);
        serial([&]{
            check(delivered==4, "drain expired surface");
            callbacks[0] = order.reserve(cutoff, [&](auto,auto,auto frame){
                check(!frame, "discard after close");
                ++delivered;
            });
            order.close();
            check(!order.reserve(cutoff, [](auto,auto,auto){}), "reject after close");
            check(delivered==4, "close waits for GPU");
        });
        auto late = renderer.compose(scene);
        check(late!=nullptr, "valid late surface");
        callbacks[0](late);
        serial([&]{check(delivered==5, "late completion drained");});
    }
    {
        DirectCompositionPool unconfigured(device), pool(device);
        check(pool.configure(32,4), "configure composition pool");
        check(!unconfigured.submit(scene, [](CVPixelBufferRef) { std::abort(); }),
              "unconfigured async submission rejects without a callback");
        check(!pool.submit(scene, {}), "async submission requires a callback");

        std::array<std::promise<CVPixelBufferRef>, 3> completions;
        std::array<std::future<CVPixelBufferRef>, 3> results;
        std::array<std::optional<DirectComposedFrame>, 3> frames;
        for (unsigned i = 0; i < completions.size(); ++i) {
            auto* completion = &completions[i];
            results[i] = completion->get_future();
            check(pool.submit(scene, [completion](CVPixelBufferRef buffer) {
                completion->set_value(buffer);
            }), "accept consecutive async submissions without waiting for any GPU completion");
            std::swap(scene.layers.front().views[0], scene.layers.front().views[1]);
        }
        std::swap(scene.layers.front().views[0], scene.layers.front().views[1]);

        std::set<IOSurfaceID> leased;
        for (unsigned i = 0; i < results.size(); ++i) {
            check(results[i].wait_for(5s) == std::future_status::ready, "async GPU completion arrives");
            const auto buffer = results[i].get();
            check(buffer && CVPixelBufferGetIOSurface(buffer), "async completion transfers an IOSurface lease");
            leased.insert(IOSurfaceGetID(CVPixelBufferGetIOSurface(buffer)));
            frames[i] = DirectComposedFrame::adopt(buffer, device, 16, 4);
            check(frames[i].has_value(), "adopt async stereo output");
        }
        check(leased.size() == frames.size(), "live compositor leases prevent surface reuse");
        for (unsigned i = 0; i < frames.size(); ++i) {
            for (unsigned eye = 0; eye < 2; ++eye) {
                auto command = [producer commandBuffer];
                check(frames[i]->eye(eye)(command, destination), "copy async eye for readback");
                [command commit];
                [command waitUntilCompleted];
                const uint32_t expected = (i + eye) % 2 ? 0xff00ff00 : 0xffff0000;
                check(command.status == MTLCommandBufferStatusCompleted && solid(destination, expected),
                      "async frame retains submitted eye pixels");
            }
        }
    }
    @autoreleasepool {
        auto pending = DirectComposedFrame::compose(renderer,scene,device,16,4);
        check(pending && pending->eye(0)(delayed,destination), "encode before dropping renderer ownership");
    }
    std::swap(scene.layers.front().views[0], scene.layers.front().views[1]);
    for (unsigned i=0; i<6; ++i) {
        @autoreleasepool {
            check(DirectComposedFrame::compose(renderer,scene,device,16,4).has_value(),
                  "reuse compositor pool while first blit is uncommitted");
        }
    }
    [delayed commit];
    [delayed waitUntilCompleted];
    check(delayed.status==MTLCommandBufferStatusCompleted && solid(destination,0xffff0000),
          "source survives renderer pool reuse before GPU commit");
    std::swap(scene.layers.front().views[0], scene.layers.front().views[1]);
    auto composed = DirectComposedFrame::compose(renderer,scene,device,16,4);
    check(composed && !composed->eye(2), "completed stereo composition and invalid view rejection");
#endif
    auto present = [&](Frame& frame, size_t slot, uint64_t cutoff, uint64_t wait = 0) {
        auto queue = broker->queue();
        serial([&] {
            Direct008Host::Eye eyes[2]{};
            eyes[0].hTexture = l[slot];
            eyes[1].hTexture = r[slot];
            eyes[0].bounds.uMax = eyes[0].bounds.vMax = 1;
            eyes[1].bounds.uMax = eyes[1].bounds.vMax = 1;
            eyes[0].mHmdPose.m[1][3] = 1.25f;
            check(broker->submitLayer(eyes), "broker single stereo layer");
            Direct008Host::EncodeEye a = [&](id<MTLCommandBuffer> command, id<MTLTexture> eye) {
                if (wait) [command encodeWaitForEvent:writer value:wait];
                return encodeClear(command, eye, MTLClearColorMake(1, 0, 0, 1));
            };
            Direct008Host::EncodeEye b = [](id<MTLCommandBuffer> command, id<MTLTexture> eye) {
                return encodeClear(command, eye, MTLClearColorMake(0, 1, 0, 1));
            };
#ifdef DIRECT_COMPOSE_TEST
            if (!wait && composed) {
                a = composed->eye(0);
                b = composed->eye(1);
                composed.reset();
            }
#endif
            const Broker::Complete complete = [queue, &frame](Broker::Fence fence, Broker::Dispatch outcome) {
                dispatch_assert_queue(queue);
                frame.published = outcome.outcome == Outcome::published;
                if (frame.beforeReturn) frame.beforeReturn();
                frame.sent.set_value({fence, std::move(outcome)});
            };
            const Release release = [queue, &frame](FrameTicket ticket, ReleaseReason reason) {
                dispatch_assert_queue(queue);
                if (!frame.published) std::abort();
                frame.released.set_value({ticket, reason});
            };
            check(!broker->beginPresent(a, b, 0, complete, release) &&
                  !broker->beginPresent(a, b, cutoff, {}, release) &&
                  !broker->beginPresent(a, b, cutoff, complete, {}), "broker requires deadline and both callbacks");
            const auto fence = broker->beginPresent(a, b, cutoff, complete, release);
            check(fence.has_value(), "broker admits transaction");
            frame.fence = *fence;
        });
    };
    const auto futureCutoff = [] { return brokerUptimeNs() + 5000000000ull; };
    Frame blocked;
    const auto cutoff = brokerUptimeNs() + 30000000;
    present(blocked, 0, cutoff, 1);
    check(blocked.result.wait_for(50ms) == std::future_status::timeout && brokerUptimeNs() >= cutoff,
          "no cancellation or publication while GPU writes remain blocked past cutoff");
    serial([&] {
        check(!broker->destroySet(l[0]) && !broker->destroySet(r[0]) &&
              broker->nextIndex(l[2]) == 1 && broker->nextIndex(r[2]) == 1,
              "both unpublished slots pinned after cutoff");
    });
    writer.signaledValue = 1;
    blocked.get(Outcome::expired);
    serial([&] {
        check(broker->nextIndex(l[2]) == 0 && broker->nextIndex(r[2]) == 0,
              "expired completion frees both slots without polling");
    });

    Frame first;
    present(first, 0, futureCutoff());
    const auto original = *first.get(Outcome::published);
    check(original.ticket.session == session && original.ticket.frame == 1 &&
          original.eyes[0].mHmdPose.m[1][3] == 1.25f, "broker carries scoped first ticket and layer metadata");
    serial([&] {
        check(broker->consume(original.ticket, [&](id<MTLCommandBuffer> command, id<MTLTexture> a, id<MTLTexture> b) {
            check(firstPixel(a) == std::array<uint8_t, 4>{0, 0, 255, 255} &&
                  firstPixel(b) == std::array<uint8_t, 4>{0, 255, 0, 255}, "broker exact stereo consumer readback");
#ifdef DIRECT_COMPOSE_TEST
            check(!converter.stereo(command,a,a,[](auto,auto){}),"reject aliased eyes");
            check(converter.stereo(command,a,b,[&](auto x,auto y){
                auto valid=[](CVPixelBufferRef p,int yf,int u,int v){
                    if(CVPixelBufferLockBaseAddress(p,kCVPixelBufferLock_ReadOnly))return false;
                    bool ok=true;
                    for(int plane=0;plane<2;++plane){
                        auto base=(unsigned char*)CVPixelBufferGetBaseAddressOfPlane(p,plane);
                        for(int row=0;row<(4>>plane);++row)for(int col=0;col<16;++col)
                            ok &= base[row*CVPixelBufferGetBytesPerRowOfPlane(p,plane)+col]==(plane?(col%2?v:u):yf);
                    }
                    CVPixelBufferUnlockBaseAddress(p,kCVPixelBufferLock_ReadOnly);
                    return ok;
                };
                converted.set_value(x&&y&&CVPixelBufferGetIOSurface(x)!=CVPixelBufferGetIOSurface(y)&&
                    valid(x,63,102,240)&&valid(y,173,42,26));
            }),"record NV12 pair");
            check(solid(a,0xffff0000) && solid(b,0xff00ff00), "all composed pixels reach correct eye");
#endif
            [command encodeWaitForEvent:reader value:1];
            return true;
        }), "broker holds one consumer");
    });

    auto behindConsumer = [&](Frame& frame, uint64_t deadline) {
        present(frame, 1, deadline);
        id<MTLCommandBuffer> barrier = [producer commandBuffer];
        [barrier commit];
        [barrier waitUntilCompleted];
        check(barrier.status == MTLCommandBufferStatusCompleted &&
              frame.result.wait_for(10ms) == std::future_status::timeout && brokerUptimeNs() < deadline,
              "producer completed while capacity still blocked before deadline");
    };
    Frame full;
    const auto timeout = brokerUptimeNs() + 250000000;
    behindConsumer(full, timeout);
    full.get(Outcome::expired);
    check(brokerUptimeNs() >= timeout && first.receipt.wait_for(0s) == std::future_status::timeout,
          "deadline timer wakes before consumer retirement");
    Frame retry;
    behindConsumer(retry, futureCutoff());
#ifdef DIRECT_COMPOSE_TEST
    check(delivered.wait_for(0s)==std::future_status::timeout,"no early NV12");
#endif
    reader.signaledValue = 1;
    expect(first.receipt, original.ticket, ReleaseReason::consumed);
#ifdef DIRECT_COMPOSE_TEST
    check(delivered.wait_for(2s)==std::future_status::ready&&delivered.get(),"both NV12 planes exact");
#endif
    const auto unblocked = *retry.get(Outcome::published);
    check(unblocked.ticket.frame == 2, "release wakes retry with no sequence gap");

    std::promise<Session> done;
    auto closed = done.get_future();
    serial([&] {
        check(!broker->consume(unblocked.ticket, [](id<MTLCommandBuffer>, id<MTLTexture>, id<MTLTexture>) {
            return false;
        }), "synchronous consumer rejection");
        check(broker->close([&](Session closing) {
            if (retry.receipt.wait_for(0s) != std::future_status::ready) std::abort();
            done.set_value(closing);
        }), "close directly after inline failure");
        check(retry.receipt.wait_for(0s) == std::future_status::timeout &&
              closed.wait_for(0s) == std::future_status::timeout,
              "deferred rejection receipt keeps drain outstanding on the same queue turn");
        check(!broker->close([](Session) { std::abort(); }), "single close callback");
    });
    check(closed.wait_for(5s) == std::future_status::ready && closed.get() == session,
          "broker drains only after deferred rejection receipt");
    expect(retry.receipt, unblocked.ticket, ReleaseReason::consumerFailed);

    broker = open(Route::physicalPico);
    check(broker && broker->session().generation > session.generation, "new external route generation");
    serial(install);
    Frame queued, stopping;
    present(queued, 0, futureCutoff());
    const auto published = *queued.get(Outcome::published);
    present(stopping, 1, futureCutoff(), 2);
    serial([&] { broker.reset(); });
    check(!open(Route::indexViaPico), "owner drop cannot reopen during active writes");
    writer.signaledValue = 2;
    expect(queued.receipt, published.ticket, ReleaseReason::cancelled);
    stopping.get(Outcome::cancelled);
    check(leases->drained(published.ticket.session), "producer callback drives detached session retirement");

    // Closing or dropping the owner from Complete must never free callback
    // context via Drained before the outer delivery has returned.
    for (const bool cancel : {false, true}) {
        broker = open(Route::physicalPico);
        check(bool(broker), "reentrant delivery test session");
        serial(install);
        const auto generation = broker->session();
        Frame terminal;
        std::promise<Session> drained;
        auto retired = drained.get_future();
        auto requestClose = [&] {
            check(broker->close([&](Session closing) {
                check(terminal.result.wait_for(0s) == std::future_status::ready,
                      "Drained must follow Complete, even on reentrant close");
                drained.set_value(closing);
            }), "accept single close around terminal delivery");
        };
        terminal.beforeReturn = [&] {
            if (!cancel) requestClose();
            check(!broker->nextIndex(l[2]), "nested close immediately stops host admission");
            broker.reset();
            check(retired.wait_for(0s) == std::future_status::timeout,
                  "reentrant owner teardown cannot drain inside Complete");
        };
        const uint64_t wait = cancel ? 4 : 3;
        present(terminal, 0, cancel ? futureCutoff() : brokerUptimeNs(), wait);
        if (cancel) serial(requestClose);
        writer.signaledValue = wait;
        check(retired.wait_for(5s) == std::future_status::ready && retired.get() == generation,
              "drain delivered after Complete returns");
        terminal.get(cancel ? Outcome::cancelled : Outcome::expired);
    }
}

} // namespace

int main() {
    @autoreleasepool {
        id<MTLDevice> device = MTLCreateSystemDefaultDevice();
        id<MTLCommandQueue> queue = [device newCommandQueue];
        check(queue != nil, "native Metal queue");
        auto leases = std::make_shared<StereoLeases>(queue, 1);
        constexpr Peer producer = 10;
        constexpr Peer consumer = 20;
        const auto active = leases->open(Route::physicalPico, producer, consumer, 16, 4);
        check(active.has_value(), "open one route");
        DirectSwapSets swaps(leases, *active, producer, 2);
        FixtureSet left;
        FixtureSet right;
        FixtureSet replacement;

        auto stale = *active;
        ++stale.generation;
        const auto leftRefs = sendRefs(left.rights[0]);
        const auto replacementRefs = sendRefs(replacement.rights[0]);
        check(!swaps.registerSet(*active, consumer, left.rights), "wrong peer registration");
        check(!swaps.registerSet(stale, producer, left.rights), "wrong session registration");
        check(!swaps.registerSet(*active, producer,
                                 {left.rights[0], MACH_PORT_NULL, left.rights[2]}),
              "invalid second capability rolls back first");
        check(!swaps.registerSet(*active, producer,
                                 {left.rights[0], left.rights[0], left.rights[2]}),
              "alias within one set");
        check(sendRefs(left.rights[0]) == leftRefs, "failed registration releases temporary rights");
        const auto leftHandles = swaps.registerSet(*active, producer, left.rights);
        check(leftHandles.has_value(), "left registration");
        check(sendRefs(left.rights[0]) == leftRefs + 1, "registry keeps its own send right");
        check(!swaps.registerSet(*active, producer, {right.rights[0], left.rights[0], right.rights[2]}),
              "registered surface alias between sets");
        const auto rightHandles = swaps.registerSet(*active, producer, right.rights);
        check(rightHandles.has_value(), "right registration");
        check(!swaps.registerSet(*active, producer, replacement.rights), "bounded registration");
        id<MTLTexture> stereoLeft = renderTarget(device, replacement.surfaces[0]);
        id<MTLTexture> stereoRight = renderTarget(device, right.surfaces[0]);
        id<MTLTexture> laterLeft = renderTarget(device, replacement.surfaces[1]);
        id<MTLTexture> laterRight = renderTarget(device, right.surfaces[1]);
        check(stereoLeft && stereoRight && laterLeft && laterRight, "renderer imports the reserved IOSurfaces");
        left.clear();
        right.clear();

        auto release = std::make_shared<std::promise<Receipt>>();
        auto result = release->get_future();
        const Release terminal = [release](FrameTicket ticket, ReleaseReason reason) {
            release->set_value({ticket, reason});
        };
        const auto leftZero = (*leftHandles)[0];
        const auto rightZero = (*rightHandles)[0];
        check(!swaps.publishReady(stale, producer, {leftZero, rightZero}, terminal), "stale submit");
        check(!swaps.publishReady(*active, consumer, {leftZero, rightZero}, terminal), "wrong peer submit");
        check(!swaps.publishReady(*active, producer, {leftZero, (*leftHandles)[1]}, terminal),
              "fixture requires separate stereo sets");
        check(swaps.nextIndex(*active, producer, (*leftHandles)[2]) == 0, "initial wrapped index");
        check(!swaps.reserveLayer(stale, producer, {leftZero, rightZero}), "stale layer reservation");
        check(!swaps.reserveLayer(*active, consumer, {leftZero, rightZero}), "wrong peer layer reservation");
        const auto discarded = swaps.reserveLayer(*active, producer, {leftZero, rightZero});
        check(discarded.has_value(), "reserve both eye images before Present");
        check(swaps.nextIndex(*active, producer, (*leftHandles)[2]) == 1, "queued image excluded");
        check(!swaps.destroySet(*active, producer, leftZero), "queued image prevents set destruction");
        check(!swaps.reserveLayer(*active, producer, {(*leftHandles)[1], (*rightHandles)[1]}),
              "second queued layer rejected by single-layer helper");
        check(!swaps.cancelLayer(*discarded, consumer), "wrong peer cannot discard reservation");
        check(swaps.cancelLayer(*discarded, producer), "discard queued layer");
        check(swaps.nextIndex(*active, producer, (*leftHandles)[2]) == 0, "discard releases slot");
        const auto reserved = swaps.reserveLayer(*active, producer, {leftZero, rightZero});
        check(reserved && reserved->sequence > discarded->sequence, "reservation token is never reused");
        check(!swaps.publishReserved(*discarded, producer, terminal), "stale token cannot publish new layer");
        check(!swaps.publishReserved(*reserved, consumer, terminal), "wrong peer cannot publish layer");
        const auto published = swaps.publishReserved(*reserved, producer, terminal);
        check(published.has_value(), "stereo submit after producer drops its right references");
        check(!swaps.cancelLayer(*reserved, producer), "accepted Present cannot be discarded as queued work");
        check(!swaps.publishReady(*active, producer, {leftZero, rightZero}, terminal),
              "busy slots cannot be resubmitted");
        check(!swaps.publishReady(*active, producer, {(*leftHandles)[1], (*rightHandles)[1]}, terminal),
              "full lease capacity rejects other slots");
        const auto blocked = swaps.reserveLayer(*active, producer, {(*leftHandles)[1], (*rightHandles)[1]});
        check(blocked.has_value(), "next layer can queue while a lease is in flight");
        check(!swaps.publishReserved(*blocked, producer, terminal), "full capacity rejects queued Present");
        check(swaps.nextIndex(*active, producer, (*leftHandles)[2]) == 2, "failed Present preserves pin");
        check(swaps.cancelLayer(*blocked, producer), "discard after failing to publish");
        check(swaps.nextIndex(*active, producer, (*leftHandles)[2]) == 1, "only published slot stays pinned");
        check(!swaps.destroySet(*active, producer, (*leftHandles)[2]), "busy set kept");

        id<MTLSharedEvent> barrier = [device newSharedEvent];
        check(barrier != nil, "Metal completion gate");
        check(leases->consume(*published, consumer,
            [&](id<MTLCommandBuffer> command, id<MTLTexture> leftEye, id<MTLTexture> rightEye) {
                [command encodeWaitForEvent:barrier value:1];
                return leftEye.width == 16 && rightEye.width == 16;
            }), "queue consumer work");
        check(!swaps.destroySet(*active, producer, leftZero), "GPU work keeps set busy");
        check(result.wait_for(0s) == std::future_status::timeout, "no early terminal receipt");
        barrier.signaledValue = 1;
        expect(result, *published, ReleaseReason::consumed);
        check(swaps.nextIndex(*active, producer, (*leftHandles)[2]) == 0, "retired slot reusable");
        check(!swaps.destroySet(*active, consumer, leftZero), "wrong peer destroy");
        check(swaps.destroySet(*active, producer, (*leftHandles)[1]), "destroy via member handle");
        check(!swaps.nextIndex(*active, producer, leftZero), "retired handle unresolvable");
        const auto recycled = swaps.registerSet(*active, producer, replacement.rights);
        check(recycled && (*recycled)[0] > (*rightHandles)[2], "new set never reuses handles in session");

        DirectSubmitAdapter::Eye eyes[2]{};
        eyes[0].hTexture = (*recycled)[0];
        eyes[1].hTexture = rightZero;
        for (auto& eye : eyes) {
            eye.bounds.uMax = 1.0f;
            eye.bounds.vMax = 1.0f;
        }
        eyes[0].mProjection.m[1][2] = 3.25f;
        eyes[1].mHmdPose.m[2][3] = -0.5f;
        {
            DirectSubmitAdapter transient(swaps, *active, producer);
            check(transient.submit(eyes), "adapter stages scoped layer");
            check(!swaps.destroySet(*active, producer, eyes[0].hTexture), "adapter pins eye");
        }
        check(swaps.nextIndex(*active, producer, (*recycled)[2]) == 0, "adapter destruction cancels layer");

        DirectSubmitAdapter adapter(swaps, *active, producer);
        eyes[1].hDepthTexture = (*rightHandles)[2];
        check(!adapter.submit(eyes), "adapter rejects unsupported depth");
        eyes[1].hDepthTexture = 0;
        check(!adapter.submit(eyes), "later valid layer cannot salvage rejected batch");
        check(adapter.endRejectedBatch(), "Present acknowledges rejected depth batch");
        eyes[0].bounds.uMin = 0.25f;
        check(!adapter.submit(eyes), "adapter rejects unsupported crop");
        check(adapter.endRejectedBatch(), "Present acknowledges rejected crop batch");
        eyes[0].bounds.uMin = 0.0f;
        check(adapter.submit(eyes), "valid layer queued");
        const auto rejectedLayer = adapter.queuedLayer();
        check(rejectedLayer.has_value(), "host can capture queued layer");
        check(!adapter.submit(eyes), "second SubmitLayer rejects batch");
        check(!adapter.queuedLayer(), "rejection drops the first layer");
        check(!adapter.presentVerified(rejectedLayer->reservation, terminal),
              "delayed fence cannot publish a rejected batch");
        check(swaps.nextIndex(*active, producer, (*recycled)[2]) == 0, "rejection unpins colors");
        check(!adapter.submit(eyes), "third SubmitLayer rejected in same batch");
        check(adapter.endRejectedBatch(), "Present acknowledges rejected multi-layer batch");
        check(!adapter.endRejectedBatch(), "no rejected batch left to acknowledge");
        check(adapter.submit(eyes), "valid layer after rejected batch");
        const auto discardedLayer = adapter.queuedLayer();
        check(discardedLayer.has_value(), "host can capture replacement layer");
        check(adapter.discard(discardedLayer->reservation), "host discards on missing Present evidence");
        check(adapter.submit(eyes), "next layer queued");
        const auto captured = adapter.queuedLayer();
        check(captured.has_value(), "next Present can capture metadata");
        eyes[0].mProjection.m[1][2] = 0.0f;
        eyes[1].mHmdPose.m[2][3] = 0.0f;
        const auto saved = adapter.queuedLayer();
        check(saved && saved->eyes[0].mProjection.m[1][2] == 3.25f &&
              saved->eyes[1].mHmdPose.m[2][3] == -0.5f, "layer metadata retained by value");
        check(!adapter.presentVerified(discardedLayer->reservation, terminal),
              "delayed verification cannot publish replacement layer");
        check(!adapter.discard(discardedLayer->reservation), "delayed discard cannot cancel replacement layer");
        check(!adapter.presentVerified(captured->reservation, {}), "invalid publication retains staged layer");
        check(adapter.queuedLayer().has_value(), "staged layer available after failure");

        auto cancelled = std::make_shared<std::promise<Receipt>>();
        auto cancellation = cancelled->get_future();
        DirectPresentGate missingEvent(adapter, device, nil);
        check(!missingEvent.arm(captured->reservation), "absent authorized event cannot arm a fence");

        id<MTLCommandQueue> producerQueue = [device newCommandQueue];
        DirectStereoProducer renderer(*active, producerQueue);
        DirectStereoProducer wrongRenderer(stale, producerQueue);
        id<MTLSharedEvent> leftWritten = [device newSharedEvent];
        id<MTLSharedEvent> rightGate = [device newSharedEvent];
        check(producerQueue && renderer.eventHandle() && leftWritten && rightGate, "producer GPU fixtures");
        DirectPresentGate gate(adapter, device, renderer.eventHandle());
        check(!gate.arm(discardedLayer->reservation), "stale reservation cannot acquire a new fence");
        const auto fence = gate.arm(captured->reservation);
        check(fence && fence->value == 1, "current reservation receives first ordered fence");
        check(gate.arm(captured->reservation) == fence, "arming same reservation is idempotent");
        auto wrongFence = *fence;
        ++wrongFence.value;
        check(!gate.tryPresent(wrongFence, terminal), "different fence value cannot publish");

        const DirectStereoProducer::EncodeEye writeLeft = [&](id<MTLCommandBuffer> command) {
            if (!encodeClear(command, stereoLeft, MTLClearColorMake(1, 0, 0, 1))) return false;
            [command encodeSignalEvent:leftWritten value:1];
            return true;
        };
        const DirectStereoProducer::EncodeEye writeRight = [&](id<MTLCommandBuffer> command) {
            [command encodeWaitForEvent:rightGate value:1];
            return encodeClear(command, stereoRight, MTLClearColorMake(0, 1, 0, 1));
        };
        check(!wrongRenderer.submit(*fence, writeLeft, writeRight), "producer rejects a different session");
        check(!renderer.submit(*fence, {}, writeRight), "producer requires both eye encoders");
        bool rejectedRight = false;
        check(!renderer.submit(*fence, writeLeft, [&](id<MTLCommandBuffer>) {
            rejectedRight = true;
            return false;
        }) && rejectedRight, "right-eye encoder can reject the whole stereo submission");
        id<MTLCommandBuffer> afterRejection = [producerQueue commandBuffer];
        check(afterRejection != nil, "queue barrier for uncommitted rejection");
        [afterRejection commit];
        [afterRejection waitUntilCompleted];
        check(leftWritten.signaledValue == 0, "rejected right-eye encoding never submits left-eye work");
        check(!gate.tryPresent(*fence, terminal), "rejected producer work cannot publish");

        const auto production = renderer.submit(*fence, writeLeft, writeRight);
        check(production != nullptr, "producer retries the same fence after encoding rejection");
        check(untilReady([&] { return leftWritten.signaledValue == 1; }), "left-eye progress before right-eye work");
        check(production->status() == DirectStereoProducer::Status::pending, "stereo GPU work still pending");
        auto nextFence = wrongFence;
        ++nextFence.reservation.sequence;
        check(!renderer.submit(nextFence, writeLeft, writeRight), "next fence cannot overtake pending work");
        check(!gate.tryPresent(*fence, terminal), "one eye cannot release a stereo reservation");
        check(!swaps.destroySet(*active, producer, eyes[0].hTexture), "unsignaled producer slot stays pinned");

        rightGate.signaledValue = 1;
        check(untilReady([&] { return production->status() != DirectStereoProducer::Status::pending; }),
              "GPU completion receipt deadline");
        check(production->status() == DirectStereoProducer::Status::ready, "producer completed both eye writes");
        check(firstPixel(stereoLeft) == std::array<uint8_t, 4>{0, 0, 255, 255} &&
              firstPixel(stereoRight) == std::array<uint8_t, 4>{0, 255, 0, 255},
              "ready receipt covers both distinct IOSurface eye writes");
        check(!renderer.submit(*fence, writeLeft, writeRight), "producer rejects duplicate committed fence");
        check(!renderer.submit(wrongFence, writeLeft, writeRight), "a committed reservation rejects a new value");
        check(!gate.tryPresent(*fence, {}), "rejected publication retains verified fence for retry");
        check(!gate.tryPresent(*fence, terminal, brokerUptimeNs()),
              "exclusive lease cutoff rolls back before consuming frame identity");
        const auto readyLayer = gate.tryPresent(*fence,
            [cancelled](FrameTicket ticket, ReleaseReason reason) { cancelled->set_value({ticket, reason}); });
        check(readyLayer && readyLayer->ticket.frame == published->frame + 1,
              "accepted adapter frames advance once");
        check(readyLayer->eyes[0].mProjection.m[1][2] == 3.25f &&
              readyLayer->eyes[1].mHmdPose.m[2][3] == -0.5f, "verified publication carries exact layer metadata");
        check(!adapter.queuedLayer(), "accepted publication transfers ownership to lease");
        check(!gate.tryPresent(*fence, terminal), "accepted fence cannot be replayed");
        eyes[0].hTexture = (*recycled)[1];
        eyes[1].hTexture = (*rightHandles)[1];
        check(adapter.submit(eyes), "next layer present at shutdown");
        const auto abandoned = adapter.queuedLayer();
        check(abandoned.has_value(), "host captures next layer");
        const auto laterFence = gate.arm(abandoned->reservation);
        check(laterFence && laterFence->value == fence->value + 1, "next layer has an independent receipt");
        check(!gate.tryPresent(*fence, terminal), "old receipt cannot publish new layer");
        check(!gate.tryPresent(*laterFence, terminal), "old event value cannot publish new layer");
        id<MTLSharedEvent> closeGate = [device newSharedEvent];
        check(closeGate != nil, "shutdown GPU fixture");
        const auto lateProduction = renderer.submit(*laterFence,
            [&](id<MTLCommandBuffer> command) {
                [command encodeWaitForEvent:closeGate value:1];
                return encodeClear(command, laterLeft, MTLClearColorMake(1, 0, 0, 1));
            },
            [&](id<MTLCommandBuffer> command) {
                return encodeClear(command, laterRight, MTLClearColorMake(0, 1, 0, 1));
            });
        check(lateProduction != nullptr, "next layer starts GPU work");
        check(wrongRenderer.closeAndPollDrained(), "idle renderer drains immediately");
        check(!renderer.closeAndPollDrained(), "blocked GPU retains the producer lease");
        check(renderer.eventHandle() == nil, "no event exports during drain");
        swaps.close();
        expect(cancellation, readyLayer->ticket, ReleaseReason::cancelled);
        // The fixture retains these producer textures and never reuses the slots.
        closeGate.signaledValue = 1;
        check(untilReady([&] { return lateProduction->status() != DirectStereoProducer::Status::pending; }) &&
              lateProduction->status() == DirectStereoProducer::Status::ready, "producer drains after route close");
        check(renderer.closeAndPollDrained() && renderer.closeAndPollDrained(), "stable terminal drain");
        auto postClose = *laterFence;
        ++postClose.value;
        ++postClose.reservation.sequence;
        check(!renderer.submit(postClose, writeLeft, writeRight), "closed producer cannot restart");
        check(!gate.tryPresent(*laterFence, terminal), "closed route rejects late fence completion");
        check(!swaps.cancelLayer(abandoned->reservation, producer), "close already discarded queued layer");
        check(!swaps.nextIndex(*active, producer, rightZero), "close invalidates registry handles");
        check(!swaps.registerSet(*active, producer, replacement.rights), "closed registry rejects sets");
        check(sendRefs(replacement.rights[0]) == replacementRefs, "close relinquishes the registry's rights");
        verifyHost(device, queue);
        verifyBroker(device, queue);
        std::printf("PASS macOS ARM64 native Direct008 swap sets checks=%u\n", checks);
    }
}
