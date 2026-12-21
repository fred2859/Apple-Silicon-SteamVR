#include <steamvr_cloud/core/shared_region.hpp>

#include <cassert>
#include <utility>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

using namespace steamvr_cloud::core;

int main() {
    const auto page_size = sysconf(_SC_PAGESIZE);
    assert(page_size > 0);
    const auto bytes = static_cast<std::size_t>(page_size);
    std::error_code error;
    assert(!SharedRegion::create(0, bytes, error) && error == std::errc::invalid_argument);
    assert(!SharedRegion::create(bytes + 1, bytes, error) && error == std::errc::invalid_argument);

    auto region = SharedRegion::create(bytes, bytes, error);
    assert(region && !error);
    assert((fcntl(region->read_fd(), F_GETFL) & O_ACCMODE) == O_RDONLY);
    assert((fcntl(region->write_fd(), F_GETFL) & O_ACCMODE) == O_RDWR);
    struct stat status{};
    assert(fstat(region->read_fd(), &status) == 0);
    assert((status.st_mode & (S_IRWXU | S_IRWXG | S_IRWXO)) == (S_IRUSR | S_IWUSR));
#if defined(__linux__)
    assert(status.st_nlink == 0);
#endif

    auto writer = SharedMapping::map(region->write_fd(), bytes, bytes, MapAccess::read_write, error);
    assert(writer && !error);
    auto reader = SharedMapping::map(region->read_fd(), bytes, bytes, MapAccess::read_only, error);
    assert(reader && !error && reader->write_bytes().empty());
    assert(!SharedMapping::map(region->read_fd(), bytes, bytes, MapAccess::read_write, error));
    assert(error == std::errc::permission_denied || error == std::errc::operation_not_permitted);
    assert(!SharedMapping::map(region->read_fd(), bytes - 1, bytes, MapAccess::read_only, error));
    assert(error == std::errc::invalid_argument);
    assert(!SharedMapping::map(region->read_fd(), bytes, bytes - 1, MapAccess::read_only, error));
    assert(error == std::errc::invalid_argument);
    assert(!SharedMapping::map(-1, bytes, bytes, MapAccess::read_only, error));
    assert(error == std::errc::bad_file_descriptor);

    auto kept = std::move(*reader);
    assert(reader->read_bytes().empty());
    region.reset();
    writer->write_bytes()[bytes - 1] = std::byte{0x42};
    assert(kept.read_bytes()[bytes - 1] == std::byte{0x42});
}
