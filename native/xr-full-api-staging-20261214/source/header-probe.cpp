#include "openvr.h"
#include "openvr_capi.h"
#include <type_traits>
#include <bit>
#include <cstddef>
static_assert(sizeof(vr::TrackedDevicePose_t)==sizeof(::TrackedDevicePose_t));
int main(){return 0;}
