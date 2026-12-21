#pragma once
#include <cstdint>
#include <iterator>
namespace mvrcat {
struct Pin{const char* path;uint64_t size;const char* sha;uint32_t kind;};
constexpr const char* ROOT="/path/to/MacOS27SteamVR/native/steamvr-native-graphics-abi-staging";
constexpr Pin PINS[]={
 {"bin/metalvrd",2168616,"2ed4345584558ac841a02eecce775dfbd865f98df9845a5ab0989cbcb7248c1d",2},
 {"bin/scene-contract",72256,"af63ee009e7ce9cfe7a3b367df3e556ee813424d4d8991cd0a2cd7f0c89da9d0",2},
 {"bin/libopenvr_api.dylib",239760,"6aaf2b8452919b2f6f454f7e69b7bdc475048c5ed9940766876db27ce9be0e7f",6},
 {"bin/libopenxr_loader.dylib",479928,"af3162304a1339b9a1a5cd4c244de2f0e14144187c185e2d6807a0ce40eb4c1a",6},
 {"bin/libmetalvr_openxr.dylib",324088,"42073da8aeb85bdd3b9dbc94c0f65728a1e11d656a282b992722b1acd5da3bb8",6},
 {"bin/metalvr_openxr.json",214,"9636b8b29c2241628fc600881d40c0c03c9777ba8b9b7c45dc4f4a115fc4fcad",0},
 {"actions.json",540,"3ddfa2939180538513d8d2f0b0dfc3783bba215e649ab059a58deeffc50fe606",0},
 {"binding.json",693,"26cd49a9a0bc504cdd6f519ea20235475b3fefc8fa78de15adc34faa7af18c0c",0},
};
}
