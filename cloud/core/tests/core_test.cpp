#include <steamvr_cloud/core/service.hpp>
#include <steamvr_cloud/core/wire.hpp>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <source_location>
#include <string_view>
#include <thread>
#include <vector>

using namespace steamvr_cloud;
using namespace steamvr_cloud::core;

namespace {

void check(bool success, std::string_view expression,
           std::source_location where = std::source_location::current()) {
    if (!success) {
        std::cerr << where.file_name() << ':' << where.line() << ": " << expression << '\n';
        std::abort();
    }
}

#define CHECK(expression) check(static_cast<bool>(expression), #expression)

PoseBytes encode(PoseMessage message) {
    PoseBytes bytes{};
    CHECK(encode_pose(message, bytes) == WireError::none);
    return bytes;
}

PoseBytes framed_pose(SessionId session, Epoch epoch, std::uint64_t sequence) {
    PoseMessage message{};
    message.header.session_id = session;
    message.header.epoch = epoch;
    message.header.sequence = sequence;
    return encode(message);
}

void golden_wire() {
    PoseMessage message{};
    message.header.session_id = 0x0807060504030201;
    message.header.epoch = 0x1817161514131211;
    message.header.sequence = 0x2827262524232221;
    message.header.host_ns = 0x3837363534333231;
    auto& pose = message.pose;
    pose.device = 0x44434241;
    pose.space = 0x54535251;
    pose.validity = 0x64636261;
    pose.origin_revision = 0x74737271;
    pose.sample_ns = 0x8887868584838281;
    pose.target_ns = 0x9897969594939291;
    pose.position = {1.0F, -2.0F, 0.5F};
    pose.orientation_xyzw = {0.25F, -0.125F, 0.0F, 1.0F};
    pose.linear = {3.0F, 4.0F, 8.0F};
    pose.angular = {-0.0F, -4.0F, 16.0F};
    const auto bytes = encode(message);

    constexpr std::string_view hex =
        "53565243" "0100" "0000" "0100" "0000" "88000000"
        "0102030405060708" "1112131415161718" "2122232425262728" "3132333435363738"
        "41424344" "51525354" "61626364" "71727374" "8182838485868788" "9192939495969798"
        "0000803f" "000000c0" "0000003f"
        "0000803e" "000000be" "00000000" "0000803f"
        "00004040" "00008040" "00000041"
        "00000080" "000080c0" "00008041"
        "00000000";
    static_assert(hex.size() == pose_message_size * 2);
    constexpr std::string_view digits = "0123456789abcdef";
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        const auto golden = (digits.find(hex[2 * i]) << 4) | digits.find(hex[2 * i + 1]);
        CHECK(std::to_integer<unsigned>(bytes[i]) == golden);
    }

    std::array<std::byte, pose_message_size + 1> unaligned{};
    std::ranges::copy(bytes, unaligned.begin() + 1);
    const auto decoded = decode_pose(std::span(unaligned).subspan(1));
    CHECK(decoded);
    CHECK(encode(decoded.message) == bytes);
}

