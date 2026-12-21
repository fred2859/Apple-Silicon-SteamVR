#pragma once

#include <cmath>
#include <optional>

#include "metalvr_protocol.h"

namespace index_pico_pose {

// Called with an already-produced tracking reply. Issuing another Driver::tracking
// query would evaluate a different pose set and advance the driver's sample ID.
struct EvaluatedIndexSample {
  uint64_t route_generation;
  mvr_tracking_request request;
  mvr_system_info system;
  mvr_tracking_response response;
};

enum class IngressStatus {
  RouteInactive,
  StaleRouteGeneration,
  OtherHeadset,
  SimulatedHeadset,
  HeadsetDisconnected,
  NoTrackingReply,
  EvaluationTimeMismatch,
  NonFiniteTrackedPose,
  VendorEndpointUnavailable,
};

struct Inspection {
  IngressStatus status;
  std::optional<EvaluatedIndexSample> sample;
};

namespace detail {

inline bool finiteVector(const mvr_vec3& value) {
  return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

inline bool finitePose(const mvr_pose& pose) {
  return finiteVector(pose.position) && std::isfinite(pose.orientation.x) &&
         std::isfinite(pose.orientation.y) && std::isfinite(pose.orientation.z) &&
         std::isfinite(pose.orientation.w);
}

inline bool finiteMotion(const mvr_vec3& linear, const mvr_vec3& angular) {
  return finiteVector(linear) && finiteVector(angular);
}

} // namespace detail

// Generation 0 means the route owner has no active Index-via-PICO session.
// The observed generation belongs to the source reply when it was acquired.
// This function has no transport, device, prediction or clock side effects.
inline Inspection inspect(uint64_t active_generation, uint64_t observed_generation,
                          const mvr_system_info& system, const mvr_tracking_request& request,
                          const mvr_tracking_response& response) {
  if (!active_generation)
    return {IngressStatus::RouteInactive, std::nullopt};
  if (active_generation != observed_generation)
    return {IngressStatus::StaleRouteGeneration, std::nullopt};
  if (system.headset != MVR_HEADSET_VALVE_INDEX)
    return {IngressStatus::OtherHeadset, std::nullopt};
  if ((system.flags & MVR_SYSTEM_SIMULATED) != 0)
    return {IngressStatus::SimulatedHeadset, std::nullopt};
  if ((system.flags & MVR_SYSTEM_HMD_CONNECTED) == 0 ||
      (response.flags & MVR_TRACKING_HMD_CONNECTED) == 0)
    return {IngressStatus::HeadsetDisconnected, std::nullopt};
  if (response.result != MVR_OK || !response.sample_id || response.time_ns <= 0)
    return {IngressStatus::NoTrackingReply, std::nullopt};

  // The native driver evaluates an explicit positive target verbatim. For a
  // nonpositive request, it substitutes its own monotonic clock reading.
  if (request.time_ns > 0 && request.time_ns != response.time_ns)
    return {IngressStatus::EvaluationTimeMismatch, std::nullopt};

  if ((response.flags & MVR_TRACKING_HEAD_VALID) != 0 &&
      (!detail::finitePose(response.head) ||
       !detail::finiteMotion(response.head_linear_velocity, response.head_angular_velocity)))
    return {IngressStatus::NonFiniteTrackedPose, std::nullopt};

  for (const auto& controller : response.controllers) {
    if ((controller.flags & MVR_CONTROLLER_POSE_VALID) == 0)
      continue;
    if (!detail::finitePose(controller.grip) || !detail::finitePose(controller.aim) ||
        !detail::finiteMotion(controller.linear_velocity, controller.angular_velocity))
      return {IngressStatus::NonFiniteTrackedPose, std::nullopt};
  }

  // Keep tracking loss and the source derivatives exactly as reported. time_ns
  // denotes evaluation, and neither capture time nor a PICO clock mapping is
  // available here. No supported upstream Index pose transport is bound.
  return {IngressStatus::VendorEndpointUnavailable,
          EvaluatedIndexSample{observed_generation, request, system, response}};
}

} // namespace index_pico_pose
