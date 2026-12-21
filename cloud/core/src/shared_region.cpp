#include <steamvr_cloud/core/shared_region.hpp>

#include <array>
#include <cerrno>
#include <cstdint>
#include <limits>
#include <utility>

#include <fcntl.h>
#include <sys/mman.h>
#if defined(__APPLE__)
#include <sys/random.h>
#endif
#include <sys/stat.h>
#include <unistd.h>

namespace steamvr_cloud::core {
namespace {

bool valid_size(std::size_t bytes, std::size_t byte_limit) noexcept {
    const auto page_size = sysconf(_SC_PAGESIZE);
    return page_size > 0 && bytes != 0 && bytes % static_cast<std::size_t>(page_size) == 0
        && bytes <= byte_limit
        && bytes <= static_cast<std::uintmax_t>(std::numeric_limits<off_t>::max());
}

bool map_candidate(mode_t mode) noexcept {
#if defined(__APPLE__)
    // XNU reports permissions without type bits for a POSIX shared region.
    if ((mode & S_IFMT) == 0) {
        return true;
    }
#endif
    return S_ISREG(mode);
}

void close_if_open(int fd) noexcept {
    if (fd >= 0) {
        // The descriptor is scoped to this call. Retrying close can target a
        // different descriptor if another thread has already reused its number.
        (void)close(fd);
    }
}

} // namespace

std::optional<SharedRegion> SharedRegion::create(
    std::size_t bytes, std::size_t byte_limit, std::error_code& error) noexcept {
    error.clear();
    if (!valid_size(bytes, byte_limit)) {
        error = std::make_error_code(std::errc::invalid_argument);
        return std::nullopt;
    }

    constexpr char hex[] = "0123456789abcdef";
    std::array<unsigned char, 12> random{};
    char name[] = "/svr-000000000000000000000000";
    int write_fd = -1;
    for (unsigned attempt = 0; attempt < 4; ++attempt) {
        if (getentropy(random.data(), random.size()) != 0) {
            error = {errno, std::generic_category()};
            return std::nullopt;
        }
        for (std::size_t index = 0; index < random.size(); ++index) {
            name[5 + 2 * index] = hex[random[index] >> 4];
            name[6 + 2 * index] = hex[random[index] & 0x0f];
        }
        write_fd = shm_open(name, O_CREAT | O_EXCL | O_RDWR, 0600);
        if (write_fd >= 0 || errno != EEXIST) {
            break;
        }
    }
    if (write_fd < 0) {
        error = {errno, std::generic_category()};
        return std::nullopt;
    }

    const auto read_fd = shm_open(name, O_RDONLY, 0);
    const auto read_error = read_fd < 0 ? errno : 0;
    if (shm_unlink(name) != 0) {
        error = {errno, std::generic_category()};
        close_if_open(read_fd);
        close_if_open(write_fd);
        return std::nullopt;
    }
    if (read_fd < 0 || ftruncate(write_fd, static_cast<off_t>(bytes)) != 0) {
        error = {read_error != 0 ? read_error : errno, std::generic_category()};
        close_if_open(read_fd);
        close_if_open(write_fd);
        return std::nullopt;
    }
    return SharedRegion(read_fd, write_fd);
}

SharedRegion::~SharedRegion() {
    close_if_open(read_fd_);
    close_if_open(write_fd_);
}

SharedRegion::SharedRegion(SharedRegion&& other) noexcept
    : read_fd_(std::exchange(other.read_fd_, -1)), write_fd_(std::exchange(other.write_fd_, -1)) {}

std::optional<SharedMapping> SharedMapping::map(
    int fd, std::size_t expected_bytes, std::size_t byte_limit, MapAccess access,
    std::error_code& error) noexcept {
    error.clear();
    if (!valid_size(expected_bytes, byte_limit)
        || (access != MapAccess::read_only && access != MapAccess::read_write)) {
        error = std::make_error_code(std::errc::invalid_argument);
        return std::nullopt;
    }

    struct stat info{};
    if (fstat(fd, &info) != 0) {
        error = {errno, std::generic_category()};
        return std::nullopt;
    }
    if (!map_candidate(info.st_mode) || info.st_size != static_cast<off_t>(expected_bytes)) {
        error = std::make_error_code(std::errc::invalid_argument);
        return std::nullopt;
    }
    const int protection = access == MapAccess::read_only ? PROT_READ : PROT_READ | PROT_WRITE;
    auto* address = mmap(nullptr, expected_bytes, protection, MAP_SHARED, fd, 0);
    if (address == MAP_FAILED) {
        error = {errno, std::generic_category()};
        return std::nullopt;
    }
    return SharedMapping(static_cast<std::byte*>(address), expected_bytes, access);
}

SharedMapping::~SharedMapping() {
    if (bytes_ != 0) {
        (void)munmap(address_, bytes_);
    }
}

SharedMapping::SharedMapping(SharedMapping&& other) noexcept
    : address_(std::exchange(other.address_, nullptr)), bytes_(std::exchange(other.bytes_, 0)),
      access_(other.access_) {}

std::span<const std::byte> SharedMapping::read_bytes() const noexcept {
    return {address_, bytes_};
}

std::span<std::byte> SharedMapping::write_bytes() const noexcept {
    if (access_ == MapAccess::read_only) {
        return {};
    }
    return {address_, bytes_};
}

} // namespace steamvr_cloud::core