void rejected_wire() {
    const auto valid = framed_pose(1, 2, 3);
    for (std::size_t length = 0; length < valid.size(); ++length) {
        const auto expected = length < header_size ? WireError::truncated_header : WireError::invalid_length;
        CHECK(decode_pose(std::span(valid).first(length)).error == expected);
    }
    const auto changed = [&valid](std::size_t index, std::byte value) {
        auto bytes = valid;
        bytes[index] = value;
        return bytes;
    };
    CHECK(decode_pose(changed(0, std::byte{0})).error == WireError::invalid_magic);
    CHECK(decode_pose(changed(4, std::byte{2})).error == WireError::unsupported_major);
    CHECK(decode_pose(changed(6, std::byte{1})).error == WireError::unsupported_minor);
    CHECK(decode_pose(changed(8, std::byte{2})).error == WireError::unsupported_kind);
    CHECK(decode_pose(changed(10, std::byte{1})).error == WireError::unsupported_flags);
    CHECK(decode_pose(changed(15, std::byte{1})).error == WireError::invalid_length);
    CHECK(decode_pose(changed(135, std::byte{1})).error == WireError::nonzero_reserved);

    std::vector<std::byte> extended(valid.begin(), valid.end());
    extended.push_back(std::byte{0xa5});
    extended[12] = std::byte{pose_message_size + 1};
    constexpr MinorVersionPolicy negotiated_minor{1};
    CHECK(decode_pose(extended, negotiated_minor).error == WireError::invalid_length);
    extended[6] = std::byte{1};
    CHECK(decode_pose(extended).error == WireError::unsupported_minor);
    CHECK(decode_pose(extended, negotiated_minor));
    extended[6] = std::byte{2};
    CHECK(decode_pose(extended, negotiated_minor).error == WireError::unsupported_minor);
    extended[6] = std::byte{1};
    extended[4] = std::byte{2};
    CHECK(decode_pose(extended, negotiated_minor).error == WireError::unsupported_major);
    extended[4] = std::byte{1};
    extended[11] = std::byte{1};
    CHECK(decode_pose(extended, negotiated_minor).error == WireError::unsupported_flags);
    extended[11] = std::byte{0};
    extended[12] = std::byte{pose_message_size};
    CHECK(decode_pose(extended, negotiated_minor).error == WireError::invalid_length);
    extended.resize(pose_message_size - 1);
    extended[12] = std::byte{pose_message_size - 1};
    CHECK(decode_pose(extended, negotiated_minor).error == WireError::invalid_length);
    CHECK(decode_pose(valid, negotiated_minor));

    auto nonfinite = valid;
    nonfinite[82] = std::byte{0x80};
    nonfinite[83] = std::byte{0x7f};
    CHECK(decode_pose(nonfinite).error == WireError::nonfinite_pose);
    PoseMessage message{};
    message.pose.angular[2] = std::numeric_limits<float>::quiet_NaN();
    auto destination = valid;
    CHECK(encode_pose(message, destination) == WireError::nonfinite_pose);
    CHECK(destination == valid);
    message.header.minor = 1;
    CHECK(encode_pose(message, destination) == WireError::unsupported_minor);
    CHECK(destination == valid);
}

Service::RouteGrant start_running(Service& service, Session session) {
    CHECK(service.start(session) == ServiceError::none);
    CHECK(service.begin_negotiation(session.epoch) == ServiceError::none);
    constexpr std::array<Service::DeviceId, 2> devices{0, 5};
    CHECK(service.mark_devices_ready(session.epoch, devices) == ServiceError::none);
    CHECK(service.mark_display_ready(session.epoch) == ServiceError::none);
    CHECK(service.run(session.epoch) == ServiceError::none);
    const auto grant = service.route_grant(session.epoch);
    CHECK(grant);
    CHECK(!Service::RouteGrant{}.session());
    const auto scope = grant.value.session();
    CHECK(scope && scope->id == session.id && scope->epoch == session.epoch
          && scope->route == session.route);
    return grant.value;
}

void readiness() {
    Service service(2, 2);
    CHECK(service.phase() == ServicePhase::stopped);
    CHECK(service.start({1, 0, Route::index_native}) == ServiceError::invalid_session);
    CHECK(service.start({1, 1, static_cast<Route>(0)}) == ServiceError::invalid_session);
    CHECK(service.start({1, 1, Route::index_native}) == ServiceError::none);
    CHECK(service.phase() == ServicePhase::starting);
    CHECK(service.start({1, 2, Route::pico_physical}) == ServiceError::wrong_phase);
    CHECK(service.run(1) == ServiceError::wrong_phase);
    CHECK(service.begin_negotiation(2) == ServiceError::stale_epoch);
    CHECK(service.begin_negotiation(1) == ServiceError::none);
    CHECK(service.phase() == ServicePhase::negotiating);
    CHECK(service.mark_devices_ready(1, {}) == ServiceError::invalid_devices);
    std::array<Service::DeviceId, 2> devices{0, 0};
    CHECK(service.mark_devices_ready(1, devices) == ServiceError::invalid_devices);
    devices[1] = 3;
    CHECK(service.mark_devices_ready(1, devices) == ServiceError::none);
    CHECK(service.phase() == ServicePhase::devices_ready);
    devices[0] = 9;
    auto discovered = service.discover_devices(1);
    CHECK(discovered);
    CHECK(discovered.value[0] == 0 && discovered.value[1] == 3);
    discovered.value[1] = 1;
    CHECK(service.discover_devices(1).value[1] == 3);
    CHECK(service.route_grant(1).error == ServiceError::wrong_phase);
    CHECK(service.mark_display_ready(1) == ServiceError::none);
    CHECK(service.phase() == ServicePhase::display_ready);
    CHECK(service.route_grant(1).error == ServiceError::wrong_phase);
    CHECK(service.run(1) == ServiceError::none);
    CHECK(service.phase() == ServicePhase::running);
    CHECK(service.route_grant(1));
    CHECK(service.begin_drain(1) == ServiceError::none);
    CHECK(service.phase() == ServicePhase::draining);
    CHECK(service.route_grant(1).error == ServiceError::wrong_phase);
    CHECK(service.finish_drain(1) == ServiceError::none);
    CHECK(service.phase() == ServicePhase::stopped);
    CHECK(service.start({1, 1, Route::pico_physical}) == ServiceError::stale_epoch);
    CHECK(service.start({1, 2, Route::pico_physical}) == ServiceError::none);
    CHECK(service.mark_display_ready(1) == ServiceError::stale_epoch);
    CHECK(service.begin_drain(2) == ServiceError::none);
    CHECK(service.finish_drain(2) == ServiceError::none);
}

