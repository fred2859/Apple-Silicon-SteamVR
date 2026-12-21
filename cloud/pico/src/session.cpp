#include "steamvr_cloud/pico/session.hpp"

#include <algorithm>
#include <deque>
#include <mutex>
#include <utility>

namespace steamvr_cloud::pico {
namespace {

constexpr std::size_t index_of(Channel channel) noexcept {
    return static_cast<std::size_t>(channel);
}

bool valid_unit(SizeUnit unit) noexcept {
    return unit == SizeUnit::per_eye || unit == SizeUnit::packed;
}

bool valid_size(const Size& size, SizeUnit unit) noexcept {
    return size.width != 0 && size.height != 0 && size.unit == unit;
}

bool equivalent_rate(Rate left, Rate right) noexcept {
    return std::uint64_t{left.numerator} * right.denominator ==
           std::uint64_t{right.numerator} * left.denominator;
}

bool valid_offer(Route route, const SyntheticOffer& offer) noexcept {
    if (!valid_unit(offer.encode_unit) || !valid_unit(offer.decode_unit) ||
        offer.compatible_pairs.empty() || offer.compatible_pairs.size() > max_capability_choices ||
        offer.effective_rates.empty() || offer.effective_rates.size() > max_capability_choices) {
        return false;
    }
    for (const auto& pair : offer.compatible_pairs) {
        if (!valid_size(pair.encode, offer.encode_unit) || !valid_size(pair.decode, offer.decode_unit)) {
            return false;
        }
    }
    if (!std::ranges::all_of(offer.effective_rates, &Rate::valid)) {
        return false;
    }

    std::size_t reserved = 0;
    for (const auto& limits : offer.channels) {
        if (limits.packets == 0 && limits.packet_bytes == 0 && limits.queued_bytes == 0) {
            continue;
        }
        if (limits.packets == 0 || limits.packets > max_channel_packets ||
            limits.packet_bytes == 0 || limits.packet_bytes > max_packet_bytes ||
            limits.queued_bytes < limits.packet_bytes || limits.queued_bytes > max_channel_bytes ||
            limits.queued_bytes > max_session_bytes - reserved) {
            return false;
        }
        reserved += limits.queued_bytes;
    }

    if (offer.channels[index_of(Channel::video_to_endpoint)].packets == 0) {
        return false;
    }
    if (route == Route::pico_physical) {
        return offer.channels[index_of(Channel::tracking_to_host)].packets != 0;
    }
    return offer.channels[index_of(Channel::tracking_to_endpoint)].packets != 0 &&
           offer.channels[index_of(Channel::decoded_to_host)].packets != 0;
}

bool supported_settings(const SyntheticOffer& offer, const EffectiveSettings& effective) noexcept {
    return effective.visual_rate.valid() &&
           std::ranges::find(offer.compatible_pairs, effective.pair) != offer.compatible_pairs.end() &&
           std::ranges::any_of(offer.effective_rates, [&](Rate rate) {
               return equivalent_rate(rate, effective.visual_rate);
           });
}

struct Packet {
    PacketMetadata metadata;
    std::vector<std::byte> bytes;
};

struct InFlight {
    std::uint64_t sequence;
    std::size_t bytes;
};

struct Queue {
    ChannelLimits limits;
    std::deque<Packet> pending;
    std::optional<InFlight> in_flight;
    std::uint64_t last_sequence{};
    std::size_t reserved_bytes{};
};

struct Active {
    Active(Binding scope, std::string_view id) : binding(scope), fixture_id(id) {}

    Binding binding;
    std::string fixture_id;
    Phase phase{Phase::discovered};
    std::optional<EffectiveSettings> effective;
    std::array<Queue, channel_count> queues;
};

} // namespace

struct Ticket::ReceiptScope {};

struct ExternalSession::State {
    mutable std::mutex mutex;
    const std::shared_ptr<Ticket::ReceiptScope> receipt_scope = std::make_shared<Ticket::ReceiptScope>();
    Epoch last_epoch{};
    std::optional<Active> active;

    [[nodiscard]] Status transition(Binding binding) {
        if (!is_external(binding.route)) {
            return Status::unsupported_route;
        }
        if (binding.session == 0 || binding.epoch == 0) {
            return Status::invalid_binding;
        }
        if (binding.epoch <= last_epoch) {
            return Status::stale_scope;
        }
        active.reset();
        last_epoch = binding.epoch;
        return Status::ok;
    }

