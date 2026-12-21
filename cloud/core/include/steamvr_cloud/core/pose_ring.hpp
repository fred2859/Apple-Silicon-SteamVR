#pragma once

#include <atomic>
#include <span>

#include <steamvr_cloud/core/wire.hpp>

namespace steamvr_cloud::core {

// Place the two cursors in separately mapped control pages. Each endpoint
// receives a writable mapping for its own cursor and read access to its peer.
struct alignas(128) PoseRingCursor {
    std::atomic<std::uint64_t> published{};
};

static_assert(sizeof(PoseRingCursor) == 128);
static_assert(alignof(PoseRingCursor) == 128);
static_assert(std::atomic<std::uint64_t>::is_always_lock_free);

enum class PoseRingStatus : std::uint8_t {
    ok,
    invalid_layout,
    invalid_cursor,
    sequence_exhausted,
    full,
    empty,
};

// Bind one writer and one reader to a freshly initialized ring in each epoch.
// An endpoint is thread-confined and remains bound until its mappings retire.
class PoseRingWriter {
public:
    PoseRingWriter(std::span<PoseBytes> slots, PoseRingCursor& producer,
                   const PoseRingCursor& consumer) noexcept;

    PoseRingWriter(const PoseRingWriter&) = delete;
    PoseRingWriter& operator=(const PoseRingWriter&) = delete;

    // Full leaves unread slots and both cursors intact. The caller accounts
    // for each full attempt and decides whether to retry or report a drop.
    [[nodiscard]] PoseRingStatus push(const PoseBytes& bytes) noexcept;

private:
    std::span<PoseBytes> slots_;
    PoseRingCursor& producer_;
    const PoseRingCursor& consumer_;
    std::uint64_t last_consumer_{};
};

class PoseRingReader {
public:
    PoseRingReader(std::span<const PoseBytes> slots, const PoseRingCursor& producer,
                   PoseRingCursor& consumer) noexcept;

    PoseRingReader(const PoseRingReader&) = delete;
    PoseRingReader& operator=(const PoseRingReader&) = delete;

    // Copy to local storage before allowing the writer to reuse the slot.
    // Decode and validate the resulting immutable snapshot after this call.
    [[nodiscard]] PoseRingStatus pop(PoseBytes& bytes) noexcept;

private:
    std::span<const PoseBytes> slots_;
    const PoseRingCursor& producer_;
    PoseRingCursor& consumer_;
    std::uint64_t last_producer_{};
};

} // namespace steamvr_cloud::core
