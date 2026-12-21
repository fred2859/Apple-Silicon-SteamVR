#include <steamvr_cloud/core/service.hpp>

#include <algorithm>
#include <limits>
#include <stdexcept>
#include <utility>

namespace steamvr_cloud::core {
namespace {

bool supported_route(Route route) {
    switch (route) {
    case Route::index_native:
    case Route::pico_physical:
    case Route::index_pico_external:
        return true;
    }
    return false;
}

} // namespace

Service::Service(std::size_t pose_capacity, std::size_t stereo_slots)
    : queue_(pose_capacity), slots_(stereo_slots) {
    if (pose_capacity == 0 || stereo_slots == 0) {
        throw std::invalid_argument("pose capacity and stereo slot count must be positive");
    }
}

ServicePhase Service::phase() const {
    const std::lock_guard guard(lock_);
    return phase_;
}

ServiceError Service::start(Session session) {
    const std::lock_guard guard(lock_);
    if (phase_ != ServicePhase::stopped) {
        return ServiceError::wrong_phase;
    }
    if (session.id == 0 || session.epoch == 0 || !supported_route(session.route)) {
        return ServiceError::invalid_session;
    }
    if (session.epoch <= latest_epoch_) {
        return ServiceError::stale_epoch;
    }
    active_ = std::make_shared<const Session>(session);
    latest_epoch_ = session.epoch;
    last_sequence_ = 0;
    submission_sequence_ = 0;
    phase_ = ServicePhase::starting;
    return ServiceError::none;
}

bool Service::matches_epoch(Epoch epoch) const noexcept {
    return active_ && active_->epoch == epoch;
}

bool Service::matches_grant(const RouteGrant& grant) const noexcept {
    return active_ && active_ == grant.session_;
}

ServiceError Service::transition(Epoch epoch, ServicePhase from, ServicePhase to) {
    const std::lock_guard guard(lock_);
    if (!matches_epoch(epoch)) {
        return ServiceError::stale_epoch;
    }
    if (phase_ != from) {
        return ServiceError::wrong_phase;
    }
    phase_ = to;
    return ServiceError::none;
}

ServiceError Service::begin_negotiation(Epoch epoch) {
    return transition(epoch, ServicePhase::starting, ServicePhase::negotiating);
}

ServiceError Service::mark_devices_ready(Epoch epoch, std::span<const DeviceId> devices) {
    const std::lock_guard guard(lock_);
    if (!matches_epoch(epoch)) {
        return ServiceError::stale_epoch;
    }
    if (phase_ != ServicePhase::negotiating) {
        return ServiceError::wrong_phase;
    }
    if (devices.empty() || devices.size() > max_devices) {
        return ServiceError::invalid_devices;
    }
    std::vector<DeviceId> snapshot;
    snapshot.reserve(devices.size());
    for (DeviceId id : devices) {
        if (std::ranges::find(snapshot, id) != snapshot.end()) {
            return ServiceError::invalid_devices;
        }
        snapshot.push_back(id);
    }
    devices_ = std::move(snapshot);
    phase_ = ServicePhase::devices_ready;
    return ServiceError::none;
}

ServiceResult<std::vector<Service::DeviceId>> Service::discover_devices(Epoch epoch) const {
    const std::lock_guard guard(lock_);
    if (!matches_epoch(epoch)) {
        return {ServiceError::stale_epoch};
    }
    if (phase_ != ServicePhase::devices_ready && phase_ != ServicePhase::display_ready &&
        phase_ != ServicePhase::running) {
        return {ServiceError::wrong_phase};
    }
    return {ServiceError::none, devices_};
}

ServiceError Service::mark_display_ready(Epoch epoch) {
    return transition(epoch, ServicePhase::devices_ready, ServicePhase::display_ready);
}

ServiceError Service::run(Epoch epoch) {
    return transition(epoch, ServicePhase::display_ready, ServicePhase::running);
}

ServiceResult<Service::RouteGrant> Service::route_grant(Epoch epoch) const {
    const std::lock_guard guard(lock_);
    if (!matches_epoch(epoch)) {
        return {ServiceError::stale_epoch};
    }
    if (phase_ != ServicePhase::running) {
        return {ServiceError::wrong_phase};
    }
    return {ServiceError::none, RouteGrant(active_)};
}

ServiceError Service::begin_drain(Epoch epoch) {
    const std::lock_guard guard(lock_);
    if (!matches_epoch(epoch)) {
        return ServiceError::stale_epoch;
    }
    if (phase_ == ServicePhase::draining) {
        return ServiceError::wrong_phase;
    }
    phase_ = ServicePhase::draining;
    return ServiceError::none;
}

ServiceError Service::finish_drain(Epoch epoch) {
    const std::lock_guard guard(lock_);
    if (!matches_epoch(epoch)) {
        return ServiceError::stale_epoch;
    }
    if (phase_ != ServicePhase::draining) {
        return ServiceError::wrong_phase;
    }
    for (auto& slot : slots_) {
        if (slot.phase != SlotPhase::free) {
            slot.phase = SlotPhase::retired;
        }
    }
    head_ = count_ = 0;
    devices_.clear();
    active_.reset();
    phase_ = ServicePhase::stopped;
    return ServiceError::none;
}

ServiceError Service::enqueue_pose(const RouteGrant& grant, std::span<const std::byte> bytes) {
    const std::lock_guard guard(lock_);
    if (!matches_grant(grant)) {
        return ServiceError::invalid_grant;
    }
    if (phase_ != ServicePhase::running) {
        return ServiceError::wrong_phase;
    }
    if (bytes.size() != pose_message_size) {
        return ServiceError::malformed_pose;
    }
    PoseBytes snapshot;
    std::ranges::copy(bytes, snapshot.begin());
    const auto decoded = decode_pose(snapshot);
    if (!decoded) {
        return ServiceError::malformed_pose;
    }
    const auto& header = decoded.message.header;
    if (header.session_id != active_->id || header.epoch != active_->epoch) {
        return ServiceError::pose_identity_mismatch;
    }
    if (header.sequence <= last_sequence_) {
        return ServiceError::non_increasing_sequence;
    }
    if (count_ == queue_.size()) {
        return ServiceError::queue_full;
    }
    queue_[(head_ + count_) % queue_.size()] = snapshot;
    ++count_;
    last_sequence_ = header.sequence;
    return ServiceError::none;
}

ServiceResult<PoseBytes> Service::dequeue_pose(const RouteGrant& grant) {
    const std::lock_guard guard(lock_);
    if (!matches_grant(grant)) {
        return {ServiceError::invalid_grant};
    }
    if (phase_ != ServicePhase::running && phase_ != ServicePhase::draining) {
        return {ServiceError::wrong_phase};
    }
    if (count_ == 0) {
        return {ServiceError::queue_empty};
    }
    const auto snapshot = queue_[head_];
    head_ = (head_ + 1) % queue_.size();
    --count_;
    return {ServiceError::none, snapshot};
}

bool Service::Slot::has_live_access() const {
    return producer_pending || std::ranges::any_of(readers, [](ReaderPhase reader) {
        return reader == ReaderPhase::reading || reader == ReaderPhase::output_owned;
    });
}

void Service::Slot::update_read_phase() {
    if (phase != SlotPhase::reading && phase != SlotPhase::output_owned) {
        return;
    }
    if (claimed == reader_limit && std::ranges::find(readers, ReaderPhase::reading) == readers.end()) {
        phase = has_live_access() ? SlotPhase::output_owned : SlotPhase::retired;
    }
}

Service::Slot* Service::find_slot(const std::shared_ptr<const SlotKey>& key) {
    if (!key || key->slot >= slots_.size() || slots_[key->slot].key != key) {
        return nullptr;
    }
    return &slots_[key->slot];
}

ServiceResult<Service::ProducerLease> Service::reserve_slot(const RouteGrant& grant) {
    const std::lock_guard guard(lock_);
    if (!matches_grant(grant)) {
        return {ServiceError::invalid_grant};
    }
    if (phase_ != ServicePhase::running) {
        return {ServiceError::wrong_phase};
    }
    for (std::size_t index = 0; index < slots_.size(); ++index) {
        auto& slot = slots_[index];
        if (slot.phase == SlotPhase::free ||
            (slot.phase == SlotPhase::retired && !slot.has_live_access())) {
            const auto key = std::make_shared<const SlotKey>(SlotKey{index});
            slot = {};
            slot.key = key;
            slot.producer_pending = true;
            slot.phase = SlotPhase::producer_writing;
            return {ServiceError::none, ProducerLease(key)};
        }
    }
    return {ServiceError::slots_busy};
}

ServiceError Service::submit_slot(const RouteGrant& grant, const ProducerLease& lease,
                                  std::size_t reader_count) {
    const std::lock_guard guard(lock_);
    if (!matches_grant(grant)) {
        return ServiceError::invalid_grant;
    }
    if (phase_ != ServicePhase::running) {
        return ServiceError::wrong_phase;
    }
    if (reader_count == 0 || reader_count > max_readers_per_slot) {
        return ServiceError::invalid_reader_count;
    }
    auto* slot = find_slot(lease.key_);
    if (!slot || slot->phase != SlotPhase::producer_writing) {
        return ServiceError::invalid_lease;
    }
    if (submission_sequence_ == std::numeric_limits<std::uint64_t>::max()) {
        return ServiceError::submission_sequence_exhausted;
    }
    slot->submission_sequence = ++submission_sequence_;
    slot->reader_limit = reader_count;
    slot->phase = SlotPhase::submitted;
    return ServiceError::none;
}

ServiceError Service::supersede_unclaimed_slot(const RouteGrant& grant, const ProducerLease& older,
                                               const ProducerLease& replacement) {
    const std::lock_guard guard(lock_);
    if (!matches_grant(grant)) {
        return ServiceError::invalid_grant;
    }
    if (phase_ != ServicePhase::running) {
        return ServiceError::wrong_phase;
    }
    auto* previous = find_slot(older.key_);
    const auto* latest = find_slot(replacement.key_);
    if (!previous || previous->phase != SlotPhase::submitted ||
        !latest || latest->phase != SlotPhase::submitted ||
        latest->submission_sequence != submission_sequence_ ||
        previous->submission_sequence >= latest->submission_sequence) {
        return ServiceError::invalid_lease;
    }
    previous->phase = SlotPhase::retired;
    return ServiceError::none;
}

ServiceError Service::complete_producer(const ProducerLease& lease) {
    const std::lock_guard guard(lock_);
    auto* slot = find_slot(lease.key_);
    if (!slot || slot->submission_sequence == 0 || !slot->producer_pending) {
        return ServiceError::invalid_lease;
    }
    slot->producer_pending = false;
    return ServiceError::none;
}

ServiceError Service::discard_producer(const ProducerLease& lease) {
    const std::lock_guard guard(lock_);
    auto* slot = find_slot(lease.key_);
    if (!slot || !slot->producer_pending) {
        return ServiceError::invalid_lease;
    }
    slot->producer_pending = false;
    slot->phase = SlotPhase::retired;
    return ServiceError::none;
}

ServiceResult<Service::ReaderLease> Service::claim_read(const RouteGrant& grant,
                                                        const ProducerLease& producer) {
    const std::lock_guard guard(lock_);
    if (!matches_grant(grant)) {
        return {ServiceError::invalid_grant};
    }
    if (phase_ != ServicePhase::running) {
        return {ServiceError::wrong_phase};
    }
    auto* slot = find_slot(producer.key_);
    if (!slot || (slot->phase != SlotPhase::submitted && slot->phase != SlotPhase::reading) ||
        slot->producer_pending || slot->claimed == slot->reader_limit) {
        return {ServiceError::invalid_lease};
    }
    const auto reader = slot->claimed++;
    slot->readers[reader] = ReaderPhase::reading;
    slot->phase = SlotPhase::reading;
    return {ServiceError::none, ReaderLease(slot->key, reader)};
}

ServiceError Service::finish_read(const ReaderLease& lease, ReaderPhase next) {
    const std::lock_guard guard(lock_);
    auto* slot = find_slot(lease.key_);
    if (!slot || slot->readers[lease.reader_] != ReaderPhase::reading) {
        return ServiceError::invalid_lease;
    }
    slot->readers[lease.reader_] = next;
    slot->update_read_phase();
    return ServiceError::none;
}

ServiceError Service::complete_read(const ReaderLease& lease) {
    return finish_read(lease, ReaderPhase::output_owned);
}

ServiceError Service::discard_read(const ReaderLease& lease) {
    return finish_read(lease, ReaderPhase::finished);
}

ServiceError Service::release_output(const ReaderLease& lease) {
    const std::lock_guard guard(lock_);
    auto* slot = find_slot(lease.key_);
    if (!slot || slot->readers[lease.reader_] != ReaderPhase::output_owned) {
        return ServiceError::invalid_lease;
    }
    slot->readers[lease.reader_] = ReaderPhase::finished;
    slot->update_read_phase();
    return ServiceError::none;
}

ServiceResult<SlotStatus> Service::slot_status(std::size_t slot) const {
    const std::lock_guard guard(lock_);
    if (slot >= slots_.size()) {
        return {ServiceError::invalid_slot};
    }
    const auto& state = slots_[slot];
    return {ServiceError::none, {state.phase, state.phase == SlotPhase::retired && state.has_live_access()}};
}

} // namespace steamvr_cloud::core
