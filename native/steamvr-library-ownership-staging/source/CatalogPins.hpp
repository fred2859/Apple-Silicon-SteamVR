#pragma once
#include <cstdint>
#include <iterator>
namespace mvrcat {
struct Pin{const char* path;uint64_t size;const char* sha;uint32_t kind;};
constexpr const char* ROOT="/path/to/MacOS27SteamVR/native/steamvr-library-ownership-staging";
constexpr Pin PINS[]={
 {"bin/metalvrd",2168552,"06d6262bf39e84d4a150f7dcb684abf02063bc7ebe88b6456807516188a2bbb0",2},
 {"bin/scene-contract",53168,"b42a7dc3fe55dc15288a2add1dcc112ca72f237846e2d446ca0bc9126fca2c98",2},
 {"bin/libopenvr_api.dylib",239936,"eaf213db7a3241ab4a174d64e737060ff17ee01fbe8269d8f71106c69f884c18",6},
 {"bin/libopenxr_loader.dylib",479928,"af3162304a1339b9a1a5cd4c244de2f0e14144187c185e2d6807a0ce40eb4c1a",6},
 {"bin/libmetalvr_openxr.dylib",324088,"42073da8aeb85bdd3b9dbc94c0f65728a1e11d656a282b992722b1acd5da3bb8",6},
 {"bin/metalvr_openxr.json",212,"583e22bb1f0862b0557034f3d965d9b6d307657f39d3ab5394b60c200ea5c77c",0},
 {"actions.json",540,"3ddfa2939180538513d8d2f0b0dfc3783bba215e649ab059a58deeffc50fe606",0},
 {"binding.json",693,"26cd49a9a0bc504cdd6f519ea20235475b3fefc8fa78de15adc34faa7af18c0c",0},
};
}