    [[nodiscard]] Status check_scope(Binding binding) const noexcept {
        if (active) {
            return active->binding == binding ? Status::ok : Status::stale_scope;
        }
        return binding.epoch <= last_epoch ? Status::stale_scope : Status::no_session;
    }

    [[nodiscard]] Status check_phase(Binding binding, Phase phase) const noexcept {
        const auto scope = check_scope(binding);
        if (scope != Status::ok) {
            return scope;
        }
        return active->phase == phase ? Status::ok : Status::wrong_phase;
    }

    [[nodiscard]] Queue* queue(Channel channel) noexcept {
        if (index_of(channel) >= channel_count) {
            return nullptr;
        }
        auto& selected = active->queues[index_of(channel)];
        return selected.limits.packets == 0 ? nullptr : &selected;
    }
};

ExternalSession::ExternalSession() : state_(std::make_unique<State>()) {}
ExternalSession::~ExternalSession() = default;

LiveResult ExternalSession::discover_live(Binding binding, Build build) {
    const std::lock_guard lock(state_->mutex);
    const auto status = state_->transition(binding);
    if (status != Status::ok) {
        return {status, 0};
    }
    const auto review = review_live(binding.route, build);
    switch (review.status) {
    case ReviewStatus::unsupported_route:
        return {Status::unsupported_route, review.missing};
    case ReviewStatus::unsupported_build:
        return {Status::unsupported_build, review.missing};
    case ReviewStatus::missing_evidence:
        return {Status::missing_evidence, review.missing};
    case ReviewStatus::evidence_reviewed:
        return {Status::live_adapter_missing, 0};
    }
    return {Status::missing_evidence, all_prerequisites};
}

Status ExternalSession::discover_synthetic(Binding binding, std::string_view fixture_id) {
    const std::lock_guard lock(state_->mutex);
    const auto status = state_->transition(binding);
    if (status != Status::ok) {
        return status;
    }
    constexpr std::string_view prefix = "synthetic:";
    if (!fixture_id.starts_with(prefix) || fixture_id.size() == prefix.size() ||
        fixture_id.size() > max_endpoint_id_bytes ||
        !std::ranges::all_of(fixture_id, [](char value) { return value > ' ' && value <= '~'; })) {
        return Status::invalid_fixture_id;
    }
    state_->active.emplace(binding, fixture_id);
    return Status::ok;
}

Status ExternalSession::pair_synthetic(Binding binding) {
    const std::lock_guard lock(state_->mutex);
    const auto status = state_->check_phase(binding, Phase::discovered);
    if (status == Status::ok) {
        state_->active->phase = Phase::paired;
    }
    return status;
}

Status ExternalSession::negotiate_synthetic(Binding binding, const SyntheticOffer& offer,
                                             EffectiveSettings effective) {
    const std::lock_guard lock(state_->mutex);
    const auto status = state_->check_phase(binding, Phase::paired);
    if (status != Status::ok) {
        return status;
    }
    if (!valid_offer(binding.route, offer)) {
        return Status::invalid_capabilities;
    }
    if (!supported_settings(offer, effective)) {
        return Status::unsupported_effective_settings;
    }
    auto& active = *state_->active;
    for (std::size_t i = 0; i < active.queues.size(); ++i) {
        active.queues[i].limits = offer.channels[i];
    }
    active.effective = effective;
    active.phase = Phase::negotiated;
    return Status::ok;
}

Status ExternalSession::start_synthetic(Binding binding) {
    const std::lock_guard lock(state_->mutex);
    const auto status = state_->check_phase(binding, Phase::negotiated);
    if (status == Status::ok) {
        state_->active->phase = Phase::streaming;
    }
    return status;
}

Status ExternalSession::begin_drain(Binding binding) {
    const std::lock_guard lock(state_->mutex);
    const auto status = state_->check_phase(binding, Phase::streaming);
    if (status != Status::ok) {
        return status;
    }
    auto& active = *state_->active;
    active.phase = Phase::draining;
    active.effective.reset();
    for (auto& queue : active.queues) {
        queue.pending.clear();
        queue.reserved_bytes = queue.in_flight ? queue.in_flight->bytes : 0;
    }
    return Status::ok;
}

Status ExternalSession::finish_drain(Binding binding) {
    const std::lock_guard lock(state_->mutex);
    const auto status = state_->check_phase(binding, Phase::draining);
    if (status != Status::ok) {
        return status;
    }
    if (std::ranges::any_of(state_->active->queues, [](const Queue& queue) {
            return queue.in_flight.has_value();
        })) {
        return Status::in_flight;
    }
    state_->active.reset();
    return Status::ok;
}

Status ExternalSession::revoke(Binding binding) {
    const std::lock_guard lock(state_->mutex);
    const auto status = state_->check_scope(binding);
    if (status == Status::ok) {
        state_->active.reset();
    }
    return status;
}

Status ExternalSession::enqueue(Binding binding, Channel channel, PacketMetadata metadata,
                               std::span<const std::byte> bytes) {
    const std::lock_guard lock(state_->mutex);
    const auto status = state_->check_phase(binding, Phase::streaming);
    if (status != Status::ok) {
        return status;
    }
    auto* queue = state_->queue(channel);
    if (!queue) {
        return Status::channel_unavailable;
    }
    if (bytes.empty() || bytes.size() > queue->limits.packet_bytes) {
        return Status::invalid_packet;
    }
    if (metadata.sequence <= queue->last_sequence) {
        return Status::stale_sequence;
    }
    const auto outstanding = queue->pending.size() + (queue->in_flight ? 1 : 0);
    if (outstanding >= queue->limits.packets ||
        bytes.size() > queue->limits.queued_bytes - queue->reserved_bytes) {
        return Status::backpressure;
    }
    queue->pending.push_back({metadata, {bytes.begin(), bytes.end()}});
    queue->last_sequence = metadata.sequence;
    queue->reserved_bytes += bytes.size();
    return Status::ok;
}

AcquireResult ExternalSession::acquire(Binding binding, Channel channel) {
    const std::lock_guard lock(state_->mutex);
    const auto status = state_->check_phase(binding, Phase::streaming);
    if (status != Status::ok) {
        return {status, std::nullopt};
    }
    auto* queue = state_->queue(channel);
    if (!queue) {
        return {Status::channel_unavailable, std::nullopt};
    }
    if (queue->in_flight) {
        return {Status::in_flight, std::nullopt};
    }
    if (queue->pending.empty()) {
        return {Status::empty, std::nullopt};
    }
    auto& front = queue->pending.front();
    const Ticket ticket{state_->receipt_scope, binding, channel, front.metadata.sequence};
    queue->in_flight = InFlight{ticket.sequence(), front.bytes.size()};
    Handoff handoff{ticket, front.metadata, std::move(front.bytes)};
    queue->pending.pop_front();
    return {Status::ok, std::move(handoff)};
}

Status ExternalSession::complete(Ticket ticket) {
    const std::lock_guard lock(state_->mutex);
    if (ticket.scope_.lock() != state_->receipt_scope) {
        return Status::invalid_ticket;
    }
    const auto status = state_->check_scope(ticket.binding());
    if (status != Status::ok) {
        return status;
    }
    auto* queue = state_->queue(ticket.channel());
    if (!queue) {
        return Status::channel_unavailable;
    }
    if (!queue->in_flight || queue->in_flight->sequence != ticket.sequence()) {
        return Status::invalid_ticket;
    }
    queue->reserved_bytes -= queue->in_flight->bytes;
    queue->in_flight.reset();
    return Status::ok;
}

std::optional<SyntheticSnapshot> ExternalSession::synthetic_snapshot() const {
    const std::lock_guard lock(state_->mutex);
    if (!state_->active) {
        return std::nullopt;
    }
    const auto& active = *state_->active;
    SyntheticSnapshot snapshot{active.binding, active.fixture_id, active.phase, active.effective, {}};
    for (std::size_t i = 0; i < active.queues.size(); ++i) {
        const auto& queue = active.queues[i];
        snapshot.channels[i] = {queue.limits, queue.pending.size(), queue.in_flight.has_value(),
                                queue.reserved_bytes};
    }
    return snapshot;
}

} // namespace steamvr_cloud::pico
