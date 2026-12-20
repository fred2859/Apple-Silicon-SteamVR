#include "timing/timing.hpp"

#include <steamvr_cloud/cadence.hpp>
#include <steamvr_cloud/core/service.hpp>
#include <steamvr_cloud/pico/session.hpp>

#include <array>
#include <cassert>

using namespace steamvr_cloud;

namespace {

class TestStore final : public settings::DivisorStore {
public:
    settings::CommitResult commit(settings::DivisorPreference expected,
                                  settings::DivisorPreference next) noexcept override {
        if (current != expected) {
            return settings::CommitResult::conflict;
        }
        current = next;
        return settings::CommitResult::committed;
    }

    settings::DivisorPreference current;
};

} // namespace

int main() {
    core::Service service(2, 2);
    pico::ExternalSession external;
    TestStore store;
    settings::Settings settings(store);
    constexpr SessionId id = 42;
    constexpr Epoch epoch = 1;
    constexpr auto route = Route::index_native;
    constexpr auto ok = core::ServiceError::none;
    constexpr settings::Scope scope{route, id, epoch};
    constexpr auto rate = Rate{144, 1};

    const auto admission = external.discover_live(
        {Route::pico_physical, id, epoch, 1}, pico::Build::connect_10_6_6);
    assert(admission.status == pico::Status::missing_evidence);
    assert(admission.missing != 0);

    assert(service.start({id, epoch, route}) == ok);
    assert(service.begin_negotiation(epoch) == ok);
    assert(service.mark_devices_ready(epoch, std::array<core::Service::DeviceId, 1>{40}) == ok);
    assert(!service.route_grant(epoch));
    assert(service.mark_display_ready(epoch) == ok);
    assert(service.run(epoch) == ok);
    const auto grant = service.route_grant(epoch);
    assert(grant);
    assert(settings.attach(scope));
    assert(settings.confirm_refresh(scope, settings::RefreshOwner::index_runtime, rate, 1));
    settings.set_advanced_visible(true);
    assert(settings.stage_divisor(scope, 0, 3) == settings::DivisorEdit::staged);
    assert(settings.apply_at_simulation_boundary(scope).divisor == settings::DivisorBoundary::applied);
    const auto settings_view = settings.view();
    assert((settings_view.collision_hz == settings::Ratio{48, 1}));

    const auto schedule = timing::VblankSchedule::create(0, 2'000'000, settings_view.refresh->hz, 1'000);
    assert(schedule);
    core::PoseMessage pose;
    pose.header.session_id = id;
    pose.header.epoch = epoch;
    pose.header.sequence = 1;
    pose.pose.device = 40;
    pose.pose.target_ns = schedule->target(1)->vblank_ns;
    core::PoseBytes bytes;
    assert(core::encode_pose(pose, bytes) == core::WireError::none);
    assert(service.enqueue_pose(grant.value, bytes) == ok);
    const auto queued = service.dequeue_pose(grant.value);
    assert(queued);
    const auto decoded = core::decode_pose(queued.value);
    assert(decoded);
    assert(settings.submit_pose({scope, rate, 1, decoded.message.pose.target_ns}).status
           == settings::PoseStatus::accepted);

    assert(service.begin_drain(epoch) == ok);
    assert(service.finish_drain(epoch) == ok);
    assert(settings.detach(scope));
    assert(!settings.view().refresh);
    assert(service.enqueue_pose(grant.value, bytes) == core::ServiceError::invalid_grant);
}
