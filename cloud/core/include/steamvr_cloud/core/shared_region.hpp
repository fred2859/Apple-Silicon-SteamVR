#pragma once

#include <cstddef>
#include <optional>
#include <span>
#include <system_error>

namespace steamvr_cloud::core {

// Holds a private, already unlinked POSIX shared memory object. Both
// descriptors belong to this object. Transfer copies to authorized peers.
class SharedRegion {
public:
    [[nodiscard]] static std::optional<SharedRegion> create(
        std::size_t bytes, std::size_t byte_limit, std::error_code& error) noexcept;

    ~SharedRegion();
    SharedRegion(SharedRegion&& other) noexcept;
    SharedRegion& operator=(SharedRegion&&) = delete;
    SharedRegion(const SharedRegion&) = delete;
    SharedRegion& operator=(const SharedRegion&) = delete;

    [[nodiscard]] int read_fd() const noexcept { return read_fd_; }
    [[nodiscard]] int write_fd() const noexcept { return write_fd_; }

private:
    SharedRegion(int read_fd, int write_fd) noexcept : read_fd_(read_fd), write_fd_(write_fd) {}
    int read_fd_;
    int write_fd_;
};

enum class MapAccess { read_only, read_write };

// Map a trusted transfer with an expected exact size and quota. The
// authenticated holder of a writable descriptor must never shrink it.
class SharedMapping {
public:
    [[nodiscard]] static std::optional<SharedMapping> map(
        int fd, std::size_t expected_bytes, std::size_t byte_limit, MapAccess access,
        std::error_code& error) noexcept;

    ~SharedMapping();
    SharedMapping(SharedMapping&& other) noexcept;
    SharedMapping& operator=(SharedMapping&&) = delete;
    SharedMapping(const SharedMapping&) = delete;
    SharedMapping& operator=(const SharedMapping&) = delete;

    [[nodiscard]] std::span<const std::byte> read_bytes() const noexcept;
    [[nodiscard]] std::span<std::byte> write_bytes() const noexcept;

private:
    SharedMapping(std::byte* address, std::size_t bytes, MapAccess access) noexcept
        : address_(address), bytes_(bytes), access_(access) {}
    std::byte* address_;
    std::size_t bytes_;
    MapAccess access_;
};

} // namespace steamvr_cloud::core
