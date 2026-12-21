#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "steamvr_cloud/pico/inventory.hpp"

namespace steamvr_cloud::pico {

// Issued by the existing route and settings authorities.
struct Binding {
    Route route{};
    SessionId session{};
    Epoch epoch{};
    Revision revision{};

    bool operator==(const Binding&) const = default;
};

enum class SizeUnit : std::uint8_t { per_eye = 1, packed = 2 };

struct Size {
    std::uint32_t width{};
    std::uint32_t height{};
    SizeUnit unit{};

    bool operator==(const Size&) const = default;
};

struct StreamPair {
    Size encode;
    Size decode;

    bool operator==(const StreamPair&) const = default;
};

struct EffectiveSettings {
    StreamPair pair;
    Rate visual_rate;
};

enum class Channel : std::uint8_t {
    control_to_endpoint,
    control_to_host,
    clock_to_endpoint,
    clock_to_host,
    tracking_to_endpoint,
    tracking_to_host,
    video_to_endpoint,
    decoded_to_host,
    audio_to_endpoint,
    microphone_to_host,
    haptics_to_endpoint,
    haptics_to_host,
    presentation_to_host,
    count,
};

inline constexpr auto channel_count = static_cast<std::size_t>(Channel::count);

struct ChannelLimits {
    // All zero disables this channel. In-flight work counts against both quotas.
    std::size_t packets{};
    std::size_t packet_bytes{};
    std::size_t queued_bytes{};
};

inline constexpr std::size_t max_endpoint_id_bytes = 128;
inline constexpr std::size_t max_capability_choices = 64;
inline constexpr std::size_t max_channel_packets = 256;
inline constexpr std::size_t max_packet_bytes = 16 * 1024 * 1024;
inline constexpr std::size_t max_channel_bytes = 64 * 1024 * 1024;
inline constexpr std::size_t max_session_bytes = 128 * 1024 * 1024;

struct SyntheticOffer {
    SizeUnit encode_unit;
    SizeUnit decode_unit;
    std::span<const StreamPair> compatible_pairs;
    std::span<const Rate> effective_rates;
    std::array<ChannelLimits, channel_count> channels;
};

enum class Phase : std::uint8_t { discovered, paired, negotiated, streaming, draining };

enum class Status : std::uint8_t {
    ok,
    unsupported_route,
    invalid_binding,
    stale_scope,
    no_session,
    wrong_phase,
    invalid_fixture_id,
    unsupported_build,
    missing_evidence,
    live_adapter_missing,
    invalid_capabilities,
    unsupported_effective_settings,
    channel_unavailable,
    invalid_packet,
    stale_sequence,
    backpressure,
    empty,
    in_flight,
    invalid_ticket,
};

struct LiveResult {
    Status status;
    PrerequisiteMask missing;
};

struct PacketMetadata {
    std::uint64_t sequence;
    std::optional<HostNs> sample_ns;
    std::optional<HostNs> target_ns;
};

class Ticket {
public:
    [[nodiscard]] Binding binding() const noexcept { return binding_; }
    [[nodiscard]] Channel channel() const noexcept { return channel_; }
    [[nodiscard]] std::uint64_t sequence() const noexcept { return sequence_; }

private:
    struct ReceiptScope;
    friend class ExternalSession;

    Ticket(const std::shared_ptr<ReceiptScope>& scope, Binding binding, Channel channel,
           std::uint64_t sequence) noexcept
        : scope_(scope), binding_(binding), channel_(channel), sequence_(sequence) {}

    std::weak_ptr<ReceiptScope> scope_;
    Binding binding_;
    Channel channel_;
    std::uint64_t sequence_;
};

struct Handoff {
    Ticket ticket;
    PacketMetadata metadata;
    std::vector<std::byte> bytes;
};

struct AcquireResult {
    Status status;
    std::optional<Handoff> handoff;
};

struct ChannelState {
    ChannelLimits limits;
    std::size_t queued{};
    bool in_flight{};
    std::size_t reserved_bytes{};
};

struct SyntheticSnapshot {
    Binding binding;
    std::string fixture_id;
    Phase phase;
    std::optional<EffectiveSettings> effective;
    std::array<ChannelState, channel_count> channels;
};

// One instance belongs to the existing route owner. Transitions and transport
// accounting are serialized. Acquired bytes are handed to the caller outside
// the lock and carry no authority beyond their binding.
class ExternalSession {
public:
    ExternalSession();
    ~ExternalSession();

    ExternalSession(const ExternalSession&) = delete;
    ExternalSession& operator=(const ExternalSession&) = delete;

    [[nodiscard]] LiveResult discover_live(Binding binding, Build build);
    [[nodiscard]] Status discover_synthetic(Binding binding, std::string_view fixture_id);
    [[nodiscard]] Status pair_synthetic(Binding binding);
    [[nodiscard]] Status negotiate_synthetic(Binding binding, const SyntheticOffer& offer,
                                             EffectiveSettings effective);
    [[nodiscard]] Status start_synthetic(Binding binding);
    [[nodiscard]] Status begin_drain(Binding binding);
    [[nodiscard]] Status finish_drain(Binding binding);
    [[nodiscard]] Status revoke(Binding binding);

    [[nodiscard]] Status enqueue(Binding binding, Channel channel, PacketMetadata metadata,
                                 std::span<const std::byte> bytes);
    [[nodiscard]] AcquireResult acquire(Binding binding, Channel channel);
    [[nodiscard]] Status complete(Ticket ticket);
    [[nodiscard]] std::optional<SyntheticSnapshot> synthetic_snapshot() const;

private:
    struct State;
    std::unique_ptr<State> state_;
};

} // namespace steamvr_cloud::pico
