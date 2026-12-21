#pragma once
#include "driver.h"
#include <memory>
namespace metalvr {
// Simulation only. Consumes immutable, already-composed pixel buffers and
// independently produces rotationally reprojected frames at a virtual refresh.
class SimPresenter {
public:
  explicit SimPresenter(Driver& driver, float refresh);
  ~SimPresenter();
  bool start();
  void stop();
  void publish(const FrameInfo& frame, CVPixelBufferRef buffer);
  bool publishProjection(const FrameInfo& frame,void* left,void* right);
  void clearProjection();
  bool detachProjection();
private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};
}
