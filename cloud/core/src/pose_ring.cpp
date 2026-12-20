#include <steamvr_cloud/core/pose_ring.hpp>

#include <limits>

namespace steamvr_cloud::core {

PoseRingWriter::PoseRingWriter(std::span<PoseBytes> slots, PoseRingCursor& producer,
                               const PoseRingCursor& consumer) noexcept
    : slots_(slots), producer_(producer), consumer_(consumer) {}

PoseRingStatus PoseRingWriter::push(const PoseBytes& bytes) noexcept {
    if (slots_.empty() || &producer_ == &consumer_) {
        return PoseRingStatus::invalid_layout;
    }
    const auto written = producer_.published.load(std::memory_order_relaxed);
    const auto consumed = consumer_.published.load(std::memory_order_acquire);
    if (consumed < last_consumer_ || consumed > written || written - consumed > slots_.size()) {
        return PoseRingStatus::invalid_cursor;
    }
    last_consumer_ = consumed;
    if (written == std::numeric_limits<std::uint64_t>::max()) {
        return PoseRingStatus::sequence_exhausted;
    }
    if (written - consumed == slots_.size()) {
        return PoseRingStatus::full;
    }
    slots_[written % slots_.size()] = bytes;
    producer_.published.store(written + 1, std::memory_order_release);
    return PoseRingStatus::ok;
}

PoseRingReader::PoseRingReader(std::span<const PoseBytes> slots, const PoseRingCursor& producer,
                               PoseRingCursor& consumer) noexcept
    : slots_(slots), producer_(producer), consumer_(consumer) {}

PoseRingStatus PoseRingReader::pop(PoseBytes& bytes) noexcept {
    if (slots_.empty() || &producer_ == &consumer_) {
        return PoseRingStatus::invalid_layout;
    }
    const auto consumed = consumer_.published.load(std::memory_order_relaxed);
    const auto written = producer_.published.load(std::memory_order_acquire);
    if (written < last_producer_ || written < consumed || written - consumed > slots_.size()) {
        return PoseRingStatus::invalid_cursor;
    }
    last_producer_ = written;
    if (written == consumed) {
        return PoseRingStatus::empty;
    }
    bytes = slots_[consumed % slots_.size()];
    consumer_.published.store(consumed + 1, std::memory_order_release);
    return PoseRingStatus::ok;
}

} // namespace steamvr_cloud::core
