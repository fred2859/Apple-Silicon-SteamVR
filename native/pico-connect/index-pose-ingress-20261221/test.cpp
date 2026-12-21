#include "IndexPoseIngress.hpp"

#include <cassert>
#include <cstdio>
#include <cstring>
#include <limits>

using index_pico_pose::IngressStatus;
using index_pico_pose::inspect;

int main() {
  constexpr uint64_t active_generation = 42;
  mvr_system_info system{};
  system.headset = MVR_HEADSET_VALVE_INDEX;
  system.controllers = MVR_CONTROLLERS_INDEX;
  system.flags = MVR_SYSTEM_HMD_CONNECTED;
  std::strcpy(system.system_name, "synthetic unit test");

  mvr_tracking_request request{987'654'321};
  mvr_tracking_response response{};
  response.flags = MVR_TRACKING_HMD_CONNECTED | MVR_TRACKING_HEAD_VALID;
  response.sample_id = 0x12345678fedcba98ULL;
  response.time_ns = request.time_ns;
  response.head = {{0.0f, 0.6f, 0.0f, 0.8f}, {1.0f, 2.0f, 3.0f}};
  response.head_linear_velocity = {0.25f, -0.5f, -0.0f};
  response.head_angular_velocity = {-0.75f, 0.25f, 0.0f};
  response.controllers[0].flags = MVR_CONTROLLER_CONNECTED | MVR_CONTROLLER_POSE_VALID;
  response.controllers[0].grip.position = {0.25f, 0.5f, -1.0f};
  response.controllers[0].aim.position = {0.5f, 0.75f, -1.0f};
  response.controllers[0].linear_velocity = {0.125f, -0.25f, 0.5f};
  response.controllers[0].angular_velocity = {0.25f, -0.125f, 0.625f};
  response.controllers[0].squeeze_force = 0.875f;
  response.controllers[1].flags = MVR_CONTROLLER_CONNECTED;
  response.controllers[1].linear_velocity = {-0.125f, 0.25f, -0.5f};
  response.controllers[1].angular_velocity = {-0.25f, 0.125f, -0.625f};

  const auto inspected = inspect(active_generation, active_generation, system, request, response);
  assert(inspected.status == IngressStatus::VendorEndpointUnavailable && inspected.sample);
  assert(inspected.sample->route_generation == active_generation);
  assert(inspected.sample->request.time_ns == request.time_ns);
  assert(std::memcmp(&inspected.sample->system, &system, sizeof(system)) == 0);
  assert(std::memcmp(&inspected.sample->response, &response, sizeof(response)) == 0);

  request.time_ns = 0;
  const auto current = inspect(active_generation, active_generation, system, request, response);
  assert(current.sample && current.sample->request.time_ns == 0);
  assert(current.sample->response.time_ns == response.time_ns);

  request.time_ns = std::numeric_limits<int64_t>::min();
  const auto fallback = inspect(active_generation, active_generation, system, request, response);
  assert(fallback.sample && fallback.sample->request.time_ns == request.time_ns);
  assert(fallback.sample->response.time_ns == response.time_ns);

  const auto expect = [&](IngressStatus status, uint64_t active, uint64_t observed,
                          const mvr_system_info& identity, const mvr_tracking_response& reply) {
    const auto rejected = inspect(active, observed, identity, request, reply);
    assert(rejected.status == status && !rejected.sample);
  };
  expect(IngressStatus::RouteInactive, 0, active_generation, system, response);
  expect(IngressStatus::StaleRouteGeneration, active_generation + 1, active_generation, system, response);
  auto other = system;
  other.headset = MVR_HEADSET_VIVE;
  expect(IngressStatus::OtherHeadset, active_generation, active_generation, other, response);
  other = system;
  other.flags |= MVR_SYSTEM_SIMULATED;
  expect(IngressStatus::SimulatedHeadset, active_generation, active_generation, other, response);
  other.flags = 0;
  expect(IngressStatus::HeadsetDisconnected, active_generation, active_generation, other, response);
  auto reply = response;
  reply.flags &= ~MVR_TRACKING_HMD_CONNECTED;
  expect(IngressStatus::HeadsetDisconnected, active_generation, active_generation, system, reply);
  reply = response;
  reply.sample_id = 0;
  expect(IngressStatus::NoTrackingReply, active_generation, active_generation, system, reply);
  reply = response;
  reply.time_ns = 0;
  expect(IngressStatus::NoTrackingReply, active_generation, active_generation, system, reply);
  reply = response;
  reply.result = 1;
  expect(IngressStatus::NoTrackingReply, active_generation, active_generation, system, reply);

  request.time_ns = std::numeric_limits<int64_t>::max();
  reply = response;
  expect(IngressStatus::EvaluationTimeMismatch, active_generation, active_generation, system, reply);
  reply.time_ns = request.time_ns;
  const auto explicit_target = inspect(active_generation, active_generation, system, request, reply);
  assert(explicit_target.sample && explicit_target.sample->response.time_ns == request.time_ns);
  request.time_ns = response.time_ns - 1;
  expect(IngressStatus::EvaluationTimeMismatch, active_generation, active_generation, system, response);

  request.time_ns = response.time_ns;
  constexpr float nan = std::numeric_limits<float>::quiet_NaN();
  constexpr float infinity = std::numeric_limits<float>::infinity();
  reply = response;
  reply.head.orientation.w = infinity;
  expect(IngressStatus::NonFiniteTrackedPose, active_generation, active_generation, system, reply);
  reply = response;
  reply.head_angular_velocity.x = nan;
  expect(IngressStatus::NonFiniteTrackedPose, active_generation, active_generation, system, reply);
  reply = response;
  reply.controllers[0].grip.position.x = nan;
  expect(IngressStatus::NonFiniteTrackedPose, active_generation, active_generation, system, reply);
  reply = response;
  reply.controllers[0].aim.orientation.w = nan;
  expect(IngressStatus::NonFiniteTrackedPose, active_generation, active_generation, system, reply);
  reply = response;
  reply.controllers[1].flags |= MVR_CONTROLLER_POSE_VALID;
  reply.controllers[1].linear_velocity.z = -infinity;
  expect(IngressStatus::NonFiniteTrackedPose, active_generation, active_generation, system, reply);

  reply.flags &= ~MVR_TRACKING_HEAD_VALID;
  reply.head.position.x = nan;
  reply.controllers[1].flags &= ~MVR_CONTROLLER_POSE_VALID;
  const auto tracking_loss = inspect(active_generation, active_generation, system, request, reply);
  assert(tracking_loss.status == IngressStatus::VendorEndpointUnavailable && tracking_loss.sample);
  assert(std::memcmp(&tracking_loss.sample->response, &reply, sizeof(reply)) == 0);
  std::puts("PASS native Index pose ingress inspection, evaluation-time pairing and tracked-motion validation (synthetic)");
}
