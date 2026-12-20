#include "steamvr_cloud/pico/apple_video.hpp"
#include "steamvr_cloud/pico/session.hpp"

#include <algorithm>
#include <array>
#include <barrier>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <thread>

using namespace steamvr_cloud;
using namespace steamvr_cloud::pico;

namespace {

#define REQUIRE(condition)                                                               \
    do {                                                                                 \
        if (!(condition)) {                                                              \
            std::cerr << __func__ << ':' << __LINE__ << " failed: " << #condition << '\n'; \
            std::exit(EXIT_FAILURE);                                                     \
        }                                                                                \
    } while (false)

constexpr std::string_view fixture_id = "synthetic:external-contract-fixture";
constexpr Binding physical{Route::pico_physical, 1, 1, 0};
constexpr Binding external_index{Route::index_pico_external, 1, 2, 1};
constexpr StreamPair fixture_pair{{128, 128, SizeUnit::per_eye}, {256, 128, SizeUnit::packed}};
constexpr std::array fixture_pairs = {fixture_pair};
constexpr std::array fixture_rates = {Rate{90, 1}, Rate{8991, 100}};
constexpr EffectiveSettings fixture_settings{fixture_pair, {17982, 200}};
constexpr std::array short_payload{std::byte{1}, std::byte{2}};
constexpr std::array long_payload{std::byte{1}, std::byte{2}, std::byte{3}, std::byte{4}};

constexpr std::size_t index(Channel channel) {
    return static_cast<std::size_t>(channel);
}

constexpr PacketMetadata metadata(std::uint64_t sequence) {
    return {sequence, 0, 10};
}

SyntheticOffer synthetic_offer(Route route) {
    SyntheticOffer offer{SizeUnit::per_eye, SizeUnit::packed, fixture_pairs, fixture_rates, {}};
    offer.channels[index(Channel::video_to_endpoint)] = {2, 4, 5};
    offer.channels[index(Channel::audio_to_endpoint)] = {1, 4, 4};
    if (route == Route::pico_physical) {
        offer.channels[index(Channel::tracking_to_host)] = {2, 4, 8};
    } else {
        offer.channels[index(Channel::tracking_to_endpoint)] = {2, 4, 8};
        offer.channels[index(Channel::decoded_to_host)] = {2, 4, 8};
    }
    return offer;
}

void start_synthetic(ExternalSession& session, Binding binding) {
    REQUIRE(session.discover_synthetic(binding, fixture_id) == Status::ok);
    REQUIRE(session.pair_synthetic(binding) == Status::ok);
    REQUIRE(session.negotiate_synthetic(binding, synthetic_offer(binding.route), fixture_settings) == Status::ok);
    REQUIRE(session.start_synthetic(binding) == Status::ok);
}

void inventory_and_live_gate() {
    const auto catalog = inventory();
    REQUIRE(catalog.size() == 2);
    REQUIRE(catalog[0].build == Build::connect_10_6_6 && catalog[0].version == "10.6.6");
    REQUIRE(catalog[1].build == Build::connect_10_6_7 && catalog[1].version == "10.6.7");
    for (const auto& build : catalog) {
        for (const auto route : {Route::pico_physical, Route::index_pico_external}) {
            PrerequisiteMask requirements = 0;
            for (const auto& row : build.records) {
                if (row.route != route) {
                    continue;
                }
                REQUIRE(bit(row.prerequisite) != 0);
                REQUIRE((requirements & bit(row.prerequisite)) == 0);
                requirements |= bit(row.prerequisite);
                REQUIRE(!row.observation.empty());
                REQUIRE(row.state != EvidenceState::reviewed);
                if (row.state == EvidenceState::offline_reference) {
                    REQUIRE(!row.source.empty() && !row.locator.empty());
                }
            }
            REQUIRE(requirements == all_prerequisites);
            const auto review = review_live(route, build.build);
            REQUIRE(review.status == ReviewStatus::missing_evidence);
            REQUIRE(review.missing == all_prerequisites);

            ExternalSession session;
            const Binding binding{route, 1, 1, 0};
            const auto result = session.discover_live(binding, build.build);
            REQUIRE(result.status == Status::missing_evidence && result.missing == all_prerequisites);
            REQUIRE(!session.synthetic_snapshot());
            REQUIRE(session.pair_synthetic(binding) == Status::stale_scope);
            REQUIRE(session.discover_synthetic(binding, fixture_id) == Status::stale_scope);
        }
    }
    REQUIRE(review_live(Route::index_native, Build::connect_10_6_6).status == ReviewStatus::unsupported_route);
    REQUIRE(review_live(physical.route, static_cast<Build>(255)).status == ReviewStatus::unsupported_build);
    ExternalSession session;
    REQUIRE(session.discover_live(physical, static_cast<Build>(255)).status == Status::unsupported_build);
    REQUIRE(!session.synthetic_snapshot());
}

void serialized_lifecycle() {
    ExternalSession session;
    REQUIRE(session.pair_synthetic(physical) == Status::no_session);
    REQUIRE(session.discover_synthetic({Route::index_native, 1, 1, 0}, fixture_id) == Status::unsupported_route);
    REQUIRE(session.discover_synthetic({physical.route, 0, 1, 0}, fixture_id) == Status::invalid_binding);
    REQUIRE(session.discover_synthetic({physical.route, 1, 0, 0}, fixture_id) == Status::invalid_binding);
    REQUIRE(session.discover_synthetic(physical, fixture_id) == Status::ok);
    REQUIRE(session.synthetic_snapshot()->phase == Phase::discovered);
    REQUIRE(session.synthetic_snapshot()->fixture_id == fixture_id);
    REQUIRE(!session.synthetic_snapshot()->effective);
    REQUIRE(session.start_synthetic(physical) == Status::wrong_phase);
    REQUIRE(session.enqueue(physical, Channel::video_to_endpoint, metadata(1), short_payload) == Status::wrong_phase);
    REQUIRE(session.pair_synthetic(physical) == Status::ok);
    REQUIRE(session.pair_synthetic(physical) == Status::wrong_phase);
    REQUIRE(session.synthetic_snapshot()->phase == Phase::paired);
    REQUIRE(session.negotiate_synthetic(physical, synthetic_offer(physical.route), fixture_settings) == Status::ok);
    REQUIRE(session.synthetic_snapshot()->phase == Phase::negotiated);
    REQUIRE(session.synthetic_snapshot()->effective->visual_rate.numerator == 17982);
    REQUIRE(session.acquire(physical, Channel::video_to_endpoint).status == Status::wrong_phase);
    REQUIRE(session.start_synthetic(physical) == Status::ok);
    REQUIRE(session.synthetic_snapshot()->phase == Phase::streaming);

    REQUIRE(session.discover_synthetic(physical, fixture_id) == Status::stale_scope);
    auto other_revision = physical;
    ++other_revision.revision;
    REQUIRE(session.revoke(other_revision) == Status::stale_scope);
    REQUIRE(session.synthetic_snapshot()->binding == physical);
    REQUIRE(session.discover_live(external_index, Build::connect_10_6_7).status == Status::missing_evidence);
    REQUIRE(!session.synthetic_snapshot());
    REQUIRE(session.enqueue(physical, Channel::video_to_endpoint, metadata(1), short_payload) == Status::stale_scope);
}

void invalid_offers_keep_session_paired() {
    ExternalSession session;
    REQUIRE(session.discover_synthetic(external_index, fixture_id) == Status::ok);
    REQUIRE(session.pair_synthetic(external_index) == Status::ok);
    auto offer = synthetic_offer(physical.route);
    REQUIRE(session.negotiate_synthetic(external_index, offer, fixture_settings) == Status::invalid_capabilities);

    offer = synthetic_offer(external_index.route);
    offer.channels[index(Channel::audio_to_endpoint)].packets = 0;
    REQUIRE(session.negotiate_synthetic(external_index, offer, fixture_settings) == Status::invalid_capabilities);

    offer = synthetic_offer(external_index.route);
    for (auto& limits : offer.channels) {
        limits = {1, 1, max_channel_bytes};
    }
    REQUIRE(session.negotiate_synthetic(external_index, offer, fixture_settings) == Status::invalid_capabilities);

    offer = synthetic_offer(external_index.route);
    offer.decode_unit = SizeUnit::per_eye;
    REQUIRE(session.negotiate_synthetic(external_index, offer, fixture_settings) == Status::invalid_capabilities);

    offer = synthetic_offer(external_index.route);
    constexpr std::array unconfirmed = {Rate{90, 0}};
    offer.effective_rates = unconfirmed;
    REQUIRE(session.negotiate_synthetic(external_index, offer, fixture_settings) == Status::invalid_capabilities);

    offer = synthetic_offer(external_index.route);
    auto effective = fixture_settings;
    ++effective.pair.encode.width;
    REQUIRE(session.negotiate_synthetic(external_index, offer, effective) == Status::unsupported_effective_settings);
    effective = fixture_settings;
    effective.visual_rate = {91, 1};
    REQUIRE(session.negotiate_synthetic(external_index, offer, effective) == Status::unsupported_effective_settings);
    REQUIRE(session.synthetic_snapshot()->phase == Phase::paired);
    REQUIRE(!session.synthetic_snapshot()->effective);
    REQUIRE(session.negotiate_synthetic(external_index, offer, fixture_settings) == Status::ok);
    REQUIRE(session.start_synthetic(external_index) == Status::ok);
}

void bounded_transport() {
    ExternalSession session;
    start_synthetic(session, physical);
    const auto video = Channel::video_to_endpoint;
    const auto audio = Channel::audio_to_endpoint;
    REQUIRE(session.enqueue(physical, Channel::haptics_to_endpoint, metadata(1), short_payload) ==
            Status::channel_unavailable);
    REQUIRE(session.acquire(physical, static_cast<Channel>(255)).status == Status::channel_unavailable);
    REQUIRE(session.acquire(physical, video).status == Status::empty);
    REQUIRE(session.enqueue(physical, video, metadata(1), {}) == Status::invalid_packet);
    constexpr std::array<std::byte, 5> oversized{};
    REQUIRE(session.enqueue(physical, video, metadata(1), oversized) == Status::invalid_packet);
    REQUIRE(session.enqueue(physical, video, metadata(0), short_payload) == Status::stale_sequence);
    REQUIRE(session.enqueue(physical, video, metadata(1), long_payload) == Status::ok);
    REQUIRE(session.enqueue(physical, video, metadata(1), short_payload) == Status::stale_sequence);
    REQUIRE(session.enqueue(physical, video, metadata(2), short_payload) == Status::backpressure);
    REQUIRE(session.enqueue(physical, audio, metadata(1), short_payload) == Status::ok);
    REQUIRE(session.enqueue(physical, audio, metadata(2), short_payload) == Status::backpressure);

    auto first = session.acquire(physical, video);
    REQUIRE(first.status == Status::ok && first.handoff.has_value());
    REQUIRE(first.handoff->ticket.sequence() == 1);
    REQUIRE(first.handoff->ticket.channel() == video);
    REQUIRE(first.handoff->ticket.binding() == physical);
    REQUIRE(first.handoff->metadata.sample_ns == 0 && first.handoff->metadata.target_ns == 10);
    REQUIRE(std::ranges::equal(first.handoff->bytes, long_payload));
    REQUIRE(session.acquire(physical, video).status == Status::in_flight);
    REQUIRE(session.enqueue(physical, video, metadata(2), short_payload) == Status::backpressure);
    REQUIRE(session.complete(first.handoff->ticket) == Status::ok);
    REQUIRE(session.complete(first.handoff->ticket) == Status::invalid_ticket);
    REQUIRE(session.enqueue(physical, video, metadata(2), short_payload) == Status::ok);
    REQUIRE(session.enqueue(physical, video, metadata(3), short_payload) == Status::ok);
    REQUIRE(session.enqueue(physical, video, metadata(4), short_payload) == Status::backpressure);
    for (std::uint64_t sequence : {2, 3}) {
        const auto next = session.acquire(physical, video);
        REQUIRE(next.status == Status::ok && next.handoff->ticket.sequence() == sequence);
        REQUIRE(session.complete(next.handoff->ticket) == Status::ok);
    }
    REQUIRE(session.acquire(physical, video).status == Status::empty);
    REQUIRE(session.enqueue(physical, video, metadata(2), short_payload) == Status::stale_sequence);
}

void drain_and_revoke() {
    ExternalSession session;
    start_synthetic(session, physical);
    const auto video = Channel::video_to_endpoint;
    REQUIRE(session.enqueue(physical, video, metadata(1), short_payload) == Status::ok);
    REQUIRE(session.enqueue(physical, video, metadata(2), short_payload) == Status::ok);
    const auto received = session.acquire(physical, video);
    REQUIRE(received.status == Status::ok);
    REQUIRE(session.begin_drain(physical) == Status::ok);
    const auto drained = session.synthetic_snapshot();
    REQUIRE(drained->phase == Phase::draining && !drained->effective);
    REQUIRE(drained->channels[index(video)].queued == 0);
    REQUIRE(drained->channels[index(video)].reserved_bytes == short_payload.size());
    REQUIRE(session.finish_drain(physical) == Status::in_flight);
    REQUIRE(session.acquire(physical, video).status == Status::wrong_phase);
    REQUIRE(session.complete(received.handoff->ticket) == Status::ok);
    REQUIRE(session.finish_drain(physical) == Status::ok);
    REQUIRE(!session.synthetic_snapshot());

    start_synthetic(session, external_index);
    REQUIRE(session.enqueue(external_index, Channel::tracking_to_host, metadata(1), short_payload) ==
            Status::channel_unavailable);
    REQUIRE(session.enqueue(external_index, Channel::tracking_to_endpoint, metadata(1), short_payload) == Status::ok);
    const auto retired = session.acquire(external_index, Channel::tracking_to_endpoint);
    REQUIRE(retired.status == Status::ok);
    REQUIRE(session.revoke(external_index) == Status::ok);
    REQUIRE(session.revoke(external_index) == Status::stale_scope);
    REQUIRE(session.complete(retired.handoff->ticket) == Status::stale_scope);
    REQUIRE(!session.synthetic_snapshot());

    constexpr Binding next{Route::index_pico_external, 2, 3, 1};
    start_synthetic(session, next);
    REQUIRE(session.enqueue(next, Channel::tracking_to_endpoint, metadata(1), short_payload) == Status::ok);
    const auto active = session.acquire(next, Channel::tracking_to_endpoint);
    REQUIRE(active.status == Status::ok);
    REQUIRE(session.complete(retired.handoff->ticket) == Status::stale_scope);
    REQUIRE(session.complete(active.handoff->ticket) == Status::ok);
}

void fixture_and_epoch_limits() {
    ExternalSession session;
    start_synthetic(session, physical);
    REQUIRE(session.discover_synthetic(external_index, "fixture") == Status::invalid_fixture_id);
    REQUIRE(!session.synthetic_snapshot());
    REQUIRE(session.discover_synthetic(external_index, fixture_id) == Status::stale_scope);
    auto next = external_index;
    ++next.epoch;
    REQUIRE(session.discover_synthetic(next, std::string(fixture_id) + '\n') == Status::invalid_fixture_id);
    next.epoch = std::numeric_limits<Epoch>::max();
    REQUIRE(session.discover_synthetic(next, fixture_id) == Status::ok);
    REQUIRE(session.revoke(next) == Status::ok);
    REQUIRE(session.discover_synthetic(next, fixture_id) == Status::stale_scope);
}

void receipt_scope_and_concurrent_revocation() {
    ExternalSession first;
    ExternalSession second;
    start_synthetic(first, physical);
    start_synthetic(second, physical);
    const auto video = Channel::video_to_endpoint;
    REQUIRE(first.enqueue(physical, video, metadata(1), short_payload) == Status::ok);
    REQUIRE(second.enqueue(physical, video, metadata(1), short_payload) == Status::ok);
    const auto first_packet = first.acquire(physical, video);
    const auto second_packet = second.acquire(physical, video);
    REQUIRE(first_packet.status == Status::ok && second_packet.status == Status::ok);
    REQUIRE(second.complete(first_packet.handoff->ticket) == Status::invalid_ticket);

    std::barrier begin(2);
    Status completion = Status::invalid_ticket;
    std::thread callback([&] {
        begin.arrive_and_wait();
        completion = second.complete(second_packet.handoff->ticket);
    });
    begin.arrive_and_wait();
    REQUIRE(second.revoke(physical) == Status::ok);
    callback.join();
    REQUIRE(completion == Status::ok || completion == Status::stale_scope);
    REQUIRE(!second.synthetic_snapshot());
    REQUIRE(second.complete(second_packet.handoff->ticket) == Status::stale_scope);
    REQUIRE(first.complete(first_packet.handoff->ticket) == Status::ok);
}

void hardware_query_limits() {
    using namespace steamvr_cloud::pico::apple;
    REQUIRE(query_hardware_decode(static_cast<Codec>(255)) == HardwareDecode::unavailable);
#if !defined(__APPLE__)
    REQUIRE(query_hardware_decode(Codec::h264) == HardwareDecode::unavailable);
    REQUIRE(query_hardware_decode(Codec::hevc) == HardwareDecode::unavailable);
#endif
}

} // namespace

int main() {
    inventory_and_live_gate();
    serialized_lifecycle();
    invalid_offers_keep_session_paired();
    bounded_transport();
    drain_and_revoke();
    fixture_and_epoch_limits();
    receipt_scope_and_concurrent_revocation();
    hardware_query_limits();
    std::cout << "8 PICO external-route contract tests passed with synthetic fixtures\n";
}
