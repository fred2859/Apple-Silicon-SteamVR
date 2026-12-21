#pragma once
#include <stdint.h>
#include "metalvr_protocol.h"
// Same-process, versioned diagnostic-only copy. Not wire protocol, OpenXR extension,
// shared-memory transport, or an authentication mechanism.
struct mvr_shared_snapshot_v1 {
 uint32_t version, size;
 uint64_t captured_ns, frame_id;
 int64_t display_time;
 mvr_tracking_response input, predicted;
};
