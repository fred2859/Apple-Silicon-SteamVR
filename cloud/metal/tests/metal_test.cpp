#include <steamvr_cloud/metal/stereo_pool.hpp>

#include "../apple/harness_wire.hpp"

#include <array>
#include <cstdlib>
#include <iostream>

using namespace steamvr_cloud;
using namespace steamvr_cloud::core;
using namespace steamvr_cloud::metal;

namespace {

#define REQUIRE(condition)                                                                \
    do {                                                                                  \
        if (!(condition)) {                                                               \
            std::cerr << __func__ << ':' << __LINE__ << " failed: " << #condition << '\n';  \
            std::exit(EXIT_FAILURE);                                                      \
        }                                                                                 \
    } while (false)

constexpr PoolKey key{17, 1, 7, 83};
constexpr Geometry geometry{64, 64, 256};
constexpr std::size_t allocation = 64 * 256;

Service::RouteGrant start(Service& service, PoolKey scope = key) {
    REQUIRE(service.start({scope.session, scope.epoch, Route::index_native}) == ServiceError::none);
    REQUIRE(service.begin_negotiation(scope.epoch) == ServiceError::none);
    constexpr std::array<Service::DeviceId, 1> fixtures{1};
    REQUIRE(service.mark_devices_ready(scope.epoch, fixtures) == ServiceError::none);
    REQUIRE(service.mark_display_ready(scope.epoch) == ServiceError::none);
    REQUIRE(service.run(scope.epoch) == ServiceError::none);
    const auto grant = service.route_grant(scope.epoch);
    REQUIRE(grant);
    return grant.value;
}

void end(Service& service) {
    REQUIRE(service.begin_drain(key.epoch) == ServiceError::none);
    REQUIRE(service.finish_drain(key.epoch) == ServiceError::none);
}

SlotRegistration registration(std::uint32_t slot, PoolKey scope = key) {
    return {scope, slot, geometry, {slot * 2 + 1, slot * 2 + 2}, {allocation, allocation}, timeline_base(slot)};
}

Frame reserve(StereoPool& pool, std::uint64_t id = 1) {
    const auto result = pool.reserve(id, 1'000'000, 1);
    REQUIRE(result.error == Error::none);
    return result.frame;
}

Timeline ready_only(Frame frame) {
    return {frame.values.ready, frame.values.retired - 1};
}

void submit_and_claim(StereoPool& pool, Frame frame, Timeline prior) {
    REQUIRE(pool.submit(frame, prior) == Error::none);
    REQUIRE(pool.complete_producer(frame, GpuResult::completed, ready_only(frame)) == Error::none);
    REQUIRE(pool.claim_reader(frame, ready_only(frame)) == Error::none);
}

void registration_contract() {
    Service service(1, 2);
    const auto grant = start(service);
    StereoPool pool(service, grant, key, 2);
    REQUIRE(pool.reserve(1, 1, 1).error == Error::wrong_phase);
    REQUIRE(pool.register_slot(registration(2)) == Error::invalid_registration);
    auto bad = registration(0);
    bad.pool.device_registry_id++;
    REQUIRE(pool.register_slot(bad) == Error::invalid_registration);
    bad = registration(0);
    bad.initial.retired = timeline_base(1).retired;
    REQUIRE(pool.register_slot(bad) == Error::invalid_registration);
    bad = registration(0);
    bad.surface_ids[1] = bad.surface_ids[0];
    REQUIRE(pool.register_slot(bad) == Error::invalid_registration);
    bad = registration(0);
    bad.allocation_bytes[1] = allocation - 1;
    REQUIRE(pool.register_slot(bad) == Error::invalid_registration);
    REQUIRE(pool.register_slot(registration(0)) == Error::none);
    REQUIRE(pool.register_slot(registration(0)) == Error::wrong_phase);
    bad = registration(1);
    bad.surface_ids[1] = registration(0).surface_ids[0];
    REQUIRE(pool.register_slot(bad) == Error::duplicate_surface);
    REQUIRE(pool.reserve(1, 1, 1).error == Error::wrong_phase);
    REQUIRE(pool.register_slot(registration(1)) == Error::none);
    REQUIRE(!pool.inspect(2));
    REQUIRE(pool.inspect(0)->phase == Phase::available);

    StereoPool mismatched_capacity(service, grant, key, 1);
    REQUIRE(mismatched_capacity.register_slot(registration(0)) == Error::invalid_pool);
    PoolKey other = key;
    ++other.session;
    StereoPool mismatched_session(service, grant, other, 2);
    REQUIRE(mismatched_session.register_slot(registration(0, other)) == Error::invalid_pool);
}

void independent_slot_timelines() {
    Service service(1, 2);
    StereoPool pool(service, start(service), key, 2);
    REQUIRE(pool.register_slot(registration(0)) == Error::none);
    REQUIRE(pool.register_slot(registration(1)) == Error::none);
    const auto first = reserve(pool);
    const auto second = reserve(pool, 2);
    REQUIRE(first.slot == 0 && second.slot == 1);
    REQUIRE(first.values.ready != second.values.ready && first.values.retired != second.values.retired);
    REQUIRE(first.values.ready != first.values.retired && second.values.ready != second.values.retired);
    REQUIRE(pool.reserve(3, 1, 1).error == Error::busy);
    submit_and_claim(pool, second, timeline_base(1));
    REQUIRE(pool.complete_reader(second, GpuResult::completed, second.values) == Error::none);
    REQUIRE(pool.inspect(1)->phase == Phase::output_owned);
    REQUIRE(pool.inspect(0)->phase == Phase::reserved);
    REQUIRE(pool.reserve(3, 1, 1).error == Error::busy);
    REQUIRE(pool.release_output(second, second.values) == Error::none);
    const auto later = reserve(pool, 3);
    REQUIRE(later.slot == second.slot);
    REQUIRE(later.values.ready == second.values.ready + 1 && later.values.retired == second.values.retired + 1);
    REQUIRE(pool.complete_reader(second, GpuResult::completed, second.values) == Error::invalid_frame);
    REQUIRE(pool.release_output(second, second.values) == Error::invalid_frame);
    REQUIRE(pool.inspect(0)->frame == first);
}

void verified_completion_required() {
    Service service(1, 1);
    StereoPool pool(service, start(service), key, 1);
    REQUIRE(pool.register_slot(registration(0)) == Error::none);
    const auto frame = reserve(pool);
    REQUIRE(pool.submit(frame, timeline_base(0)) == Error::none);
    REQUIRE(pool.complete_producer(frame, GpuResult::pending, ready_only(frame)) == Error::pending);
    REQUIRE(pool.claim_reader(frame, ready_only(frame)) == Error::wrong_phase);
    auto other = frame;
    ++other.pose_sequence;
    REQUIRE(pool.complete_producer(other, GpuResult::completed, ready_only(frame)) == Error::invalid_frame);
    REQUIRE(pool.complete_producer(frame, GpuResult::completed, ready_only(frame)) == Error::none);
    REQUIRE(pool.claim_reader(frame, ready_only(frame)) == Error::none);
    REQUIRE(pool.complete_reader(frame, GpuResult::pending, frame.values) == Error::pending);
    REQUIRE(pool.release_output(frame, frame.values) == Error::pending);
    REQUIRE(pool.reserve(2, 1, 1).error == Error::busy);
    REQUIRE(pool.complete_reader(frame, GpuResult::completed, frame.values) == Error::none);
    REQUIRE(pool.release_output(frame, frame.values) == Error::none);
    REQUIRE(pool.reserve(frame.id, 1, 1).error == Error::invalid_frame);
}

void event_mismatch_quarantines() {
    Service service(1, 1);
    StereoPool pool(service, start(service), key, 1);
    REQUIRE(pool.register_slot(registration(0)) == Error::none);
    const auto frame = reserve(pool);
    REQUIRE(pool.submit(frame, timeline_base(0)) == Error::none);
    REQUIRE(pool.complete_producer(frame, GpuResult::completed, timeline_base(0)) == Error::timeline_mismatch);
    REQUIRE(pool.failure() == Failure::bad_event);
    REQUIRE(pool.inspect(0)->quarantined);
    REQUIRE(pool.claim_reader(frame, ready_only(frame)) == Error::quarantined);
    REQUIRE(pool.reserve(2, 1, 1).error == Error::quarantined);
    end(service);
    REQUIRE(service.slot_status(0).value.quarantined);
}

void device_error_and_unknown_remote_access() {
    Service service(1, 1);
    StereoPool pool(service, start(service), key, 1);
    REQUIRE(pool.register_slot(registration(0)) == Error::none);
    const auto frame = reserve(pool);
    submit_and_claim(pool, frame, timeline_base(0));
    REQUIRE(pool.complete_reader(frame, GpuResult::device_removed, frame.values) == Error::device_lost);
    REQUIRE(pool.failure() == Failure::device_removed);
    pool.invalidate(Failure::timeout);
    REQUIRE(pool.failure() == Failure::device_removed);
    end(service);
    REQUIRE(service.slot_status(0).value.quarantined);
    auto next = key;
    ++next.epoch;
    StereoPool next_pool(service, start(service, next), next, 1);
    auto next_registration = registration(0, next);
    next_registration.surface_ids = {3, 4};
    REQUIRE(next_pool.register_slot(next_registration) == Error::none);
    REQUIRE(next_pool.reserve(1, 1, 1).error == Error::busy);
    REQUIRE(next_pool.complete_reader(frame, GpuResult::completed, frame.values) == Error::invalid_frame);
}

void exact_late_retirement_does_not_restore_old_pool() {
    Service service(1, 1);
    StereoPool pool(service, start(service), key, 1);
    REQUIRE(pool.register_slot(registration(0)) == Error::none);
    const auto frame = reserve(pool);
    REQUIRE(pool.submit(frame, timeline_base(0)) == Error::none);
    end(service);
    REQUIRE(service.slot_status(0).value.quarantined);
    REQUIRE(pool.complete_producer(frame, GpuResult::completed, ready_only(frame)) == Error::quarantined);
    REQUIRE(!service.slot_status(0).value.quarantined);
    REQUIRE(pool.inspect(0)->phase == Phase::retired);
    REQUIRE(pool.inspect(0)->quarantined);
    REQUIRE(pool.reserve(2, 1, 1).error == Error::quarantined);
}

void late_output_release_ends_only_its_receipt() {
    Service service(1, 1);
    StereoPool pool(service, start(service), key, 1);
    REQUIRE(pool.register_slot(registration(0)) == Error::none);
    const auto frame = reserve(pool);
    submit_and_claim(pool, frame, timeline_base(0));
    REQUIRE(pool.complete_reader(frame, GpuResult::completed, frame.values) == Error::none);
    pool.invalidate(Failure::peer_lost);
    end(service);
    REQUIRE(service.slot_status(0).value.quarantined);
    REQUIRE(pool.release_output(frame, frame.values) == Error::quarantined);
    REQUIRE(pool.release_output(frame, frame.values) == Error::wrong_phase);
    REQUIRE(!service.slot_status(0).value.quarantined);
}

void harness_wire_values() {
    using namespace steamvr_cloud::metal::harness;
    const Record reg{Operation::register_slot, Frame{key}, geometry};
    auto bytes = encode(reg);
    REQUIRE((std::to_integer<unsigned>(bytes[0]) == 'S'));
    REQUIRE(decode(bytes)->frame == reg.frame);
    REQUIRE(decode(bytes)->geometry == geometry);
    REQUIRE(!decode(std::span<const std::byte>(bytes).first(95)));
    bytes[56] = std::byte{1};
    REQUIRE(!decode(bytes));
    const Timeline values{timeline_base(1).ready + 1, timeline_base(1).retired + 1};
    const Frame frame{key, 4, 80, 6, 1, values};
    bytes = encode({Operation::producer_completed, frame, {}});
    REQUIRE(decode(bytes)->frame == frame);
    bytes[88] = std::byte{0};
    REQUIRE(!decode(bytes));
}

} // namespace

int main() {
    registration_contract();
    independent_slot_timelines();
    verified_completion_required();
    event_mismatch_quarantines();
    device_error_and_unknown_remote_access();
    exact_late_retirement_does_not_restore_old_pool();
    late_output_release_ends_only_its_receipt();
    harness_wire_values();
    std::cout << "8 portable stereo pool scenarios passed\n";
}
