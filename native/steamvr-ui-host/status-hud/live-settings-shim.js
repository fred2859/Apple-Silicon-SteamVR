// Independently authored diagnostic shim. This is NOT a SteamVR runtime.
// No hardware, authenticated user, Steam services, overlays or live settings.
(() => {
 const log=(method,...args)=>console.log('[offline preview]',method,...args);
 const readUnavailable=()=>undefined;
 const noEvent=()=>({unregister(){}});
 const denied=(name)=>(...args)=>{log('unsupported write: '+name);throw new Error('Offline preview: '+name+' is unavailable')};
 const paths={};
 for(const t of ['String','Bool','Int32','Float','Double']){
  paths['Get'+t+'PathProperty']=readUnavailable;
  paths['RegisterFor'+t+'PathPropertyChangedEvents']=noEvent;
  paths['Set'+t+'PathProperty']=denied('VRPathProperties.Set'+t+'PathProperty');
 }
 const localOverlay={flags:new Map(),inputMethod:0};let localSGID=0;
 const api={
  VRPathProperties:Object.freeze(paths),
  GetSteamLanguage:()=>'english',
  GetSystemLocale:()=>'en-GB',
  Environment:()=>location.pathname.endsWith("/systemui.html")?2:1,
  IsSteamFrame:()=>false,
  HasHMD:()=>false,
  SceneAppRunning:()=>false,
  SteamVRVersion:()=>'Native compatibility host (assets build 27046145)',
  GetWebHelperId:()=>0,
  GetRecommendedOverlayRenderQuality:()=>undefined,
  NextSGID:()=>++localSGID,
  GetCurrentSceneFocusAppName:()=>'',
  GetStartingAppName:()=>'',
  VRMonitor:{HasVRMonitor:()=>false},
  VRApplications:{GetSceneApplicationKey:()=>'',GetStartingApplicationKey:()=>'',GetCurrentSceneProcessId:()=>0,GetSceneApplicationState:()=>0,LaunchApplication:denied('LaunchApplication')},
  VRSystem:{GetTrackedDeviceClasses:()=>[],IsDevicePathValid:()=>false},
  VRProperties:{GetBoolProperty:()=>false,GetFloatProperty:readUnavailable,GetInt32Property:readUnavailable,GetStringProperty:readUnavailable},
  VRCompositor:{IsDashboardVisibleInternal:()=>false},
  VROverlay:{ThisOverlayHandle:()=>0,ThisOverlayKey:()=>'',SetFlag:(handle,flag,on)=>{if(handle!==0)throw new Error('Not a preview overlay');localOverlay.flags.set(flag,!!on);return 0},SetInputMethod:(handle,method)=>{if(handle!==0)throw new Error('Not a preview overlay');localOverlay.inputMethod=method;return 0}},
  VRSettings:{Get:readUnavailable,Set:denied('VRSettings.Set')},
  VRDashboardManager:{GetNightModeEnabled:()=>false,HasMessageOverlay:()=>false,ShouldShowTrackerUI:()=>false},
  VROverlayInternal:{HasCameraRoomViewCapability:()=>false},
  VRUtil:{BAppIdFromSteamAppKey:()=>false,BSupportsCEFCanvas:()=>false},
  QuitSteamVR:denied('QuitSteamVR'),QuitSceneApp:denied('QuitSceneApp'),SystemShutdownMachine:denied('SystemShutdownMachine'),SystemRestartMachine:denied('SystemRestartMachine')
 };
 for(const n of ['ActivityLevelChanged','AllOverlayInfo','AudioDeviceChangedEvents','BatteryStateChangedEvents','CapabilitiesChanged','ChaperoneChangedEvents','ChaperoneStatusEvents','DeviceEvents','DeviceRoleChangedEvents','DisplayModeNotSupportedEvents','FrameDockLocationRequests','HmdCameraStateChanged','HmdFrameRateChanged','InputFocusDebugInfo','InputFocusInfo','KeyboardInfoChangedEvents','OverlayThumbnailsChanged','ProgressIndicatorEvents','RoomSetupButtonEvents','RoomViewChangedEvents','RoomViewStreamChangedEvents','SceneApplicationStateChangedEvents','StandingZeroPoseReset','SystemBehaviorFlags','TrackingRecordingChangedEvents','TrackingRecordingPathChangedEvent','VRLinkEyeTrackingActive','VRLinkStreamStatusEvents','VolumeChangedEvents'])api['RegisterFor'+n]=noEvent;
 const wrap=(o,prefix)=>new Proxy(o,{get(t,k){if(typeof k==='string'&&!(k in t))log('missing API',prefix+k);return Reflect.get(t,k)}});
 for(const k of Object.keys(api))if(api[k]&&typeof api[k]==='object')api[k]=wrap(api[k],k+'.');
 window.VRHTML=wrap(api,'VRHTML.');
 // Disconnect mailbox from hard-coded Steam localhost port. Do not send
 // anything to a real Steam service. The diagnostic socket is the only allowed host.
 const NativeWS=window.WebSocket;
 window.WebSocket=class extends NativeWS{
  constructor(url,protocols){
   const u=new URL(url,location.href);
   if(u.hostname==='127.0.0.1'&&u.port==='27062'&&u.search==='')url='ws://'+location.host+'/';
   if(new URL(url,location.href).host!==location.host)throw new Error('Offline preview: external socket blocked');
   if(protocols===undefined)super(url);else super(url,protocols);
  }
 };
 // Mark the browser view as a diagnostic; user interactions cannot change settings.
 addEventListener('DOMContentLoaded',()=>{
  const banner=document.createElement('div');
  banner.textContent='OFFLINE COMPATIBILITY PREVIEW - no headset or Steam session - read-only';
  Object.assign(banner.style,{position:'fixed',bottom:'0',left:'0',right:'0',padding:'6px',background:'#262c35',color:'#fff',font:'12px system-ui',zIndex:'2147483647',pointerEvents:'none'});
  if(location.pathname.endsWith('/mvr-rates.html')){banner.textContent='Native runtime settings - confirmed display readback / saved physics preference';document.body.appendChild(banner);}
  document.addEventListener('click',e=>{const allowed=location.pathname.endsWith("/mvr-video.html")?".MVRBoundGlobal,.MVRBoundAppOpen,.MVRBoundAppResolution,.MVRVideoRows,.AppVideoModal .Subsection.Top,.AppVideoModal .Subsection.Bottom,.AppVideoModal .Dropdown,.AppVideoModal .DropdownMenu,.SettingsSidebarButton,.AdvancedSettingsToggle":".MVRVideoRows,.SettingsSidebarButton,.AdvancedSettingsToggle";if(!e.target.closest(allowed)&&!(location.pathname.endsWith("/mvr-video.html")&&document.querySelector(".AppVideoModal .Subsection.Top .Dropdown[style*='pointer-events: none']")&&e.target.closest(".Dropdown.Popover .DropdownPopoverButton"))){e.preventDefault();e.stopImmediatePropagation()}},true);
 });
})();
