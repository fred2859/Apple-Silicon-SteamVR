#include <steamvr_cloud/metal/stereo_pool.hpp>

#include <utility>

namespace steamvr_cloud::metal {
namespace {

bool scope_matches(const core::Service::RouteGrant& grant, PoolKey key) {
    const auto session = grant.session();
    return session && session->id == key.session && session->epoch == key.epoch;
}

} // namespace

bool Geometry::valid() const noexcept {
    return width != 0 && height != 0 && width <= max_dimension && height <= max_dimension &&
           row_bytes >= width * 4 && row_bytes % 4 == 0 &&
           std::uint64_t{row_bytes} * height <= max_eye_bytes;
}

StereoPool::StereoPool(core::Service& service, core::Service::RouteGrant grant, PoolKey key,
                       std::uint32_t slots)
    : service_(service), grant_(std::move(grant)), key_(key), capacity_(slots),
      valid_(key.session != 0 && key.epoch != 0 && key.revision != 0 && key.device_registry_id != 0 &&
             scope_matches(grant_, key) && slots != 0 && slots <= max_slots && service.slot_status(slots - 1) &&
             service.slot_status(slots).error == core::ServiceError::invalid_slot) {}

Error StereoPool::register_slot(const SlotRegistration& registration) {
    const std::lock_guard lock(mutex_);
    if (!valid_) {
        return Error::invalid_pool;
    }
    check_route();
    if (failure_) {
        return Error::quarantined;
    }
    if (registration.pool != key_ || registration.slot >= capacity_ || !registration.geometry.valid() ||
        registration.surface_ids[0] == 0 || registration.surface_ids[1] == 0 ||
        registration.surface_ids[0] == registration.surface_ids[1] ||
        registration.initial != timeline_base(registration.slot)) {
        return Error::invalid_registration;
    }
    auto& slot = slots_[registration.slot];
    if (slot.registration) {
        return Error::wrong_phase;
    }
    const auto minimum_bytes = std::uint64_t{registration.geometry.row_bytes} * registration.geometry.height;
    std::size_t total = registered_bytes_;
    for (auto bytes : registration.allocation_bytes) {
        if (bytes < minimum_bytes || bytes > max_eye_bytes || bytes > max_pool_bytes - total) {
            return Error::invalid_registration;
        }
        total += bytes;
    }
    for (const auto& existing : slots_) {
        if (!existing.registration) {
            continue;
        }
        for (auto surface : existing.registration->surface_ids) {
            if (surface == registration.surface_ids[0] || surface == registration.surface_ids[1]) {
                return Error::duplicate_surface;
            }
        }
    }
    slot.registration = registration;
    slot.last_completed = registration.initial;
    registered_bytes_ = total;
    ++registered_slots_;
    return Error::none;
}

Reservation StereoPool::reserve(std::uint64_t frame_id, HostNs target_ns, std::uint64_t pose_sequence) {
    const std::lock_guard lock(mutex_);
    if (!valid_) {
        return {Error::invalid_pool};
    }
    check_route();
    if (failure_) {
        return {Error::quarantined};
    }
    if (registered_slots_ != capacity_) {
        return {Error::wrong_phase};
    }
    if (frame_id <= last_frame_id_ || target_ns == 0 || pose_sequence == 0) {
        return {Error::invalid_frame};
    }
    const auto lease = service_.reserve_slot(grant_);
    if (lease.error == core::ServiceError::slots_busy) {
        return {Error::busy};
    }
    if (!lease || !lease.value.slot() || *lease.value.slot() >= capacity_) {
        seal(Failure::service);
        return {Error::service_failure};
    }
    const auto index = static_cast<std::uint32_t>(*lease.value.slot());
    auto& slot = slots_[index];
    if (slot.phase != Phase::available) {
        seal(Failure::service);
        return {Error::service_failure};
    }
    slot.producer = lease.value;
    slot.phase = Phase::reserved;
    const auto base = timeline_base(index);
    if (slot.last_completed.ready - base.ready == timeline_span - 1 ||
        slot.last_completed.retired - base.retired == timeline_span - 1) {
        seal(Failure::bad_event);
        return {Error::timeline_exhausted};
    }
    slot.frame = Frame{key_, frame_id, target_ns, pose_sequence, index,
                       {slot.last_completed.ready + 1, slot.last_completed.retired + 1}};
    last_frame_id_ = frame_id;
    return {Error::none, *slot.frame};
}

Error StereoPool::submit(const Frame& frame, Timeline observed) {
    const std::lock_guard lock(mutex_);
    auto* slot = find(frame);
    check_route();
    if (failure_) {
        return Error::quarantined;
    }
    if (!slot) {
        return Error::invalid_frame;
    }
    if (slot->phase != Phase::reserved) {
        return Error::wrong_phase;
    }
    if (const auto error = check_timeline(observed, slot->last_completed); error != Error::none) {
        return error;
    }
    if (const auto error = service_result(service_.submit_slot(grant_, slot->producer, 1)); error != Error::none) {
        return error;
    }
    slot->phase = Phase::submitted;
    return Error::none;
}

Error StereoPool::complete_producer(const Frame& frame, GpuResult result, Timeline observed) {
    const std::lock_guard lock(mutex_);
    auto* slot = find(frame);
    if (!slot) {
        return Error::invalid_frame;
    }
    if (slot->phase != Phase::submitted) {
        return Error::wrong_phase;
    }
    check_route();
    const Timeline expected{frame.values.ready, slot->last_completed.retired};
    if (const auto error = verify_completion(result, observed, expected); error != Error::none) {
        return error;
    }
    if (failure_) {
        if (service_.discard_producer(slot->producer) != core::ServiceError::none) {
            return Error::service_failure;
        }
        slot->phase = Phase::retired;
        return Error::quarantined;
    }
    if (const auto error = service_result(service_.complete_producer(slot->producer)); error != Error::none) {
        return error;
    }
    slot->phase = Phase::ready;
    return Error::none;
}

Error StereoPool::claim_reader(const Frame& frame, Timeline observed) {
    const std::lock_guard lock(mutex_);
    auto* slot = find(frame);
    check_route();
    if (failure_) {
        return Error::quarantined;
    }
    if (!slot) {
        return Error::invalid_frame;
    }
    if (slot->phase != Phase::ready) {
        return Error::wrong_phase;
    }
    if (const auto error = check_timeline(observed, {frame.values.ready, slot->last_completed.retired});
        error != Error::none) {
        return error;
    }
    const auto lease = service_.claim_read(grant_, slot->producer);
    if (const auto error = service_result(lease.error); error != Error::none) {
        return error;
    }
    slot->reader = lease.value;
    slot->phase = Phase::reading;
    return Error::none;
}

Error StereoPool::complete_reader(const Frame& frame, GpuResult result, Timeline observed) {
    const std::lock_guard lock(mutex_);
    auto* slot = find(frame);
    if (!slot) {
        return Error::invalid_frame;
    }
    if (slot->phase != Phase::reading) {
        return Error::wrong_phase;
    }
    check_route();
    if (const auto error = verify_completion(result, observed, frame.values); error != Error::none) {
        return error;
    }
    if (failure_) {
        if (service_.discard_read(slot->reader) != core::ServiceError::none) {
            return Error::service_failure;
        }
        slot->phase = Phase::retired;
        return Error::quarantined;
    }
    if (const auto error = service_result(service_.complete_read(slot->reader)); error != Error::none) {
        return error;
    }
    slot->phase = Phase::output_owned;
    return Error::none;
}

Error StereoPool::release_output(const Frame& frame, Timeline observed) {
    const std::lock_guard lock(mutex_);
    auto* slot = find(frame);
    if (!slot) {
        return Error::invalid_frame;
    }
    if (slot->phase != Phase::output_owned) {
        return slot->phase == Phase::reading ? Error::pending : Error::wrong_phase;
    }
    check_route();
    if (const auto error = check_timeline(observed, frame.values); error != Error::none) {
        return error;
    }
    if (const auto error = service_result(service_.release_output(slot->reader)); error != Error::none) {
        return error;
    }
    if (failure_) {
        slot->phase = Phase::retired;
        return Error::quarantined;
    }
    slot->last_completed = frame.values;
    slot->phase = Phase::available;
    slot->frame.reset();
    slot->producer = {};
    slot->reader = {};
    return Error::none;
}

void StereoPool::invalidate(Failure cause) {
    const std::lock_guard lock(mutex_);
    seal(cause);
}

std::optional<Failure> StereoPool::failure() const {
    const std::lock_guard lock(mutex_);
    return failure_;
}

std::optional<SlotSnapshot> StereoPool::inspect(std::uint32_t index) const {
    const std::lock_guard lock(mutex_);
    if (!valid_ || index >= capacity_ || !slots_[index].registration) {
        return std::nullopt;
    }
    const auto& slot = slots_[index];
    return SlotSnapshot{slot.phase, failure_.has_value(), slot.frame};
}

StereoPool::Slot* StereoPool::find(const Frame& frame) {
    if (!valid_ || frame.pool != key_ || frame.slot >= capacity_) {
        return nullptr;
    }
    auto& slot = slots_[frame.slot];
    return slot.frame == frame ? &slot : nullptr;
}

Error StereoPool::verify_completion(GpuResult result, Timeline observed, Timeline expected) {
    switch (result) {
    case GpuResult::pending:
        return Error::pending;
    case GpuResult::completed:
        return check_timeline(observed, expected);
    case GpuResult::device_removed:
        seal(Failure::device_removed);
        return Error::device_lost;
    case GpuResult::failed:
        break;
    }
    seal(Failure::gpu_error);
    return Error::gpu_failure;
}

Error StereoPool::service_result(core::ServiceError error) {
    if (error == core::ServiceError::none) {
        return Error::none;
    }
    seal(Failure::service);
    return Error::service_failure;
}

Error StereoPool::check_timeline(Timeline observed, Timeline expected) {
    if (observed == expected) {
        return Error::none;
    }
    seal(Failure::bad_event);
    return Error::timeline_mismatch;
}

void StereoPool::check_route() {
    if (valid_ && !failure_ && !service_.route_grant(key_.epoch)) {
        seal(Failure::route_revoked);
    }
}

void StereoPool::seal(Failure cause) {
    if (!failure_) {
        failure_ = cause;
    }
}

} // namespace steamvr_cloud::metal
