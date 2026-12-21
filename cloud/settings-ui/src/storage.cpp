#include <steamvr_cloud/settings_ui/storage.hpp>

#include <cerrno>
#include <charconv>
#include <fcntl.h>
#include <limits>
#include <locale>
#include <sstream>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

namespace steamvr_cloud::settings_ui {
namespace {

constexpr std::size_t file_limit = 512;

class File {
public:
    explicit File(int fd) : fd_(fd) {}
    ~File() { if (fd_ >= 0) { close(fd_); } }
    File(const File&) = delete;
    File& operator=(const File&) = delete;
    [[nodiscard]] int get() const noexcept { return fd_; }
    [[nodiscard]] bool valid() const noexcept { return fd_ >= 0; }

private:
    int fd_;
};

std::optional<std::filesystem::path> route_path(const std::filesystem::path& base, const RouteKey& key) {
    if (key.endpoint.empty() || key.endpoint.size() > pico::max_endpoint_id_bytes
        || (key.route != Route::index_native && key.route != Route::pico_physical
            && key.route != Route::index_pico_external)) {
        return std::nullopt;
    }
    constexpr std::string_view hex = "0123456789abcdef";
    std::string encoded;
    for (const char character : key.endpoint) {
        const auto byte = static_cast<unsigned char>(character);
        encoded.push_back(hex[byte >> 4]);
        encoded.push_back(hex[byte & 15]);
    }
    constexpr std::size_t prefix_size = 128;
    const auto route = base / std::to_string(static_cast<unsigned>(key.route));
    if (encoded.size() > prefix_size) {
        return route / encoded.substr(0, prefix_size) / (encoded.substr(prefix_size) + ".state");
    }
    return route / (encoded + ".state");
}

bool lock_file(int fd) {
    while (flock(fd, LOCK_EX) != 0) {
        if (errno != EINTR) {
            return false;
        }
    }
    return true;
}

enum class Read { ok, missing, unavailable };

Read read_file(const std::filesystem::path& path, std::string& data) {
    const File file(open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC));
    if (!file.valid()) {
        return errno == ENOENT ? Read::missing : Read::unavailable;
    }
    struct stat properties{};
    if (fstat(file.get(), &properties) != 0 || !S_ISREG(properties.st_mode)) {
        return Read::unavailable;
    }
    std::array<char, file_limit> chunk{};
    for (;;) {
        const auto count = read(file.get(), chunk.data(), chunk.size());
        if (count < 0 && errno == EINTR) {
            continue;
        }
        if (count < 0 || static_cast<std::size_t>(count) > file_limit - data.size()) {
            return Read::unavailable;
        }
        if (count == 0) {
            return Read::ok;
        }
        data.append(chunk.data(), static_cast<std::size_t>(count));
    }
}

bool write_all(int fd, std::string_view data) {
    while (!data.empty()) {
        const auto count = write(fd, data.data(), data.size());
        if (count < 0 && errno == EINTR) {
            continue;
        }
        if (count <= 0) {
            return false;
        }
        data.remove_prefix(static_cast<std::size_t>(count));
    }
    return true;
}

bool atomic_replace(const std::filesystem::path& path, std::string_view data) {
    auto staging = path.string() + ".tmp.XXXXXX";
    const File temp(mkstemp(staging.data()));
    if (!temp.valid()) {
        return false;
    }
    if (!write_all(temp.get(), data) || fsync(temp.get()) != 0 || rename(staging.c_str(), path.c_str()) != 0) {
        unlink(staging.c_str());
        return false;
    }
    const File directory(open(path.parent_path().c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
    if (directory.valid()) {
        (void)fsync(directory.get());
    }
    return true;
}

template<typename Integer>
bool token(std::istringstream& stream, Integer& output) {
    std::string part;
    if (!(stream >> part)) {
        return false;
    }
    const auto result = std::from_chars(part.data(), part.data() + part.size(), output);
    return result.ec == std::errc{} && result.ptr == part.data() + part.size();
}

bool end(std::istringstream& stream) {
    std::string trailing;
    return !(stream >> trailing);
}

bool valid_size(Size size) {
    return size.width > 0 && size.height > 0 && (size.unit == SizeUnit::per_eye || size.unit == SizeUnit::packed);
}

bool read_size(std::istringstream& stream, Size& size) {
    std::uint32_t unit{};
    if (!token(stream, size.width) || !token(stream, size.height) || !token(stream, unit) || unit > 2) {
        return false;
    }
    size.unit = static_cast<SizeUnit>(unit);
    return valid_size(size);
}

std::ostream& write_size(std::ostream& stream, Size size) {
    return stream << ' ' << size.width << ' ' << size.height << ' ' << static_cast<unsigned>(size.unit);
}

bool valid_preferences(Route route, const Preferences& preferences) {
    if (const auto mode = preferences.mode) {
        if (route == Route::pico_physical || (*mode != 80 && *mode != 90 && *mode != 120 && *mode != 144)) {
            return false;
        }
    }
    for (const auto& stream : preferences.streams) {
        if (stream && (route == Route::index_native || !valid_size(stream->encode) || !valid_size(stream->decode))) {
            return false;
        }
    }
    if (const auto profile = preferences.active_profile) {
        const auto index = static_cast<std::size_t>(*profile);
        if (index >= preferences.streams.size() || !preferences.streams[index]) {
            return false;
        }
    }
    return true;
}

std::optional<SavedRoute> load_route(const std::filesystem::path& path, Route route) {
    std::string data;
    switch (read_file(path, data)) {
    case Read::missing: return SavedRoute{};
    case Read::unavailable: return std::nullopt;
    case Read::ok: break;
    }
    std::istringstream stream(data);
    SavedRoute result{};
    unsigned major{};
    std::uint32_t mode{};
    if (!token(stream, major) || major != version_major || !token(stream, result.revision) || !token(stream, mode)) {
        return std::nullopt;
    }
    if (mode != 0) {
        result.preferences.mode = mode;
    }
    for (auto& pair : result.preferences.streams) {
        unsigned present{};
        if (!token(stream, present) || present > 1) {
            return std::nullopt;
        }
        if (present == 1) {
            StreamPair values{};
            if (!read_size(stream, values.encode) || !read_size(stream, values.decode)) {
                return std::nullopt;
            }
            pair = values;
        }
    }
    unsigned active_profile{};
    if (!token(stream, active_profile) || active_profile > result.preferences.streams.size()) {
        return std::nullopt;
    }
    if (active_profile != 0) {
        result.preferences.active_profile = static_cast<Profile>(active_profile - 1);
    }
    if (!end(stream) || !valid_preferences(route, result.preferences)) {
        return std::nullopt;
    }
    return result;
}

std::optional<settings::DivisorPreference> load_divisor(const std::filesystem::path& path) {
    std::string data;
    switch (read_file(path, data)) {
    case Read::missing: return settings::DivisorPreference{};
    case Read::unavailable: return std::nullopt;
    case Read::ok: break;
    }
    std::istringstream stream(data);
    unsigned major{};
    settings::DivisorPreference record{};
    if (!token(stream, major) || major != version_major || !token(stream, record.revision)
        || !token(stream, record.divisor) || record.divisor < 1 || record.divisor > 4 || !end(stream)) {
        return std::nullopt;
    }
    return record;
}

template<typename Reader, typename Record>
StorageResult replace_record(const std::filesystem::path& path, Reader load, const Record& expected, std::string data) {
    std::error_code error;
    std::filesystem::create_directories(path.parent_path(), error);
    if (error) {
        return StorageResult::unavailable;
    }
    const auto lock_path = path.string() + ".lock";
    const File lock(open(lock_path.c_str(), O_RDWR | O_CREAT | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC, S_IRUSR | S_IWUSR));
    if (!lock.valid() || !lock_file(lock.get())) {
        return StorageResult::unavailable;
    }
    const auto current = load(path);
    if (!current) {
        return StorageResult::unavailable;
    }
    if (*current != expected) {
        return StorageResult::stale;
    }
    return atomic_replace(path, data) ? StorageResult::applied : StorageResult::unavailable;
}

bool next_revision(Revision old, Revision next) {
    return old != std::numeric_limits<Revision>::max() && next == old + 1;
}

} // namespace

FilePreferences::FilePreferences(std::filesystem::path directory) : directory_(std::move(directory)) {}

std::optional<SavedRoute> FilePreferences::read(const RouteKey& key) const {
    const auto path = route_path(directory_, key);
    return path ? load_route(*path, key.route) : std::nullopt;
}

StorageResult FilePreferences::commit(const RouteKey& key, SavedRoute expected, SavedRoute next) {
    const auto path = route_path(directory_, key);
    if (!path || !next_revision(expected.revision, next.revision) || !valid_preferences(key.route, next.preferences)) {
        return StorageResult::unavailable;
    }
    std::ostringstream stream;
    stream.imbue(std::locale::classic());
    stream << version_major << ' ' << next.revision << ' ' << next.preferences.mode.value_or(0);
    for (const auto& pair : next.preferences.streams) {
        stream << ' ' << (pair ? 1 : 0);
        if (pair) {
            write_size(write_size(stream, pair->encode), pair->decode);
        }
    }
    const auto profile = next.preferences.active_profile;
    stream << ' ' << (profile ? static_cast<unsigned>(*profile) + 1 : 0) << '\n';
    return replace_record(*path, [&](const auto& file) { return load_route(file, key.route); }, expected, stream.str());
}

std::optional<settings::DivisorPreference> FilePreferences::read_divisor() const {
    return load_divisor(directory_ / "collision.state");
}

settings::CommitResult FilePreferences::commit(settings::DivisorPreference expected,
                                                 settings::DivisorPreference next) noexcept {
    try {
        if (next.divisor < 1 || next.divisor > 4 || !next_revision(expected.revision, next.revision)) {
            return settings::CommitResult::unavailable;
        }
        std::ostringstream stream;
        stream.imbue(std::locale::classic());
        stream << version_major << ' ' << next.revision << ' ' << next.divisor << '\n';
        switch (replace_record(directory_ / "collision.state", load_divisor, expected, stream.str())) {
        case StorageResult::applied: return settings::CommitResult::committed;
        case StorageResult::stale: return settings::CommitResult::conflict;
        case StorageResult::unavailable: return settings::CommitResult::unavailable;
        }
    } catch (...) {
        return settings::CommitResult::unavailable;
    }
    return settings::CommitResult::unavailable;
}

} // namespace steamvr_cloud::settings_ui
