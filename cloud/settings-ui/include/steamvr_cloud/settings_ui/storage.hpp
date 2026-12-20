#pragma once

#include <steamvr_cloud/settings_ui/model.hpp>

#include <filesystem>

namespace steamvr_cloud::settings_ui {

enum class StorageResult : std::uint8_t { applied, stale, unavailable };

struct SavedRoute {
    Revision revision{};
    Preferences preferences;
    friend bool operator==(const SavedRoute&, const SavedRoute&) = default;
};

// One store rooted in the user's application-support directory. Each compare
// and replace is serialized across cooperating processes by a file lock.
class FilePreferences final : public settings::DivisorStore {
public:
    explicit FilePreferences(std::filesystem::path directory);
    [[nodiscard]] std::optional<SavedRoute> read(const RouteKey& key) const;
    [[nodiscard]] StorageResult commit(const RouteKey& key, SavedRoute expected, SavedRoute next);
    [[nodiscard]] std::optional<settings::DivisorPreference> read_divisor() const;
    settings::CommitResult commit(settings::DivisorPreference expected,
                                  settings::DivisorPreference next) noexcept override;

private:
    std::filesystem::path directory_;
};

} // namespace steamvr_cloud::settings_ui
