#include "harness_wire.hpp"

namespace steamvr_cloud::metal::harness {
namespace {

constexpr std::uint32_t magic = 0x484d5653;
constexpr std::uint16_t version = 1;

template <typename Value>
void write(Bytes& output, std::size_t offset, Value value) noexcept {
    for (std::size_t i = 0; i < sizeof(Value); ++i) {
        output[offset + i] = static_cast<std::byte>((value >> (i * 8)) & 0xff);
    }
}

template <typename Value>
Value read(std::span<const std::byte> input, std::size_t offset) noexcept {
    std::uint64_t value = 0;
    for (std::size_t i = 0; i < sizeof(Value); ++i) {
        value |= std::to_integer<std::uint64_t>(input[offset + i]) << (i * 8);
    }
    return static_cast<Value>(value);
}

} // namespace

Bytes encode(const Record& record) noexcept {
    Bytes output{};
    write(output, 0, magic);
    write(output, 4, version);
    write(output, 6, static_cast<std::uint16_t>(record.operation));
    write(output, 8, record.frame.pool.session);
    write(output, 16, record.frame.pool.epoch);
    write(output, 24, record.frame.pool.revision);
    write(output, 32, record.frame.pool.device_registry_id);
    write(output, 40, record.frame.slot);
    write(output, 44, record.geometry.width);
    write(output, 48, record.geometry.height);
    write(output, 52, record.geometry.row_bytes);
    write(output, 56, record.frame.id);
    write(output, 64, record.frame.target_ns);
    write(output, 72, record.frame.pose_sequence);
    write(output, 80, record.frame.values.ready);
    write(output, 88, record.frame.values.retired);
    return output;
}

std::optional<Record> decode(std::span<const std::byte> input) noexcept {
    if (input.size() != Bytes{}.size() || read<std::uint32_t>(input, 0) != magic ||
        read<std::uint16_t>(input, 4) != version) {
        return std::nullopt;
    }
    const auto operation = read<std::uint16_t>(input, 6);
    if (operation < static_cast<std::uint16_t>(Operation::register_slot) ||
        operation > static_cast<std::uint16_t>(Operation::producer_device_removed)) {
        return std::nullopt;
    }
    Record record{static_cast<Operation>(operation),
                  {{read<std::uint64_t>(input, 8), read<std::uint64_t>(input, 16),
                    read<std::uint64_t>(input, 24), read<std::uint64_t>(input, 32)},
                   read<std::uint64_t>(input, 56), read<std::uint64_t>(input, 64),
                   read<std::uint64_t>(input, 72), read<std::uint32_t>(input, 40),
                   {read<std::uint64_t>(input, 80), read<std::uint64_t>(input, 88)}},
                  {read<std::uint32_t>(input, 44), read<std::uint32_t>(input, 48),
                   read<std::uint32_t>(input, 52)}};
    const auto& frame = record.frame;
    if (frame.pool.session == 0 || frame.pool.epoch == 0 || frame.pool.revision == 0 ||
        frame.pool.device_registry_id == 0 || frame.slot >= max_slots) {
        return std::nullopt;
    }
    if (record.operation == Operation::register_slot) {
        if (!record.geometry.valid() || frame.id != 0 || frame.target_ns != 0 || frame.pose_sequence != 0 ||
            frame.values != Timeline{}) {
            return std::nullopt;
        }
    } else if (record.geometry != Geometry{} || frame.id == 0 || frame.target_ns == 0 || frame.pose_sequence == 0) {
        return std::nullopt;
    } else {
        const auto base = timeline_base(frame.slot);
        const auto ready = frame.values.ready - base.ready;
        const auto retired = frame.values.retired - base.retired;
        if (ready == 0 || ready >= timeline_span || ready != retired) {
            return std::nullopt;
        }
    }
    return record;
}

} // namespace steamvr_cloud::metal::harness