void queue_behavior() {
    Service service(2, 1);
    const Session session{42, 7, Route::index_pico_external};
    const auto grant = start_running(service, session);
    Service foreign(2, 1);
    const auto foreign_grant = start_running(foreign, session);
    CHECK(service.dequeue_pose(foreign_grant).error == ServiceError::invalid_grant);
    auto first = framed_pose(42, 7, 1);
    const auto first_copy = first;
    const auto second = framed_pose(42, 7, 2);
    const auto third = framed_pose(42, 7, 3);
    CHECK(service.enqueue_pose(grant, std::span(first).first(12)) == ServiceError::malformed_pose);
    CHECK(service.enqueue_pose(grant, framed_pose(42, 6, 1)) == ServiceError::pose_identity_mismatch);
    CHECK(service.enqueue_pose(grant, framed_pose(43, 7, 1)) == ServiceError::pose_identity_mismatch);
    CHECK(service.enqueue_pose(grant, framed_pose(42, 7, 0)) == ServiceError::non_increasing_sequence);
    CHECK(service.enqueue_pose(grant, first) == ServiceError::none);
    first.fill(std::byte{0xff});
    CHECK(service.enqueue_pose(grant, second) == ServiceError::none);
    CHECK(service.enqueue_pose(grant, second) == ServiceError::non_increasing_sequence);
    CHECK(service.enqueue_pose(grant, third) == ServiceError::queue_full);
    const auto result = service.dequeue_pose(grant);
    CHECK(result);
    CHECK(result.value == first_copy);
    CHECK(service.enqueue_pose(grant, third) == ServiceError::none);
    CHECK(service.begin_drain(7) == ServiceError::none);
    CHECK(service.enqueue_pose(grant, framed_pose(42, 7, 4)) == ServiceError::wrong_phase);
    CHECK(service.dequeue_pose(grant).value == second);
    CHECK(service.finish_drain(7) == ServiceError::none);
    CHECK(service.dequeue_pose(grant).error == ServiceError::invalid_grant);
    const auto fresh = start_running(service, {42, 8, Route::index_native});
    CHECK(service.dequeue_pose(fresh).error == ServiceError::queue_empty);
    CHECK(service.enqueue_pose(grant, first_copy) == ServiceError::invalid_grant);
    CHECK(service.enqueue_pose(fresh, framed_pose(42, 8, 1)) == ServiceError::none);
}

