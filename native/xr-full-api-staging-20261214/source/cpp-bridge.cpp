// Generated from the pinned paired Valve public SDK headers.
#include "openvr.h"
#include "openvr_capi.h"
#include <type_traits>
#include <bit>
#include <cstddef>
#include <cstring>
#include <utility>

// Validate both public ABI representations. No reinterpretation of function
// pointers: each call uses the exact C SDK-declared function-pointer type.
namespace bridge {
template<class T,class U> constexpr void check_layout() {
 using A=std::remove_cv_t<T>;using B=std::remove_cv_t<U>;
 if constexpr(std::is_same_v<A,B> || std::is_void_v<A> || std::is_void_v<B>) return;
 else if constexpr(std::is_pointer_v<A> && std::is_pointer_v<B>)
   check_layout<std::remove_pointer_t<A>,std::remove_pointer_t<B>>();
 else {
   static_assert(sizeof(A)==sizeof(B),"ABI type size mismatch");
   static_assert(alignof(A)==alignof(B),"ABI type alignment mismatch");
   static_assert(std::is_trivially_copyable_v<A> && std::is_trivially_copyable_v<B>);
 }
}
template<class T,class U> T convert(U v) {
 if constexpr(std::is_same_v<T,U>) return v;
 else if constexpr(std::is_pointer_v<T> && std::is_pointer_v<U>){
   check_layout<std::remove_pointer_t<T>,std::remove_pointer_t<U>>();
   return reinterpret_cast<T>(const_cast<void*>(static_cast<const void*>(v)));
 }else if constexpr((std::is_arithmetic_v<T>||std::is_enum_v<T>)&&(std::is_arithmetic_v<U>||std::is_enum_v<U>)){
   check_layout<T,U>();return static_cast<T>(v);
 }else{check_layout<T,U>();return std::bit_cast<T>(v);}
}
template<class R,class F,class... P,class... A> R invoke(F(*fn)(P...),A... a){
 static_assert(sizeof...(P)==sizeof...(A));
 if constexpr(std::is_void_v<R>){fn(convert<P>(a)...);return;}
 else return convert<R>(fn(convert<P>(a)...));
}
}
namespace bridge {
inline void copy_controller(::VRControllerState_t& out,const vr::VRControllerState_t& in){
 out.unPacketNum=in.unPacketNum;out.ulButtonPressed=in.ulButtonPressed;out.ulButtonTouched=in.ulButtonTouched;
 for(unsigned i=0;i<5;i++){out.rAxis[i].x=in.rAxis[i].x;out.rAxis[i].y=in.rAxis[i].y;}
}
inline void copy_controller(vr::VRControllerState_t& out,const ::VRControllerState_t& in){
 out.unPacketNum=in.unPacketNum;out.ulButtonPressed=in.ulButtonPressed;out.ulButtonTouched=in.ulButtonTouched;
 for(unsigned i=0;i<5;i++){out.rAxis[i].x=in.rAxis[i].x;out.rAxis[i].y=in.rAxis[i].y;}
}
static_assert(sizeof(vr::VRControllerState_t)==60 && sizeof(::VRControllerState_t)==64);
static_assert(offsetof(vr::VRControllerState_t,ulButtonPressed)==4 && offsetof(::VRControllerState_t,ulButtonPressed)==8);
}
namespace vr {

class IVRSystemAdapter final : public IVRSystem {
public:
 const ::VR_IVRSystem_FnTable* const flat;
 explicit IVRSystemAdapter(const ::VR_IVRSystem_FnTable* t):flat(t){}
 void GetRecommendedRenderTargetSize(uint32_t * pnWidth, uint32_t * pnHeight)  override { return bridge::invoke<void>(flat->GetRecommendedRenderTargetSize, pnWidth, pnHeight); }
 HmdMatrix44_t GetProjectionMatrix(EVREye eEye, float fNearZ, float fFarZ)  override { return bridge::invoke<HmdMatrix44_t>(flat->GetProjectionMatrix, eEye, fNearZ, fFarZ); }
 void GetProjectionRaw(EVREye eEye, float * pfLeft, float * pfRight, float * pfTop, float * pfBottom)  override { return bridge::invoke<void>(flat->GetProjectionRaw, eEye, pfLeft, pfRight, pfTop, pfBottom); }
 bool ComputeDistortion(EVREye eEye, float fU, float fV, DistortionCoordinates_t * pDistortionCoordinates)  override { return bridge::invoke<bool>(flat->ComputeDistortion, eEye, fU, fV, pDistortionCoordinates); }
 HmdMatrix34_t GetEyeToHeadTransform(EVREye eEye)  override { return bridge::invoke<HmdMatrix34_t>(flat->GetEyeToHeadTransform, eEye); }
 bool GetTimeSinceLastVsync(float * pfSecondsSinceLastVsync, uint64_t * pulFrameCounter)  override { return bridge::invoke<bool>(flat->GetTimeSinceLastVsync, pfSecondsSinceLastVsync, pulFrameCounter); }
 int32_t GetD3D9AdapterIndex()  override { return bridge::invoke<int32_t>(flat->GetD3D9AdapterIndex); }
 void GetDXGIOutputInfo(int32_t * pnAdapterIndex)  override { return bridge::invoke<void>(flat->GetDXGIOutputInfo, pnAdapterIndex); }
 void GetOutputDevice(uint64_t * pnDevice, ETextureType textureType, VkInstance_T * pInstance)  override { return bridge::invoke<void>(flat->GetOutputDevice, pnDevice, textureType, pInstance); }
 bool IsDisplayOnDesktop()  override { return bridge::invoke<bool>(flat->IsDisplayOnDesktop); }
 bool SetDisplayVisibility(bool bIsVisibleOnDesktop)  override { return bridge::invoke<bool>(flat->SetDisplayVisibility, bIsVisibleOnDesktop); }
 void GetDeviceToAbsoluteTrackingPose(ETrackingUniverseOrigin eOrigin, float fPredictedSecondsToPhotonsFromNow, TrackedDevicePose_t * pTrackedDevicePoseArray, uint32_t unTrackedDevicePoseArrayCount)  override { return bridge::invoke<void>(flat->GetDeviceToAbsoluteTrackingPose, eOrigin, fPredictedSecondsToPhotonsFromNow, pTrackedDevicePoseArray, unTrackedDevicePoseArrayCount); }
 HmdMatrix34_t GetSeatedZeroPoseToStandingAbsoluteTrackingPose()  override { return bridge::invoke<HmdMatrix34_t>(flat->GetSeatedZeroPoseToStandingAbsoluteTrackingPose); }
 HmdMatrix34_t GetRawZeroPoseToStandingAbsoluteTrackingPose()  override { return bridge::invoke<HmdMatrix34_t>(flat->GetRawZeroPoseToStandingAbsoluteTrackingPose); }
 uint32_t GetSortedTrackedDeviceIndicesOfClass(ETrackedDeviceClass eTrackedDeviceClass, vr::TrackedDeviceIndex_t * punTrackedDeviceIndexArray, uint32_t unTrackedDeviceIndexArrayCount, vr::TrackedDeviceIndex_t unRelativeToTrackedDeviceIndex)  override { return bridge::invoke<uint32_t>(flat->GetSortedTrackedDeviceIndicesOfClass, eTrackedDeviceClass, punTrackedDeviceIndexArray, unTrackedDeviceIndexArrayCount, unRelativeToTrackedDeviceIndex); }
 EDeviceActivityLevel GetTrackedDeviceActivityLevel(vr::TrackedDeviceIndex_t unDeviceId)  override { return bridge::invoke<EDeviceActivityLevel>(flat->GetTrackedDeviceActivityLevel, unDeviceId); }
 void ApplyTransform(TrackedDevicePose_t * pOutputPose, const TrackedDevicePose_t * pTrackedDevicePose, const HmdMatrix34_t * pTransform)  override { return bridge::invoke<void>(flat->ApplyTransform, pOutputPose, pTrackedDevicePose, pTransform); }
 vr::TrackedDeviceIndex_t GetTrackedDeviceIndexForControllerRole(vr::ETrackedControllerRole unDeviceType)  override { return bridge::invoke<vr::TrackedDeviceIndex_t>(flat->GetTrackedDeviceIndexForControllerRole, unDeviceType); }
 vr::ETrackedControllerRole GetControllerRoleForTrackedDeviceIndex(vr::TrackedDeviceIndex_t unDeviceIndex)  override { return bridge::invoke<vr::ETrackedControllerRole>(flat->GetControllerRoleForTrackedDeviceIndex, unDeviceIndex); }
 ETrackedDeviceClass GetTrackedDeviceClass(vr::TrackedDeviceIndex_t unDeviceIndex)  override { return bridge::invoke<ETrackedDeviceClass>(flat->GetTrackedDeviceClass, unDeviceIndex); }
 bool IsTrackedDeviceConnected(vr::TrackedDeviceIndex_t unDeviceIndex)  override { return bridge::invoke<bool>(flat->IsTrackedDeviceConnected, unDeviceIndex); }
 bool GetBoolTrackedDeviceProperty(vr::TrackedDeviceIndex_t unDeviceIndex, ETrackedDeviceProperty prop, ETrackedPropertyError * pError)  override { return bridge::invoke<bool>(flat->GetBoolTrackedDeviceProperty, unDeviceIndex, prop, pError); }
 float GetFloatTrackedDeviceProperty(vr::TrackedDeviceIndex_t unDeviceIndex, ETrackedDeviceProperty prop, ETrackedPropertyError * pError)  override { return bridge::invoke<float>(flat->GetFloatTrackedDeviceProperty, unDeviceIndex, prop, pError); }
 int32_t GetInt32TrackedDeviceProperty(vr::TrackedDeviceIndex_t unDeviceIndex, ETrackedDeviceProperty prop, ETrackedPropertyError * pError)  override { return bridge::invoke<int32_t>(flat->GetInt32TrackedDeviceProperty, unDeviceIndex, prop, pError); }
 uint64_t GetUint64TrackedDeviceProperty(vr::TrackedDeviceIndex_t unDeviceIndex, ETrackedDeviceProperty prop, ETrackedPropertyError * pError)  override { return bridge::invoke<uint64_t>(flat->GetUint64TrackedDeviceProperty, unDeviceIndex, prop, pError); }
 HmdMatrix34_t GetMatrix34TrackedDeviceProperty(vr::TrackedDeviceIndex_t unDeviceIndex, ETrackedDeviceProperty prop, ETrackedPropertyError * pError)  override { return bridge::invoke<HmdMatrix34_t>(flat->GetMatrix34TrackedDeviceProperty, unDeviceIndex, prop, pError); }
 uint32_t GetArrayTrackedDeviceProperty(vr::TrackedDeviceIndex_t unDeviceIndex, ETrackedDeviceProperty prop, PropertyTypeTag_t propType, void * pBuffer, uint32_t unBufferSize, ETrackedPropertyError * pError)  override { return bridge::invoke<uint32_t>(flat->GetArrayTrackedDeviceProperty, unDeviceIndex, prop, propType, pBuffer, unBufferSize, pError); }
 uint32_t GetStringTrackedDeviceProperty(vr::TrackedDeviceIndex_t unDeviceIndex, ETrackedDeviceProperty prop, char * pchValue, uint32_t unBufferSize, ETrackedPropertyError * pError)  override { return bridge::invoke<uint32_t>(flat->GetStringTrackedDeviceProperty, unDeviceIndex, prop, pchValue, unBufferSize, pError); }
 const char * GetPropErrorNameFromEnum(ETrackedPropertyError error)  override { return bridge::invoke<const char *>(flat->GetPropErrorNameFromEnum, error); }
 bool PollNextEvent(VREvent_t * pEvent, uint32_t uncbVREvent)  override { return bridge::invoke<bool>(flat->PollNextEvent, pEvent, uncbVREvent); }
 bool PollNextEventWithPose(ETrackingUniverseOrigin eOrigin, VREvent_t * pEvent, uint32_t uncbVREvent, vr::TrackedDevicePose_t * pTrackedDevicePose)  override { return bridge::invoke<bool>(flat->PollNextEventWithPose, eOrigin, pEvent, uncbVREvent, pTrackedDevicePose); }
 const char * GetEventTypeNameFromEnum(EVREventType eType)  override { return bridge::invoke<const char *>(flat->GetEventTypeNameFromEnum, eType); }
 HiddenAreaMesh_t GetHiddenAreaMesh(EVREye eEye, EHiddenAreaMeshType type)  override { return bridge::invoke<HiddenAreaMesh_t>(flat->GetHiddenAreaMesh, eEye, type); }
 bool GetControllerState(vr::TrackedDeviceIndex_t unControllerDeviceIndex, vr::VRControllerState_t * pControllerState, uint32_t unControllerStateSize)  override { if(!pControllerState||unControllerStateSize!=sizeof(*pControllerState))return false; ::VRControllerState_t temp{};bool ok=bridge::invoke<bool>(flat->GetControllerState, unControllerDeviceIndex, &temp, uint32_t(sizeof(temp)));if(ok)bridge::copy_controller(*pControllerState,temp);return ok; }
 bool GetControllerStateWithPose(ETrackingUniverseOrigin eOrigin, vr::TrackedDeviceIndex_t unControllerDeviceIndex, vr::VRControllerState_t * pControllerState, uint32_t unControllerStateSize, TrackedDevicePose_t * pTrackedDevicePose)  override { if(!pControllerState||unControllerStateSize!=sizeof(*pControllerState))return false; ::VRControllerState_t temp{};bool ok=bridge::invoke<bool>(flat->GetControllerStateWithPose, eOrigin, unControllerDeviceIndex, &temp, uint32_t(sizeof(temp)), pTrackedDevicePose);if(ok)bridge::copy_controller(*pControllerState,temp);return ok; }
 void TriggerHapticPulse(vr::TrackedDeviceIndex_t unControllerDeviceIndex, uint32_t unAxisId, unsigned short usDurationMicroSec)  override { return bridge::invoke<void>(flat->TriggerHapticPulse, unControllerDeviceIndex, unAxisId, usDurationMicroSec); }
 const char * GetButtonIdNameFromEnum(EVRButtonId eButtonId)  override { return bridge::invoke<const char *>(flat->GetButtonIdNameFromEnum, eButtonId); }
 const char * GetControllerAxisTypeNameFromEnum(EVRControllerAxisType eAxisType)  override { return bridge::invoke<const char *>(flat->GetControllerAxisTypeNameFromEnum, eAxisType); }
 bool IsInputAvailable()  override { return bridge::invoke<bool>(flat->IsInputAvailable); }
 bool IsSteamVRDrawingControllers()  override { return bridge::invoke<bool>(flat->IsSteamVRDrawingControllers); }
 bool ShouldApplicationPause()  override { return bridge::invoke<bool>(flat->ShouldApplicationPause); }
 bool ShouldApplicationReduceRenderingWork()  override { return bridge::invoke<bool>(flat->ShouldApplicationReduceRenderingWork); }
 vr::EVRFirmwareError PerformFirmwareUpdate(vr::TrackedDeviceIndex_t unDeviceIndex)  override { return bridge::invoke<vr::EVRFirmwareError>(flat->PerformFirmwareUpdate, unDeviceIndex); }
 void AcknowledgeQuit_Exiting()  override { return bridge::invoke<void>(flat->AcknowledgeQuit_Exiting); }
 uint32_t GetAppContainerFilePaths(char * pchBuffer, uint32_t unBufferSize)  override { return bridge::invoke<uint32_t>(flat->GetAppContainerFilePaths, pchBuffer, unBufferSize); }
 const char * GetRuntimeVersion()  override { return bridge::invoke<const char *>(flat->GetRuntimeVersion); }
};
class IVRInputAdapter final : public IVRInput {
public:
 const ::VR_IVRInput_FnTable* const flat;
 explicit IVRInputAdapter(const ::VR_IVRInput_FnTable* t):flat(t){}
 EVRInputError SetActionManifestPath(const char * pchActionManifestPath)  override { return bridge::invoke<EVRInputError>(flat->SetActionManifestPath, pchActionManifestPath); }
 EVRInputError GetActionSetHandle(const char * pchActionSetName, VRActionSetHandle_t * pHandle)  override { return bridge::invoke<EVRInputError>(flat->GetActionSetHandle, pchActionSetName, pHandle); }
 EVRInputError GetActionHandle(const char * pchActionName, VRActionHandle_t * pHandle)  override { return bridge::invoke<EVRInputError>(flat->GetActionHandle, pchActionName, pHandle); }
 EVRInputError GetInputSourceHandle(const char * pchInputSourcePath, VRInputValueHandle_t * pHandle)  override { return bridge::invoke<EVRInputError>(flat->GetInputSourceHandle, pchInputSourcePath, pHandle); }
 EVRInputError UpdateActionState(VRActiveActionSet_t * pSets, uint32_t unSizeOfVRSelectedActionSet_t, uint32_t unSetCount)  override { return bridge::invoke<EVRInputError>(flat->UpdateActionState, pSets, unSizeOfVRSelectedActionSet_t, unSetCount); }
 EVRInputError GetDigitalActionData(VRActionHandle_t action, InputDigitalActionData_t * pActionData, uint32_t unActionDataSize, VRInputValueHandle_t ulRestrictToDevice)  override { return bridge::invoke<EVRInputError>(flat->GetDigitalActionData, action, pActionData, unActionDataSize, ulRestrictToDevice); }
 EVRInputError GetAnalogActionData(VRActionHandle_t action, InputAnalogActionData_t * pActionData, uint32_t unActionDataSize, VRInputValueHandle_t ulRestrictToDevice)  override { return bridge::invoke<EVRInputError>(flat->GetAnalogActionData, action, pActionData, unActionDataSize, ulRestrictToDevice); }
 EVRInputError GetPoseActionDataRelativeToNow(VRActionHandle_t action, ETrackingUniverseOrigin eOrigin, float fPredictedSecondsFromNow, InputPoseActionData_t * pActionData, uint32_t unActionDataSize, VRInputValueHandle_t ulRestrictToDevice)  override { return bridge::invoke<EVRInputError>(flat->GetPoseActionDataRelativeToNow, action, eOrigin, fPredictedSecondsFromNow, pActionData, unActionDataSize, ulRestrictToDevice); }
 EVRInputError GetPoseActionDataForNextFrame(VRActionHandle_t action, ETrackingUniverseOrigin eOrigin, InputPoseActionData_t * pActionData, uint32_t unActionDataSize, VRInputValueHandle_t ulRestrictToDevice)  override { return bridge::invoke<EVRInputError>(flat->GetPoseActionDataForNextFrame, action, eOrigin, pActionData, unActionDataSize, ulRestrictToDevice); }
 EVRInputError GetSkeletalActionData(VRActionHandle_t action, InputSkeletalActionData_t * pActionData, uint32_t unActionDataSize)  override { return bridge::invoke<EVRInputError>(flat->GetSkeletalActionData, action, pActionData, unActionDataSize); }
 EVRInputError GetDominantHand(ETrackedControllerRole * peDominantHand)  override { return bridge::invoke<EVRInputError>(flat->GetDominantHand, peDominantHand); }
 EVRInputError SetDominantHand(ETrackedControllerRole eDominantHand)  override { return bridge::invoke<EVRInputError>(flat->SetDominantHand, eDominantHand); }
 EVRInputError GetBoneCount(VRActionHandle_t action, uint32_t* pBoneCount)  override { return bridge::invoke<EVRInputError>(flat->GetBoneCount, action, pBoneCount); }
 EVRInputError GetBoneHierarchy(VRActionHandle_t action, BoneIndex_t* pParentIndices, uint32_t unIndexArayCount)  override { return bridge::invoke<EVRInputError>(flat->GetBoneHierarchy, action, pParentIndices, unIndexArayCount); }
 EVRInputError GetBoneName(VRActionHandle_t action, BoneIndex_t nBoneIndex, char* pchBoneName, uint32_t unNameBufferSize)  override { return bridge::invoke<EVRInputError>(flat->GetBoneName, action, nBoneIndex, pchBoneName, unNameBufferSize); }
 EVRInputError GetSkeletalReferenceTransforms(VRActionHandle_t action, EVRSkeletalTransformSpace eTransformSpace, EVRSkeletalReferencePose eReferencePose, VRBoneTransform_t * pTransformArray, uint32_t unTransformArrayCount)  override { return bridge::invoke<EVRInputError>(flat->GetSkeletalReferenceTransforms, action, eTransformSpace, eReferencePose, pTransformArray, unTransformArrayCount); }
 EVRInputError GetSkeletalTrackingLevel(VRActionHandle_t action, EVRSkeletalTrackingLevel* pSkeletalTrackingLevel)  override { return bridge::invoke<EVRInputError>(flat->GetSkeletalTrackingLevel, action, pSkeletalTrackingLevel); }
 EVRInputError GetSkeletalBoneData(VRActionHandle_t action, EVRSkeletalTransformSpace eTransformSpace, EVRSkeletalMotionRange eMotionRange, VRBoneTransform_t * pTransformArray, uint32_t unTransformArrayCount)  override { return bridge::invoke<EVRInputError>(flat->GetSkeletalBoneData, action, eTransformSpace, eMotionRange, pTransformArray, unTransformArrayCount); }
 EVRInputError GetSkeletalSummaryData(VRActionHandle_t action, EVRSummaryType eSummaryType, VRSkeletalSummaryData_t * pSkeletalSummaryData)  override { return bridge::invoke<EVRInputError>(flat->GetSkeletalSummaryData, action, eSummaryType, pSkeletalSummaryData); }
 EVRInputError GetSkeletalBoneDataCompressed(VRActionHandle_t action, EVRSkeletalMotionRange eMotionRange, void * pvCompressedData, uint32_t unCompressedSize, uint32_t * punRequiredCompressedSize)  override { return bridge::invoke<EVRInputError>(flat->GetSkeletalBoneDataCompressed, action, eMotionRange, pvCompressedData, unCompressedSize, punRequiredCompressedSize); }
 EVRInputError DecompressSkeletalBoneData(const void * pvCompressedBuffer, uint32_t unCompressedBufferSize, EVRSkeletalTransformSpace eTransformSpace, VRBoneTransform_t * pTransformArray, uint32_t unTransformArrayCount)  override { return bridge::invoke<EVRInputError>(flat->DecompressSkeletalBoneData, pvCompressedBuffer, unCompressedBufferSize, eTransformSpace, pTransformArray, unTransformArrayCount); }
 EVRInputError TriggerHapticVibrationAction(VRActionHandle_t action, float fStartSecondsFromNow, float fDurationSeconds, float fFrequency, float fAmplitude, VRInputValueHandle_t ulRestrictToDevice)  override { return bridge::invoke<EVRInputError>(flat->TriggerHapticVibrationAction, action, fStartSecondsFromNow, fDurationSeconds, fFrequency, fAmplitude, ulRestrictToDevice); }
 EVRInputError GetActionOrigins(VRActionSetHandle_t actionSetHandle, VRActionHandle_t digitalActionHandle, VRInputValueHandle_t * originsOut, uint32_t originOutCount)  override { return bridge::invoke<EVRInputError>(flat->GetActionOrigins, actionSetHandle, digitalActionHandle, originsOut, originOutCount); }
 EVRInputError GetOriginLocalizedName(VRInputValueHandle_t origin, char * pchNameArray, uint32_t unNameArraySize, int32_t unStringSectionsToInclude)  override { return bridge::invoke<EVRInputError>(flat->GetOriginLocalizedName, origin, pchNameArray, unNameArraySize, unStringSectionsToInclude); }
 EVRInputError GetOriginTrackedDeviceInfo(VRInputValueHandle_t origin, InputOriginInfo_t * pOriginInfo, uint32_t unOriginInfoSize)  override { return bridge::invoke<EVRInputError>(flat->GetOriginTrackedDeviceInfo, origin, pOriginInfo, unOriginInfoSize); }
 EVRInputError GetActionBindingInfo(VRActionHandle_t action, InputBindingInfo_t * pOriginInfo, uint32_t unBindingInfoSize, uint32_t unBindingInfoCount, uint32_t * punReturnedBindingInfoCount)  override { return bridge::invoke<EVRInputError>(flat->GetActionBindingInfo, action, pOriginInfo, unBindingInfoSize, unBindingInfoCount, punReturnedBindingInfoCount); }
 EVRInputError ShowActionOrigins(VRActionSetHandle_t actionSetHandle, VRActionHandle_t ulActionHandle)  override { return bridge::invoke<EVRInputError>(flat->ShowActionOrigins, actionSetHandle, ulActionHandle); }
 EVRInputError ShowBindingsForActionSet(VRActiveActionSet_t * pSets, uint32_t unSizeOfVRSelectedActionSet_t, uint32_t unSetCount, VRInputValueHandle_t originToHighlight)  override { return bridge::invoke<EVRInputError>(flat->ShowBindingsForActionSet, pSets, unSizeOfVRSelectedActionSet_t, unSetCount, originToHighlight); }
 EVRInputError GetComponentStateForBinding(const char * pchRenderModelName, const char * pchComponentName, const InputBindingInfo_t * pOriginInfo, uint32_t unBindingInfoSize, uint32_t unBindingInfoCount, vr::RenderModel_ComponentState_t * pComponentState)  override { return bridge::invoke<EVRInputError>(flat->GetComponentStateForBinding, pchRenderModelName, pchComponentName, pOriginInfo, unBindingInfoSize, unBindingInfoCount, pComponentState); }
 bool IsUsingLegacyInput()  override { return bridge::invoke<bool>(flat->IsUsingLegacyInput); }
 EVRInputError OpenBindingUI(const char* pchAppKey, VRActionSetHandle_t ulActionSetHandle, VRInputValueHandle_t ulDeviceHandle, bool bShowOnDesktop)  override { return bridge::invoke<EVRInputError>(flat->OpenBindingUI, pchAppKey, ulActionSetHandle, ulDeviceHandle, bShowOnDesktop); }
 EVRInputError GetBindingVariant(vr::VRInputValueHandle_t ulDevicePath, char * pchVariantArray, uint32_t unVariantArraySize)  override { return bridge::invoke<EVRInputError>(flat->GetBindingVariant, ulDevicePath, pchVariantArray, unVariantArraySize); }
};
class IVRCompositorAdapter final : public IVRCompositor {
public:
 const ::VR_IVRCompositor_FnTable* const flat;
 explicit IVRCompositorAdapter(const ::VR_IVRCompositor_FnTable* t):flat(t){}
 void SetTrackingSpace(ETrackingUniverseOrigin eOrigin)  override { return bridge::invoke<void>(flat->SetTrackingSpace, eOrigin); }
 ETrackingUniverseOrigin GetTrackingSpace()  override { return bridge::invoke<ETrackingUniverseOrigin>(flat->GetTrackingSpace); }
 EVRCompositorError WaitGetPoses(TrackedDevicePose_t* pRenderPoseArray, uint32_t unRenderPoseArrayCount, TrackedDevicePose_t* pGamePoseArray, uint32_t unGamePoseArrayCount)  override { return bridge::invoke<EVRCompositorError>(flat->WaitGetPoses, pRenderPoseArray, unRenderPoseArrayCount, pGamePoseArray, unGamePoseArrayCount); }
 EVRCompositorError GetLastPoses(TrackedDevicePose_t* pRenderPoseArray, uint32_t unRenderPoseArrayCount, TrackedDevicePose_t* pGamePoseArray, uint32_t unGamePoseArrayCount)  override { return bridge::invoke<EVRCompositorError>(flat->GetLastPoses, pRenderPoseArray, unRenderPoseArrayCount, pGamePoseArray, unGamePoseArrayCount); }
 EVRCompositorError GetLastPoseForTrackedDeviceIndex(TrackedDeviceIndex_t unDeviceIndex, TrackedDevicePose_t * pOutputPose, TrackedDevicePose_t * pOutputGamePose)  override { return bridge::invoke<EVRCompositorError>(flat->GetLastPoseForTrackedDeviceIndex, unDeviceIndex, pOutputPose, pOutputGamePose); }
 EVRCompositorError Submit(EVREye eEye, const Texture_t * pTexture, const VRTextureBounds_t* pBounds, EVRSubmitFlags nSubmitFlags)  override { return bridge::invoke<EVRCompositorError>(flat->Submit, eEye, pTexture, pBounds, nSubmitFlags); }
 void ClearLastSubmittedFrame()  override { return bridge::invoke<void>(flat->ClearLastSubmittedFrame); }
 void PostPresentHandoff()  override { return bridge::invoke<void>(flat->PostPresentHandoff); }
 bool GetFrameTiming(Compositor_FrameTiming * pTiming, uint32_t unFramesAgo)  override { return bridge::invoke<bool>(flat->GetFrameTiming, pTiming, unFramesAgo); }
 uint32_t GetFrameTimings(Compositor_FrameTiming * pTiming, uint32_t nFrames)  override { return bridge::invoke<uint32_t>(flat->GetFrameTimings, pTiming, nFrames); }
 float GetFrameTimeRemaining()  override { return bridge::invoke<float>(flat->GetFrameTimeRemaining); }
 void GetCumulativeStats(Compositor_CumulativeStats * pStats, uint32_t nStatsSizeInBytes)  override { return bridge::invoke<void>(flat->GetCumulativeStats, pStats, nStatsSizeInBytes); }
 void FadeToColor(float fSeconds, float fRed, float fGreen, float fBlue, float fAlpha, bool bBackground)  override { return bridge::invoke<void>(flat->FadeToColor, fSeconds, fRed, fGreen, fBlue, fAlpha, bBackground); }
 HmdColor_t GetCurrentFadeColor(bool bBackground)  override { return bridge::invoke<HmdColor_t>(flat->GetCurrentFadeColor, bBackground); }
 void FadeGrid(float fSeconds, bool bFadeIn)  override { return bridge::invoke<void>(flat->FadeGrid, fSeconds, bFadeIn); }
 float GetCurrentGridAlpha()  override { return bridge::invoke<float>(flat->GetCurrentGridAlpha); }
 EVRCompositorError SetSkyboxOverride(const Texture_t * pTextures, uint32_t unTextureCount)  override { return bridge::invoke<EVRCompositorError>(flat->SetSkyboxOverride, pTextures, unTextureCount); }
 void ClearSkyboxOverride()  override { return bridge::invoke<void>(flat->ClearSkyboxOverride); }
 void CompositorBringToFront()  override { return bridge::invoke<void>(flat->CompositorBringToFront); }
 void CompositorGoToBack()  override { return bridge::invoke<void>(flat->CompositorGoToBack); }
 void CompositorQuit()  override { return bridge::invoke<void>(flat->CompositorQuit); }
 bool IsFullscreen()  override { return bridge::invoke<bool>(flat->IsFullscreen); }
 uint32_t GetCurrentSceneFocusProcess()  override { return bridge::invoke<uint32_t>(flat->GetCurrentSceneFocusProcess); }
 uint32_t GetLastFrameRenderer()  override { return bridge::invoke<uint32_t>(flat->GetLastFrameRenderer); }
 bool CanRenderScene()  override { return bridge::invoke<bool>(flat->CanRenderScene); }
 void ShowMirrorWindow()  override { return bridge::invoke<void>(flat->ShowMirrorWindow); }
 void HideMirrorWindow()  override { return bridge::invoke<void>(flat->HideMirrorWindow); }
 bool IsMirrorWindowVisible()  override { return bridge::invoke<bool>(flat->IsMirrorWindowVisible); }
 void CompositorDumpImages()  override { return bridge::invoke<void>(flat->CompositorDumpImages); }
 bool ShouldAppRenderWithLowResources()  override { return bridge::invoke<bool>(flat->ShouldAppRenderWithLowResources); }
 void ForceInterleavedReprojectionOn(bool bOverride)  override { return bridge::invoke<void>(flat->ForceInterleavedReprojectionOn, bOverride); }
 void ForceReconnectProcess()  override { return bridge::invoke<void>(flat->ForceReconnectProcess); }
 void SuspendRendering(bool bSuspend)  override { return bridge::invoke<void>(flat->SuspendRendering, bSuspend); }
 vr::EVRCompositorError GetMirrorTextureD3D11(vr::EVREye eEye, void * pD3D11DeviceOrResource, void ** ppD3D11ShaderResourceView)  override { return bridge::invoke<vr::EVRCompositorError>(flat->GetMirrorTextureD3D11, eEye, pD3D11DeviceOrResource, ppD3D11ShaderResourceView); }
 void ReleaseMirrorTextureD3D11(void * pD3D11ShaderResourceView)  override { return bridge::invoke<void>(flat->ReleaseMirrorTextureD3D11, pD3D11ShaderResourceView); }
 vr::EVRCompositorError GetMirrorTextureGL(vr::EVREye eEye, vr::glUInt_t * pglTextureId, vr::glSharedTextureHandle_t * pglSharedTextureHandle)  override { return bridge::invoke<vr::EVRCompositorError>(flat->GetMirrorTextureGL, eEye, pglTextureId, pglSharedTextureHandle); }
 bool ReleaseSharedGLTexture(vr::glUInt_t glTextureId, vr::glSharedTextureHandle_t glSharedTextureHandle)  override { return bridge::invoke<bool>(flat->ReleaseSharedGLTexture, glTextureId, glSharedTextureHandle); }
 void LockGLSharedTextureForAccess(vr::glSharedTextureHandle_t glSharedTextureHandle)  override { return bridge::invoke<void>(flat->LockGLSharedTextureForAccess, glSharedTextureHandle); }
 void UnlockGLSharedTextureForAccess(vr::glSharedTextureHandle_t glSharedTextureHandle)  override { return bridge::invoke<void>(flat->UnlockGLSharedTextureForAccess, glSharedTextureHandle); }
 uint32_t GetVulkanInstanceExtensionsRequired(char * pchValue, uint32_t unBufferSize)  override { return bridge::invoke<uint32_t>(flat->GetVulkanInstanceExtensionsRequired, pchValue, unBufferSize); }
 uint32_t GetVulkanDeviceExtensionsRequired(VkPhysicalDevice_T * pPhysicalDevice, char * pchValue, uint32_t unBufferSize)  override { return bridge::invoke<uint32_t>(flat->GetVulkanDeviceExtensionsRequired, pPhysicalDevice, pchValue, unBufferSize); }
 void SetExplicitTimingMode(EVRCompositorTimingMode eTimingMode)  override { return bridge::invoke<void>(flat->SetExplicitTimingMode, eTimingMode); }
 EVRCompositorError SubmitExplicitTimingData()  override { return bridge::invoke<EVRCompositorError>(flat->SubmitExplicitTimingData); }
 bool IsMotionSmoothingEnabled()  override { return bridge::invoke<bool>(flat->IsMotionSmoothingEnabled); }
 bool IsMotionSmoothingSupported()  override { return bridge::invoke<bool>(flat->IsMotionSmoothingSupported); }
 bool IsCurrentSceneFocusAppLoading()  override { return bridge::invoke<bool>(flat->IsCurrentSceneFocusAppLoading); }
 EVRCompositorError SetStageOverride_Async(const char * pchRenderModelPath, const HmdMatrix34_t * pTransform, const Compositor_StageRenderSettings * pRenderSettings, uint32_t nSizeOfRenderSettings)  override { return bridge::invoke<EVRCompositorError>(flat->SetStageOverride_Async, pchRenderModelPath, pTransform, pRenderSettings, nSizeOfRenderSettings); }
 void ClearStageOverride()  override { return bridge::invoke<void>(flat->ClearStageOverride); }
 bool GetCompositorBenchmarkResults(Compositor_BenchmarkResults * pBenchmarkResults, uint32_t nSizeOfBenchmarkResults)  override { return bridge::invoke<bool>(flat->GetCompositorBenchmarkResults, pBenchmarkResults, nSizeOfBenchmarkResults); }
 EVRCompositorError GetLastPosePredictionIDs(uint32_t * pRenderPosePredictionID, uint32_t * pGamePosePredictionID)  override { return bridge::invoke<EVRCompositorError>(flat->GetLastPosePredictionIDs, pRenderPosePredictionID, pGamePosePredictionID); }
 EVRCompositorError GetPosesForFrame(uint32_t unPosePredictionID, TrackedDevicePose_t* pPoseArray, uint32_t unPoseArrayCount)  override { return bridge::invoke<EVRCompositorError>(flat->GetPosesForFrame, unPosePredictionID, pPoseArray, unPoseArrayCount); }
};
class IVROverlayAdapter final : public IVROverlay {
public:
 const ::VR_IVROverlay_FnTable* const flat;
 explicit IVROverlayAdapter(const ::VR_IVROverlay_FnTable* t):flat(t){}
 EVROverlayError FindOverlay(const char * pchOverlayKey, VROverlayHandle_t * pOverlayHandle)  override { return bridge::invoke<EVROverlayError>(flat->FindOverlay, pchOverlayKey, pOverlayHandle); }
 EVROverlayError CreateOverlay(const char * pchOverlayKey, const char * pchOverlayName, VROverlayHandle_t * pOverlayHandle)  override { return bridge::invoke<EVROverlayError>(flat->CreateOverlay, pchOverlayKey, pchOverlayName, pOverlayHandle); }
 EVROverlayError DestroyOverlay(VROverlayHandle_t ulOverlayHandle)  override { return bridge::invoke<EVROverlayError>(flat->DestroyOverlay, ulOverlayHandle); }
 uint32_t GetOverlayKey(VROverlayHandle_t ulOverlayHandle, char * pchValue, uint32_t unBufferSize, EVROverlayError * pError)  override { return bridge::invoke<uint32_t>(flat->GetOverlayKey, ulOverlayHandle, pchValue, unBufferSize, pError); }
 uint32_t GetOverlayName(VROverlayHandle_t ulOverlayHandle, char * pchValue, uint32_t unBufferSize, EVROverlayError * pError)  override { return bridge::invoke<uint32_t>(flat->GetOverlayName, ulOverlayHandle, pchValue, unBufferSize, pError); }
 EVROverlayError SetOverlayName(VROverlayHandle_t ulOverlayHandle, const char * pchName)  override { return bridge::invoke<EVROverlayError>(flat->SetOverlayName, ulOverlayHandle, pchName); }
 EVROverlayError GetOverlayImageData(VROverlayHandle_t ulOverlayHandle, void * pvBuffer, uint32_t unBufferSize, uint32_t * punWidth, uint32_t * punHeight)  override { return bridge::invoke<EVROverlayError>(flat->GetOverlayImageData, ulOverlayHandle, pvBuffer, unBufferSize, punWidth, punHeight); }
 const char * GetOverlayErrorNameFromEnum(EVROverlayError error)  override { return bridge::invoke<const char *>(flat->GetOverlayErrorNameFromEnum, error); }
 EVROverlayError SetOverlayRenderingPid(VROverlayHandle_t ulOverlayHandle, uint32_t unPID)  override { return bridge::invoke<EVROverlayError>(flat->SetOverlayRenderingPid, ulOverlayHandle, unPID); }
 uint32_t GetOverlayRenderingPid(VROverlayHandle_t ulOverlayHandle)  override { return bridge::invoke<uint32_t>(flat->GetOverlayRenderingPid, ulOverlayHandle); }
 EVROverlayError SetOverlayFlag(VROverlayHandle_t ulOverlayHandle, VROverlayFlags eOverlayFlag, bool bEnabled)  override { return bridge::invoke<EVROverlayError>(flat->SetOverlayFlag, ulOverlayHandle, eOverlayFlag, bEnabled); }
 EVROverlayError GetOverlayFlag(VROverlayHandle_t ulOverlayHandle, VROverlayFlags eOverlayFlag, bool * pbEnabled)  override { return bridge::invoke<EVROverlayError>(flat->GetOverlayFlag, ulOverlayHandle, eOverlayFlag, pbEnabled); }
 EVROverlayError GetOverlayFlags(VROverlayHandle_t ulOverlayHandle, uint32_t * pFlags)  override { return bridge::invoke<EVROverlayError>(flat->GetOverlayFlags, ulOverlayHandle, pFlags); }
 EVROverlayError SetOverlayColor(VROverlayHandle_t ulOverlayHandle, float fRed, float fGreen, float fBlue)  override { return bridge::invoke<EVROverlayError>(flat->SetOverlayColor, ulOverlayHandle, fRed, fGreen, fBlue); }
 EVROverlayError GetOverlayColor(VROverlayHandle_t ulOverlayHandle, float * pfRed, float * pfGreen, float * pfBlue)  override { return bridge::invoke<EVROverlayError>(flat->GetOverlayColor, ulOverlayHandle, pfRed, pfGreen, pfBlue); }
 EVROverlayError SetOverlayAlpha(VROverlayHandle_t ulOverlayHandle, float fAlpha)  override { return bridge::invoke<EVROverlayError>(flat->SetOverlayAlpha, ulOverlayHandle, fAlpha); }
 EVROverlayError GetOverlayAlpha(VROverlayHandle_t ulOverlayHandle, float * pfAlpha)  override { return bridge::invoke<EVROverlayError>(flat->GetOverlayAlpha, ulOverlayHandle, pfAlpha); }
 EVROverlayError SetOverlayTexelAspect(VROverlayHandle_t ulOverlayHandle, float fTexelAspect)  override { return bridge::invoke<EVROverlayError>(flat->SetOverlayTexelAspect, ulOverlayHandle, fTexelAspect); }
 EVROverlayError GetOverlayTexelAspect(VROverlayHandle_t ulOverlayHandle, float * pfTexelAspect)  override { return bridge::invoke<EVROverlayError>(flat->GetOverlayTexelAspect, ulOverlayHandle, pfTexelAspect); }
 EVROverlayError SetOverlaySortOrder(VROverlayHandle_t ulOverlayHandle, uint32_t unSortOrder)  override { return bridge::invoke<EVROverlayError>(flat->SetOverlaySortOrder, ulOverlayHandle, unSortOrder); }
 EVROverlayError GetOverlaySortOrder(VROverlayHandle_t ulOverlayHandle, uint32_t * punSortOrder)  override { return bridge::invoke<EVROverlayError>(flat->GetOverlaySortOrder, ulOverlayHandle, punSortOrder); }
 EVROverlayError SetOverlayWidthInMeters(VROverlayHandle_t ulOverlayHandle, float fWidthInMeters)  override { return bridge::invoke<EVROverlayError>(flat->SetOverlayWidthInMeters, ulOverlayHandle, fWidthInMeters); }
 EVROverlayError GetOverlayWidthInMeters(VROverlayHandle_t ulOverlayHandle, float * pfWidthInMeters)  override { return bridge::invoke<EVROverlayError>(flat->GetOverlayWidthInMeters, ulOverlayHandle, pfWidthInMeters); }
 EVROverlayError SetOverlayCurvature(VROverlayHandle_t ulOverlayHandle, float fCurvature)  override { return bridge::invoke<EVROverlayError>(flat->SetOverlayCurvature, ulOverlayHandle, fCurvature); }
 EVROverlayError GetOverlayCurvature(VROverlayHandle_t ulOverlayHandle, float * pfCurvature)  override { return bridge::invoke<EVROverlayError>(flat->GetOverlayCurvature, ulOverlayHandle, pfCurvature); }
 EVROverlayError SetOverlayTextureColorSpace(VROverlayHandle_t ulOverlayHandle, EColorSpace eTextureColorSpace)  override { return bridge::invoke<EVROverlayError>(flat->SetOverlayTextureColorSpace, ulOverlayHandle, eTextureColorSpace); }
 EVROverlayError GetOverlayTextureColorSpace(VROverlayHandle_t ulOverlayHandle, EColorSpace * peTextureColorSpace)  override { return bridge::invoke<EVROverlayError>(flat->GetOverlayTextureColorSpace, ulOverlayHandle, peTextureColorSpace); }
 EVROverlayError SetOverlayTextureBounds(VROverlayHandle_t ulOverlayHandle, const VRTextureBounds_t * pOverlayTextureBounds)  override { return bridge::invoke<EVROverlayError>(flat->SetOverlayTextureBounds, ulOverlayHandle, pOverlayTextureBounds); }
 EVROverlayError GetOverlayTextureBounds(VROverlayHandle_t ulOverlayHandle, VRTextureBounds_t * pOverlayTextureBounds)  override { return bridge::invoke<EVROverlayError>(flat->GetOverlayTextureBounds, ulOverlayHandle, pOverlayTextureBounds); }
 EVROverlayError GetOverlayTransformType(VROverlayHandle_t ulOverlayHandle, VROverlayTransformType * peTransformType)  override { return bridge::invoke<EVROverlayError>(flat->GetOverlayTransformType, ulOverlayHandle, peTransformType); }
 EVROverlayError SetOverlayTransformAbsolute(VROverlayHandle_t ulOverlayHandle, ETrackingUniverseOrigin eTrackingOrigin, const HmdMatrix34_t * pmatTrackingOriginToOverlayTransform)  override { return bridge::invoke<EVROverlayError>(flat->SetOverlayTransformAbsolute, ulOverlayHandle, eTrackingOrigin, pmatTrackingOriginToOverlayTransform); }
 EVROverlayError GetOverlayTransformAbsolute(VROverlayHandle_t ulOverlayHandle, ETrackingUniverseOrigin * peTrackingOrigin, HmdMatrix34_t * pmatTrackingOriginToOverlayTransform)  override { return bridge::invoke<EVROverlayError>(flat->GetOverlayTransformAbsolute, ulOverlayHandle, peTrackingOrigin, pmatTrackingOriginToOverlayTransform); }
 EVROverlayError SetOverlayTransformTrackedDeviceRelative(VROverlayHandle_t ulOverlayHandle, TrackedDeviceIndex_t unTrackedDevice, const HmdMatrix34_t * pmatTrackedDeviceToOverlayTransform)  override { return bridge::invoke<EVROverlayError>(flat->SetOverlayTransformTrackedDeviceRelative, ulOverlayHandle, unTrackedDevice, pmatTrackedDeviceToOverlayTransform); }
 EVROverlayError GetOverlayTransformTrackedDeviceRelative(VROverlayHandle_t ulOverlayHandle, TrackedDeviceIndex_t * punTrackedDevice, HmdMatrix34_t * pmatTrackedDeviceToOverlayTransform)  override { return bridge::invoke<EVROverlayError>(flat->GetOverlayTransformTrackedDeviceRelative, ulOverlayHandle, punTrackedDevice, pmatTrackedDeviceToOverlayTransform); }
 EVROverlayError SetOverlayTransformTrackedDeviceComponent(VROverlayHandle_t ulOverlayHandle, TrackedDeviceIndex_t unDeviceIndex, const char * pchComponentName)  override { return bridge::invoke<EVROverlayError>(flat->SetOverlayTransformTrackedDeviceComponent, ulOverlayHandle, unDeviceIndex, pchComponentName); }
 EVROverlayError GetOverlayTransformTrackedDeviceComponent(VROverlayHandle_t ulOverlayHandle, TrackedDeviceIndex_t * punDeviceIndex, char * pchComponentName, uint32_t unComponentNameSize)  override { return bridge::invoke<EVROverlayError>(flat->GetOverlayTransformTrackedDeviceComponent, ulOverlayHandle, punDeviceIndex, pchComponentName, unComponentNameSize); }
 vr::EVROverlayError GetOverlayTransformOverlayRelative(VROverlayHandle_t ulOverlayHandle, VROverlayHandle_t * ulOverlayHandleParent, HmdMatrix34_t * pmatParentOverlayToOverlayTransform)  override { return bridge::invoke<vr::EVROverlayError>(flat->GetOverlayTransformOverlayRelative, ulOverlayHandle, ulOverlayHandleParent, pmatParentOverlayToOverlayTransform); }
 vr::EVROverlayError SetOverlayTransformOverlayRelative(VROverlayHandle_t ulOverlayHandle, VROverlayHandle_t ulOverlayHandleParent, const HmdMatrix34_t * pmatParentOverlayToOverlayTransform)  override { return bridge::invoke<vr::EVROverlayError>(flat->SetOverlayTransformOverlayRelative, ulOverlayHandle, ulOverlayHandleParent, pmatParentOverlayToOverlayTransform); }
 EVROverlayError SetOverlayTransformCursor(VROverlayHandle_t ulCursorOverlayHandle, const HmdVector2_t * pvHotspot)  override { return bridge::invoke<EVROverlayError>(flat->SetOverlayTransformCursor, ulCursorOverlayHandle, pvHotspot); }
 vr::EVROverlayError GetOverlayTransformCursor(VROverlayHandle_t ulOverlayHandle, HmdVector2_t * pvHotspot)  override { return bridge::invoke<vr::EVROverlayError>(flat->GetOverlayTransformCursor, ulOverlayHandle, pvHotspot); }
 EVROverlayError ShowOverlay(VROverlayHandle_t ulOverlayHandle)  override { return bridge::invoke<EVROverlayError>(flat->ShowOverlay, ulOverlayHandle); }
 EVROverlayError HideOverlay(VROverlayHandle_t ulOverlayHandle)  override { return bridge::invoke<EVROverlayError>(flat->HideOverlay, ulOverlayHandle); }
 bool IsOverlayVisible(VROverlayHandle_t ulOverlayHandle)  override { return bridge::invoke<bool>(flat->IsOverlayVisible, ulOverlayHandle); }
 EVROverlayError GetTransformForOverlayCoordinates(VROverlayHandle_t ulOverlayHandle, ETrackingUniverseOrigin eTrackingOrigin, HmdVector2_t coordinatesInOverlay, HmdMatrix34_t * pmatTransform)  override { return bridge::invoke<EVROverlayError>(flat->GetTransformForOverlayCoordinates, ulOverlayHandle, eTrackingOrigin, coordinatesInOverlay, pmatTransform); }
 bool PollNextOverlayEvent(VROverlayHandle_t ulOverlayHandle, VREvent_t * pEvent, uint32_t uncbVREvent)  override { return bridge::invoke<bool>(flat->PollNextOverlayEvent, ulOverlayHandle, pEvent, uncbVREvent); }
 EVROverlayError GetOverlayInputMethod(VROverlayHandle_t ulOverlayHandle, VROverlayInputMethod * peInputMethod)  override { return bridge::invoke<EVROverlayError>(flat->GetOverlayInputMethod, ulOverlayHandle, peInputMethod); }
 EVROverlayError SetOverlayInputMethod(VROverlayHandle_t ulOverlayHandle, VROverlayInputMethod eInputMethod)  override { return bridge::invoke<EVROverlayError>(flat->SetOverlayInputMethod, ulOverlayHandle, eInputMethod); }
 EVROverlayError GetOverlayMouseScale(VROverlayHandle_t ulOverlayHandle, HmdVector2_t * pvecMouseScale)  override { return bridge::invoke<EVROverlayError>(flat->GetOverlayMouseScale, ulOverlayHandle, pvecMouseScale); }
 EVROverlayError SetOverlayMouseScale(VROverlayHandle_t ulOverlayHandle, const HmdVector2_t * pvecMouseScale)  override { return bridge::invoke<EVROverlayError>(flat->SetOverlayMouseScale, ulOverlayHandle, pvecMouseScale); }
 bool ComputeOverlayIntersection(VROverlayHandle_t ulOverlayHandle, const VROverlayIntersectionParams_t * pParams, VROverlayIntersectionResults_t * pResults)  override { return bridge::invoke<bool>(flat->ComputeOverlayIntersection, ulOverlayHandle, pParams, pResults); }
 bool IsHoverTargetOverlay(VROverlayHandle_t ulOverlayHandle)  override { return bridge::invoke<bool>(flat->IsHoverTargetOverlay, ulOverlayHandle); }
 EVROverlayError SetOverlayIntersectionMask(VROverlayHandle_t ulOverlayHandle, VROverlayIntersectionMaskPrimitive_t * pMaskPrimitives, uint32_t unNumMaskPrimitives, uint32_t unPrimitiveSize)  override { return bridge::invoke<EVROverlayError>(flat->SetOverlayIntersectionMask, ulOverlayHandle, pMaskPrimitives, unNumMaskPrimitives, unPrimitiveSize); }
 EVROverlayError TriggerLaserMouseHapticVibration(VROverlayHandle_t ulOverlayHandle, float fDurationSeconds, float fFrequency, float fAmplitude)  override { return bridge::invoke<EVROverlayError>(flat->TriggerLaserMouseHapticVibration, ulOverlayHandle, fDurationSeconds, fFrequency, fAmplitude); }
 EVROverlayError SetOverlayCursor(VROverlayHandle_t ulOverlayHandle, VROverlayHandle_t ulCursorHandle)  override { return bridge::invoke<EVROverlayError>(flat->SetOverlayCursor, ulOverlayHandle, ulCursorHandle); }
 EVROverlayError SetOverlayCursorPositionOverride(VROverlayHandle_t ulOverlayHandle, const HmdVector2_t * pvCursor)  override { return bridge::invoke<EVROverlayError>(flat->SetOverlayCursorPositionOverride, ulOverlayHandle, pvCursor); }
 EVROverlayError ClearOverlayCursorPositionOverride(VROverlayHandle_t ulOverlayHandle)  override { return bridge::invoke<EVROverlayError>(flat->ClearOverlayCursorPositionOverride, ulOverlayHandle); }
 EVROverlayError SetOverlayTexture(VROverlayHandle_t ulOverlayHandle, const Texture_t * pTexture)  override { return bridge::invoke<EVROverlayError>(flat->SetOverlayTexture, ulOverlayHandle, pTexture); }
 EVROverlayError ClearOverlayTexture(VROverlayHandle_t ulOverlayHandle)  override { return bridge::invoke<EVROverlayError>(flat->ClearOverlayTexture, ulOverlayHandle); }
 EVROverlayError SetOverlayRaw(VROverlayHandle_t ulOverlayHandle, void * pvBuffer, uint32_t unWidth, uint32_t unHeight, uint32_t unBytesPerPixel)  override { return bridge::invoke<EVROverlayError>(flat->SetOverlayRaw, ulOverlayHandle, pvBuffer, unWidth, unHeight, unBytesPerPixel); }
 EVROverlayError SetOverlayFromFile(VROverlayHandle_t ulOverlayHandle, const char * pchFilePath)  override { return bridge::invoke<EVROverlayError>(flat->SetOverlayFromFile, ulOverlayHandle, pchFilePath); }
 EVROverlayError GetOverlayTexture(VROverlayHandle_t ulOverlayHandle, void ** pNativeTextureHandle, void * pNativeTextureRef, uint32_t * pWidth, uint32_t * pHeight, uint32_t * pNativeFormat, ETextureType * pAPIType, EColorSpace * pColorSpace, VRTextureBounds_t * pTextureBounds)  override { return bridge::invoke<EVROverlayError>(flat->GetOverlayTexture, ulOverlayHandle, pNativeTextureHandle, pNativeTextureRef, pWidth, pHeight, pNativeFormat, pAPIType, pColorSpace, pTextureBounds); }
 EVROverlayError ReleaseNativeOverlayHandle(VROverlayHandle_t ulOverlayHandle, void * pNativeTextureHandle)  override { return bridge::invoke<EVROverlayError>(flat->ReleaseNativeOverlayHandle, ulOverlayHandle, pNativeTextureHandle); }
 EVROverlayError GetOverlayTextureSize(VROverlayHandle_t ulOverlayHandle, uint32_t * pWidth, uint32_t * pHeight)  override { return bridge::invoke<EVROverlayError>(flat->GetOverlayTextureSize, ulOverlayHandle, pWidth, pHeight); }
 EVROverlayError CreateDashboardOverlay(const char * pchOverlayKey, const char * pchOverlayFriendlyName, VROverlayHandle_t * pMainHandle, VROverlayHandle_t * pThumbnailHandle)  override { return bridge::invoke<EVROverlayError>(flat->CreateDashboardOverlay, pchOverlayKey, pchOverlayFriendlyName, pMainHandle, pThumbnailHandle); }
 bool IsDashboardVisible()  override { return bridge::invoke<bool>(flat->IsDashboardVisible); }
 bool IsActiveDashboardOverlay(VROverlayHandle_t ulOverlayHandle)  override { return bridge::invoke<bool>(flat->IsActiveDashboardOverlay, ulOverlayHandle); }
 EVROverlayError SetDashboardOverlaySceneProcess(VROverlayHandle_t ulOverlayHandle, uint32_t unProcessId)  override { return bridge::invoke<EVROverlayError>(flat->SetDashboardOverlaySceneProcess, ulOverlayHandle, unProcessId); }
 EVROverlayError GetDashboardOverlaySceneProcess(VROverlayHandle_t ulOverlayHandle, uint32_t * punProcessId)  override { return bridge::invoke<EVROverlayError>(flat->GetDashboardOverlaySceneProcess, ulOverlayHandle, punProcessId); }
 void ShowDashboard(const char * pchOverlayToShow)  override { return bridge::invoke<void>(flat->ShowDashboard, pchOverlayToShow); }
 vr::TrackedDeviceIndex_t GetPrimaryDashboardDevice()  override { return bridge::invoke<vr::TrackedDeviceIndex_t>(flat->GetPrimaryDashboardDevice); }
 EVROverlayError ShowKeyboard(EGamepadTextInputMode eInputMode, EGamepadTextInputLineMode eLineInputMode, uint32_t unFlags, const char * pchDescription, uint32_t unCharMax, const char * pchExistingText, uint64_t uUserValue)  override { return bridge::invoke<EVROverlayError>(flat->ShowKeyboard, eInputMode, eLineInputMode, unFlags, pchDescription, unCharMax, pchExistingText, uUserValue); }
 EVROverlayError ShowKeyboardForOverlay(VROverlayHandle_t ulOverlayHandle, EGamepadTextInputMode eInputMode, EGamepadTextInputLineMode eLineInputMode, uint32_t unFlags, const char * pchDescription, uint32_t unCharMax, const char * pchExistingText, uint64_t uUserValue)  override { return bridge::invoke<EVROverlayError>(flat->ShowKeyboardForOverlay, ulOverlayHandle, eInputMode, eLineInputMode, unFlags, pchDescription, unCharMax, pchExistingText, uUserValue); }
 uint32_t GetKeyboardText(char * pchText, uint32_t cchText)  override { return bridge::invoke<uint32_t>(flat->GetKeyboardText, pchText, cchText); }
 void HideKeyboard()  override { return bridge::invoke<void>(flat->HideKeyboard); }
 void SetKeyboardTransformAbsolute(ETrackingUniverseOrigin eTrackingOrigin, const HmdMatrix34_t * pmatTrackingOriginToKeyboardTransform)  override { return bridge::invoke<void>(flat->SetKeyboardTransformAbsolute, eTrackingOrigin, pmatTrackingOriginToKeyboardTransform); }
 void SetKeyboardPositionForOverlay(VROverlayHandle_t ulOverlayHandle, HmdRect2_t avoidRect)  override { return bridge::invoke<void>(flat->SetKeyboardPositionForOverlay, ulOverlayHandle, avoidRect); }
 VRMessageOverlayResponse ShowMessageOverlay(const char* pchText, const char* pchCaption, const char* pchButton0Text, const char* pchButton1Text, const char* pchButton2Text, const char* pchButton3Text)  override { return bridge::invoke<VRMessageOverlayResponse>(flat->ShowMessageOverlay, pchText, pchCaption, pchButton0Text, pchButton1Text, pchButton2Text, pchButton3Text); }
 void CloseMessageOverlay()  override { return bridge::invoke<void>(flat->CloseMessageOverlay); }
};
class IVRRenderModelsAdapter final : public IVRRenderModels {
public:
 const ::VR_IVRRenderModels_FnTable* const flat;
 explicit IVRRenderModelsAdapter(const ::VR_IVRRenderModels_FnTable* t):flat(t){}
 EVRRenderModelError LoadRenderModel_Async(const char * pchRenderModelName, RenderModel_t ** ppRenderModel)  override { return bridge::invoke<EVRRenderModelError>(flat->LoadRenderModel_Async, pchRenderModelName, ppRenderModel); }
 void FreeRenderModel(RenderModel_t * pRenderModel)  override { return bridge::invoke<void>(flat->FreeRenderModel, pRenderModel); }
 EVRRenderModelError LoadTexture_Async(TextureID_t textureId, RenderModel_TextureMap_t ** ppTexture)  override { return bridge::invoke<EVRRenderModelError>(flat->LoadTexture_Async, textureId, ppTexture); }
 void FreeTexture(RenderModel_TextureMap_t * pTexture)  override { return bridge::invoke<void>(flat->FreeTexture, pTexture); }
 EVRRenderModelError LoadTextureD3D11_Async(TextureID_t textureId, void * pD3D11Device, void ** ppD3D11Texture2D)  override { return bridge::invoke<EVRRenderModelError>(flat->LoadTextureD3D11_Async, textureId, pD3D11Device, ppD3D11Texture2D); }
 EVRRenderModelError LoadIntoTextureD3D11_Async(TextureID_t textureId, void * pDstTexture)  override { return bridge::invoke<EVRRenderModelError>(flat->LoadIntoTextureD3D11_Async, textureId, pDstTexture); }
 void FreeTextureD3D11(void * pD3D11Texture2D)  override { return bridge::invoke<void>(flat->FreeTextureD3D11, pD3D11Texture2D); }
 uint32_t GetRenderModelName(uint32_t unRenderModelIndex, char * pchRenderModelName, uint32_t unRenderModelNameLen)  override { return bridge::invoke<uint32_t>(flat->GetRenderModelName, unRenderModelIndex, pchRenderModelName, unRenderModelNameLen); }
 uint32_t GetRenderModelCount()  override { return bridge::invoke<uint32_t>(flat->GetRenderModelCount); }
 uint32_t GetComponentCount(const char * pchRenderModelName)  override { return bridge::invoke<uint32_t>(flat->GetComponentCount, pchRenderModelName); }
 uint32_t GetComponentName(const char * pchRenderModelName, uint32_t unComponentIndex, char * pchComponentName, uint32_t unComponentNameLen)  override { return bridge::invoke<uint32_t>(flat->GetComponentName, pchRenderModelName, unComponentIndex, pchComponentName, unComponentNameLen); }
 uint64_t GetComponentButtonMask(const char * pchRenderModelName, const char * pchComponentName)  override { return bridge::invoke<uint64_t>(flat->GetComponentButtonMask, pchRenderModelName, pchComponentName); }
 uint32_t GetComponentRenderModelName(const char * pchRenderModelName, const char * pchComponentName, char * pchComponentRenderModelName, uint32_t unComponentRenderModelNameLen)  override { return bridge::invoke<uint32_t>(flat->GetComponentRenderModelName, pchRenderModelName, pchComponentName, pchComponentRenderModelName, unComponentRenderModelNameLen); }
 bool GetComponentStateForDevicePath(const char * pchRenderModelName, const char * pchComponentName, vr::VRInputValueHandle_t devicePath, const vr::RenderModel_ControllerMode_State_t * pState, vr::RenderModel_ComponentState_t * pComponentState)  override { return bridge::invoke<bool>(flat->GetComponentStateForDevicePath, pchRenderModelName, pchComponentName, devicePath, pState, pComponentState); }
 bool GetComponentState(const char * pchRenderModelName, const char * pchComponentName, const vr::VRControllerState_t * pControllerState, const RenderModel_ControllerMode_State_t * pState, RenderModel_ComponentState_t * pComponentState)  override { ::VRControllerState_t temp{};if(pControllerState)bridge::copy_controller(temp,*pControllerState);return bridge::invoke<bool>(flat->GetComponentState, pchRenderModelName, pchComponentName, pControllerState?&temp:nullptr, pState, pComponentState); }
 bool RenderModelHasComponent(const char * pchRenderModelName, const char * pchComponentName)  override { return bridge::invoke<bool>(flat->RenderModelHasComponent, pchRenderModelName, pchComponentName); }
 uint32_t GetRenderModelThumbnailURL(const char * pchRenderModelName, char * pchThumbnailURL, uint32_t unThumbnailURLLen, vr::EVRRenderModelError * peError)  override { return bridge::invoke<uint32_t>(flat->GetRenderModelThumbnailURL, pchRenderModelName, pchThumbnailURL, unThumbnailURLLen, peError); }
 uint32_t GetRenderModelOriginalPath(const char * pchRenderModelName, char * pchOriginalPath, uint32_t unOriginalPathLen, vr::EVRRenderModelError * peError)  override { return bridge::invoke<uint32_t>(flat->GetRenderModelOriginalPath, pchRenderModelName, pchOriginalPath, unOriginalPathLen, peError); }
 const char * GetRenderModelErrorNameFromEnum(vr::EVRRenderModelError error)  override { return bridge::invoke<const char *>(flat->GetRenderModelErrorNameFromEnum, error); }
};
} // namespace vr
extern "C" void* mvr_cpp_interface(const char* name,void* table){if(!name||!table)return nullptr;
 if(!std::strcmp(name,"IVRSystem_022")){static vr::IVRSystemAdapter adapter(static_cast<const ::VR_IVRSystem_FnTable*>(table));if(adapter.flat!=table)return nullptr;return static_cast<vr::IVRSystem*>(&adapter);}
 if(!std::strcmp(name,"IVRInput_010")){static vr::IVRInputAdapter adapter(static_cast<const ::VR_IVRInput_FnTable*>(table));if(adapter.flat!=table)return nullptr;return static_cast<vr::IVRInput*>(&adapter);}
 if(!std::strcmp(name,"IVRCompositor_026")){static vr::IVRCompositorAdapter adapter(static_cast<const ::VR_IVRCompositor_FnTable*>(table));if(adapter.flat!=table)return nullptr;return static_cast<vr::IVRCompositor*>(&adapter);}
 if(!std::strcmp(name,"IVROverlay_024")){static vr::IVROverlayAdapter adapter(static_cast<const ::VR_IVROverlay_FnTable*>(table));if(adapter.flat!=table)return nullptr;return static_cast<vr::IVROverlay*>(&adapter);}
 if(!std::strcmp(name,"IVRRenderModels_006")){static vr::IVRRenderModelsAdapter adapter(static_cast<const ::VR_IVRRenderModels_FnTable*>(table));if(adapter.flat!=table)return nullptr;return static_cast<vr::IVRRenderModels*>(&adapter);}
return nullptr;}
