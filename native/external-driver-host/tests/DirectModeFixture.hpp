#pragma once

#include "openvr_driver.h"

inline constexpr uint32_t directFixtureSuccess = 0xa53a;

template<class Eye>
void prepareDirectFixtureEyes(Eye (&eyes)[2]) {
    static_assert(sizeof(Eye) == (requires(Eye eye) {
        eye.flHmdPosePredictionTimeInSecondsFromNow;
    } ? 152 : 144));
    for (int i = 0; i < 2; ++i) {
        eyes[i].hTexture = 0x102030400 + i;
        eyes[i].hDepthTexture = 0x506070800 + i;
        eyes[i].bounds.uMin = 0.125f * i;
        eyes[i].mProjection.m[3][2] = 10.0f + i;
        eyes[i].mHmdPose.m[2][3] = 20.0f + i;
        if constexpr (requires { eyes[i].flHmdPosePredictionTimeInSecondsFromNow; }) {
            eyes[i].flHmdPosePredictionTimeInSecondsFromNow = 0.03125f * (i + 1);
        }
    }
}

template<class Eye>
bool verifyDirectFixtureEyes(const Eye (&eyes)[2]) {
    for (int i = 0; i < 2; ++i) {
        if (eyes[i].hTexture != 0x102030400 + i ||
            eyes[i].hDepthTexture != 0x506070800 + i ||
            eyes[i].bounds.uMin != 0.125f * i ||
            eyes[i].mProjection.m[3][2] != 10.0f + i ||
            eyes[i].mHmdPose.m[2][3] != 20.0f + i) {
            return false;
        }
        if constexpr (requires { eyes[i].flHmdPosePredictionTimeInSecondsFromNow; }) {
            if (eyes[i].flHmdPosePredictionTimeInSecondsFromNow != 0.03125f * (i + 1)) {
                return false;
            }
        }
    }
    return true;
}

class DirectModeFixtureComponent final : public vr::IVRDriverDirectModeComponent {
    bool validLayer = false;

public:
    void SubmitLayer(const SubmitLayerPerEye_t (&eyes)[2]) override {
        validLayer = verifyDirectFixtureEyes(eyes);
    }

    void GetFrameTiming(vr::DriverDirectMode_FrameTiming* timing) override {
        if (timing && timing->m_nSize == sizeof(*timing)) {
            timing->m_nReprojectionFlags = validLayer ? directFixtureSuccess : 0;
        }
        validLayer = false;
    }
};