void leases() {
    Service service(1, 2);
    const auto grant = start_running(service, {1, 1, Route::index_native});
    CHECK(service.slot_status(0).value.phase == SlotPhase::free);
    CHECK(service.slot_status(2).error == ServiceError::invalid_slot);
    const auto producer = service.reserve_slot(grant);
    CHECK(producer && producer.value.slot() == 0);
    CHECK(service.slot_status(0).value.phase == SlotPhase::producer_writing);
    CHECK(service.complete_producer(producer.value) == ServiceError::invalid_lease);
    CHECK(service.submit_slot(grant, producer.value, 0) == ServiceError::invalid_reader_count);
    CHECK(service.submit_slot(grant, producer.value, 2) == ServiceError::none);
    CHECK(service.slot_status(0).value.phase == SlotPhase::submitted);
    CHECK(service.claim_read(grant, producer.value).error == ServiceError::invalid_lease);
    CHECK(service.complete_producer(producer.value) == ServiceError::none);
    CHECK(service.complete_producer(producer.value) == ServiceError::invalid_lease);
    const auto reader_one = service.claim_read(grant, producer.value);
    const auto reader_two = service.claim_read(grant, producer.value);
    CHECK(reader_one && reader_two);
    CHECK(reader_one.value.slot() == 0 && reader_two.value.slot() == 0);
    CHECK(service.slot_status(0).value.phase == SlotPhase::reading);
    CHECK(service.claim_read(grant, producer.value).error == ServiceError::invalid_lease);
    CHECK(service.release_output(reader_one.value) == ServiceError::invalid_lease);
    CHECK(service.complete_read(reader_one.value) == ServiceError::none);
    CHECK(service.complete_read(reader_one.value) == ServiceError::invalid_lease);
    CHECK(service.complete_read(reader_two.value) == ServiceError::none);
    CHECK(service.slot_status(0).value.phase == SlotPhase::output_owned);
    CHECK(service.release_output(reader_one.value) == ServiceError::none);
    CHECK(service.slot_status(0).value.phase == SlotPhase::output_owned);

    const auto newer = service.reserve_slot(grant);
    CHECK(newer && newer.value.slot() == 1);
    CHECK(service.submit_slot(grant, newer.value, 1) == ServiceError::none);
    CHECK(service.complete_producer(newer.value) == ServiceError::none);
    const auto newer_read = service.claim_read(grant, newer.value);
    CHECK(newer_read);
    CHECK(service.complete_read(newer_read.value) == ServiceError::none);
    CHECK(service.release_output(newer_read.value) == ServiceError::none);
    CHECK(service.slot_status(0).value.phase == SlotPhase::output_owned);
    CHECK(service.slot_status(1).value.phase == SlotPhase::retired);
    const auto writing = service.reserve_slot(grant);
    CHECK(writing && writing.value.slot() == 1);
    CHECK(service.reserve_slot(grant).error == ServiceError::slots_busy);

    CHECK(service.begin_drain(1) == ServiceError::none);
    CHECK(service.reserve_slot(grant).error == ServiceError::wrong_phase);
    CHECK(service.finish_drain(1) == ServiceError::none);
    CHECK(service.slot_status(0).value.quarantined && service.slot_status(1).value.quarantined);
    const Session session{1, 2, Route::pico_physical};
    const auto fresh = start_running(service, session);
    CHECK(service.reserve_slot(grant).error == ServiceError::invalid_grant);
    CHECK(service.reserve_slot(fresh).error == ServiceError::slots_busy);
    Service foreign(1, 2);
    const auto foreign_grant = start_running(foreign, session);
    const auto foreign_producer = foreign.reserve_slot(foreign_grant);
    CHECK(foreign_producer && foreign_producer.value.slot() == 0);
    CHECK(service.discard_producer(foreign_producer.value) == ServiceError::invalid_lease);
    CHECK(foreign.release_output(reader_two.value) == ServiceError::invalid_lease);
    CHECK(service.release_output(reader_two.value) == ServiceError::none);
    CHECK(service.release_output(reader_two.value) == ServiceError::invalid_lease);
    const auto recycled = service.reserve_slot(fresh);
    CHECK(recycled && recycled.value.slot() == 0);
    CHECK(service.release_output(reader_two.value) == ServiceError::invalid_lease);
    CHECK(service.discard_producer(writing.value) == ServiceError::none);
    CHECK(service.discard_producer(writing.value) == ServiceError::invalid_lease);
    CHECK(!service.slot_status(1).value.quarantined);
}

