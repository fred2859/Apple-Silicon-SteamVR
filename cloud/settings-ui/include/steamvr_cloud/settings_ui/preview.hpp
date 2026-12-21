#pragma once

#include <steamvr_cloud/settings_ui/storage.hpp>

#include <memory>

namespace steamvr_cloud::settings_ui {

// A standalone synthetic owner for desktop and overlay previews.
class PreviewOwner final : public Owner {
public:
    explicit PreviewOwner(std::filesystem::path directory);
    [[nodiscard]] bool select(Route route, bool locked = false);
    [[nodiscard]] std::optional<Snapshot> current() const override;

private:
    void apply(Request request, ReplyCallback complete) override;
    [[nodiscard]] Outcome apply_mode(std::uint32_t mode);
    [[nodiscard]] Outcome apply_stream(SetStream stream);
    [[nodiscard]] Outcome apply_physics(SetPhysics physics);
    [[nodiscard]] Outcome save(Preferences next);
    [[nodiscard]] settings::RefreshOwner refresh_owner() const;

    FilePreferences store_;
    std::unique_ptr<settings::Settings> physics_;
    std::optional<Snapshot> snapshot_;
    SavedRoute saved_;
    Epoch epoch_{};
};

} // namespace steamvr_cloud::settings_ui