void retired_completion() {
    Service service(1, 2);
    const auto grant = start_running(service, {1, 1, Route::index_native});
    const auto pending = service.reserve_slot(grant);
    const auto reading = service.reserve_slot(grant);
    CHECK(pending && reading);
    CHECK(service.submit_slot(grant, pending.value, 1) == ServiceError::none);
    CHECK(service.submit_slot(grant, reading.value, 2) == ServiceError::none);
    CHECK(service.complete_producer(reading.value) == ServiceError::none);
    const auto reader = service.claim_read(grant, reading.value);
    CHECK(reader);
    CHECK(service.begin_drain(1) == ServiceError::none);
    CHECK(service.claim_read(grant, reading.value).error == ServiceError::wrong_phase);
    CHECK(service.finish_drain(1) == ServiceError::none);
    CHECK(service.slot_status(0).value.quarantined && service.slot_status(1).value.quarantined);
    CHECK(service.complete_producer(pending.value) == ServiceError::none);
    CHECK(service.complete_read(reader.value) == ServiceError::none);
    CHECK(!service.slot_status(0).value.quarantined && service.slot_status(1).value.quarantined);
    CHECK(service.release_output(reader.value) == ServiceError::none);
    CHECK(!service.slot_status(1).value.quarantined);
}

void supersession() {
    Service service(1, 2);
    const auto grant = start_running(service, {1, 1, Route::index_native});
    const auto earlier = service.reserve_slot(grant);
    const auto successor = service.reserve_slot(grant);
    CHECK(earlier && successor);
    CHECK(service.submit_slot(grant, earlier.value, 1) == ServiceError::none);
    CHECK(service.supersede_unclaimed_slot(grant, earlier.value, successor.value) ==
          ServiceError::invalid_lease);
    CHECK(service.submit_slot(grant, successor.value, 1) == ServiceError::none);
    CHECK(service.supersede_unclaimed_slot(grant, successor.value, earlier.value) ==
          ServiceError::invalid_lease);
    CHECK(service.supersede_unclaimed_slot(grant, earlier.value, successor.value) ==
          ServiceError::none);
    CHECK(service.supersede_unclaimed_slot(grant, earlier.value, successor.value) ==
          ServiceError::invalid_lease);
    CHECK(service.slot_status(0).value.phase == SlotPhase::retired);
    CHECK(service.slot_status(0).value.quarantined);
    CHECK(service.complete_producer(successor.value) == ServiceError::none);
    const auto successor_reader = service.claim_read(grant, successor.value);
    CHECK(successor_reader);
    CHECK(service.reserve_slot(grant).error == ServiceError::slots_busy);
    CHECK(service.complete_producer(earlier.value) == ServiceError::none);
    CHECK(service.claim_read(grant, earlier.value).error == ServiceError::invalid_lease);
    CHECK(!service.slot_status(0).value.quarantined);
    const auto reclaimed = service.reserve_slot(grant);
    CHECK(reclaimed && reclaimed.value.slot() == 0);
    CHECK(service.submit_slot(grant, reclaimed.value, 1) == ServiceError::none);
    CHECK(service.supersede_unclaimed_slot(grant, successor.value, reclaimed.value) ==
          ServiceError::invalid_lease);
    CHECK(service.discard_read(successor_reader.value) == ServiceError::none);
    CHECK(service.discard_read(successor_reader.value) == ServiceError::invalid_lease);
    CHECK(service.slot_status(1).value.phase == SlotPhase::retired);
}

void threaded_queue() {
    Service service(4, 1);
    const auto grant = start_running(service, {1, 1, Route::pico_physical});
    constexpr std::uint64_t messages = 1000;
    std::jthread producer([&] {
        for (std::uint64_t sequence = 1; sequence <= messages; ++sequence) {
            const auto bytes = framed_pose(1, 1, sequence);
            auto status = service.enqueue_pose(grant, bytes);
            while (status == ServiceError::queue_full) {
                std::this_thread::yield();
                status = service.enqueue_pose(grant, bytes);
            }
            CHECK(status == ServiceError::none);
        }
    });
    for (std::uint64_t sequence = 1; sequence <= messages; ++sequence) {
        auto result = service.dequeue_pose(grant);
        while (result.error == ServiceError::queue_empty) {
            std::this_thread::yield();
            result = service.dequeue_pose(grant);
        }
        CHECK(result);
        const auto decoded = decode_pose(result.value);
        CHECK(decoded && decoded.message.header.sequence == sequence);
    }
    producer.join();
    CHECK(service.dequeue_pose(grant).error == ServiceError::queue_empty);
}

} // namespace

int main() {
    golden_wire();
    rejected_wire();
    readiness();
    queue_behavior();
    leases();
    retired_completion();
    supersession();
    threaded_queue();
    std::cout << "Cloud core tests passed\n";
}
