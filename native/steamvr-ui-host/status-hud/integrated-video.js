/* The original Windows Video page and AppVideoModal use the same verified,
 * scoped native runtime receipt for render settings. Gorilla Tag physics
 * can be configured independently of the native renderer. */
(() => {
 "use strict";
 if(!location.pathname.endsWith("/mvr-video.html"))return;
 const globalBridge=()=>window.webkit.messageHandlers.mvrRuntimeVideo;
 const appBridge=()=>window.webkit.messageHandlers.mvrApplicationVideo;
 const videoBridge=()=>window.webkit.messageHandlers.mvrVideoSettings;
 const nativeDisplayKey="mvr/nativeDisplay";
 const gorillaKey="steam.app.1533390";
 const legacyKey="mvr.native.configured";
 const catalogBridge=()=>window.webkit.messageHandlers.mvrApplicationCatalog;
 let activeKey="",catalog=[],selectedKey="";
 const isGorillaApplication=key=>catalog.some(app=>app.key===key&&app.supportsGorillaPhysics===true);
 const isPhysicsOnlyApplication=key=>catalog.some(app=>app.key===key&&app.physicsOnly===true);
 const defaultApplicationKey=()=>selectedKey;
 const isNativeDisplay=()=>hr?.settings.get(nativeDisplayKey)===true;
 const appStates=new Map();
 async function readApp(key){
   if(isPhysicsOnlyApplication(key)||!catalog.some(x=>x.key===key))return {available:false};
   return catalogBridge()?catalogBridge().postMessage({op:"read",key}):appBridge().postMessage({op:"read"});
 }
 function saveApp(key,s,manual,percent){
   if(isPhysicsOnlyApplication(key)||!catalog.some(x=>x.key===key))throw Error("Unknown native app");
   const c=command(s,manual,percent);
   return catalogBridge()?catalogBridge().postMessage({...c,key}):appBridge().postMessage(c);
 }
 function updateApp(key,s){
   appStates.set(key,s);
   if(key===selectedKey)appState=s;
 }
 let hr=null,constants=null,globalState=null,appState=null,videoState=null;
 let busy=false,readInFlight=false,pendingGlobal=null,writingGlobal=null,pendingAdvanced=null,writeEpoch=0;
 const pendingApps=new Map();let appReads=0;
 let lastError="",timer;
 const status=text=>{const node=document.getElementById("mvr-video-status");if(node)node.textContent=text};
 function setNativeStatus(){
  const s=globalState;
  status(!s?.available?"Native render profile unavailable"+(lastError?"; "+lastError:""):
   (s.simulated?"SIMULATED NATIVE DRIVER — ":"NATIVE RUNTIME — ")+(videoState?.confirmedHz==null?"Headset timing unavailable":videoState.confirmedHz+" Hz")+"; "+s.width+" × "+s.height+" per eye recommended"+
   (s.active?"; current session "+s.activeWidth+" × "+s.activeHeight:"; no active session")+
   (s.active&&s.activeRevision!==s.revision?"; reconnect application to apply saved profile":"")+
   (lastError?"; "+lastError:""));
 }
 function appSettings(key){
  const state=appStates.get(key);
  if(!state?.available)return null;
  return {resolution:state.manual?state.percent:100,resolution_override:0,
   fovscale:100,fovscale_inner:100,fovscale_upper:100,fovscale_lower:100,fovscale_format:0,
   worldscale:1,smoothing:0,sharpening:null,disable_async_reprojection:null,preferred_refresh_rate:0,
   chroma_key_mode:null,chroma_key_color:null,chroma_key_noise_floor:null};
 }
 function applyGlobal(s){
  globalState=s;
  if(!hr)return;
  if(s?.available){
   hr.settings.set(constants.wt,s.manual);
   hr.settings.set(constants.w5,s.percent/100);
   hr.settings.set(constants.j5,1);
  }
  applySystemInfo();
  setNativeStatus();
 }
 // The render profile can outlive the display route. Publish only confirmed
 // timing here; the scoped refresh row owns native capability and writes.
 function applySystemInfo(){
  const hz=videoState?.confirmedHz??0;
  hr.settings.set(constants.H0,hz);
  hr.settings.set(constants.Lh,hz);
  if(!globalState?.available)return;
  hr.OnVRSystemInfo({os_type:-1,resolution_per_app:false,
    refresh_rates:{supported_rates:hz>0?[hz]:[],supports_multiple_rates:false,actual_display_frequency:hz},
    render_target_size:{width:globalState.baseWidth,height:globalState.baseHeight,recommended_resolution_pixels_steps:4}});
 }
 function applyVideo(s){
  videoState=s?.appKey===gorillaKey?s:null;
  if(!hr)return;
  hr.settings.set(constants.F2,videoState?.advancedSettings===true);
  hr.settings.set(nativeDisplayKey,videoState?.displayRoute==="native-index-display");
 }
 async function readAll(){
  if(busy||readInFlight)return;
  readInFlight=true;
  const key=selectedKey,readTicket=appReads,epoch=writeEpoch;
  try{
   const [g,a,v]=await Promise.allSettled([
    globalBridge()?.postMessage({op:"read"}),
    key?readApp(key):null,
    videoBridge()?.postMessage({op:"read"})
   ]);
   if(epoch!==writeEpoch)return;
   applyVideo(v.value);
   applyGlobal(g.value);
   if(key&&appReads===readTicket)updateApp(key,a.value);
  }finally{
   readInFlight=false;
   if(epoch!==writeEpoch)readAll();
  }
 }
 function command(s,manual,percent){return {op:"save",revision:s.revision,inode:s.inode,device:s.device,generation:s.generation,manual,percent};}
 function hasPendingWrites(){return pendingAdvanced!==null||pendingGlobal!==null||pendingApps.size>0;}
 async function drain(){
  if(busy||!hasPendingWrites())return;
  busy=true;
  ++writeEpoch;
  lastError="";
  try{
   while(hasPendingWrites()){
    try{
     if(pendingAdvanced!==null){
      const value=pendingAdvanced;pendingAdvanced=null;
      if(!videoState)throw Error("Native Video settings unavailable");
      const r=await videoBridge().postMessage({op:"setAdvancedSettings",appKey:videoState.appKey,session:videoState.session,revision:videoState.revision,value:value?1:0});
      applyVideo(r.state);
      applySystemInfo();
      setNativeStatus();
      if(r.result!=="saved"&&r.result!=="unchanged")throw Error("Advanced Settings not confirmed: "+r.result);
     }else if(pendingGlobal){
      const n=pendingGlobal;pendingGlobal=null;writingGlobal=n;
      if(!globalState?.available)throw Error("Native global profile unavailable");
      const r=await globalBridge().postMessage(command(globalState,n.manual,n.percent));
      applyGlobal(r.state);
      if(r.result!=="saved")throw Error("Global preference not confirmed: "+r.result);
     }else{
      const [key,n]=pendingApps.entries().next().value;pendingApps.delete(key);
      // Read a fresh revision only for the originally selected native app.
      // Do not redirect an old slider action when the dropdown changes.
      const before=appStates.get(key);
      if(!before?.available)throw Error("Native app profile unavailable");
      const r=await saveApp(key,before,n.manual,n.percent);
      updateApp(key,r.state);
      if(r.result!=="saved")throw Error("Application preference not confirmed: "+r.result);
      if(n.modal.currentApp?.key===key){
       const a=appSettings(key);
       if(n.modal.m_appSettings?.response)n.modal.m_appSettings.response=a;
       n.modal.updateAppState(a);
      }
     }
    }catch(e){
     // Each queued write has its own authority and revision. A failed write
     // must not discard commands queued for the other settings.
     lastError=String(e);
    }finally{writingGlobal=null;}
   }
  }finally{finishWrite();}
 }
 function finishWrite(){
  busy=false;setNativeStatus();
  if(hasPendingWrites())drain();
  else readAll();
 }
 function set(store,key,value){
  if(store!==hr)return;
  if(key===constants.F2&&typeof value==="boolean"&&videoState){
   pendingAdvanced=value;
   return drain();
  }
  if(!globalState?.available)return;
  const old=pendingGlobal||writingGlobal||globalState;
  if(key===constants.wt&&typeof value==="boolean")pendingGlobal={manual:value,percent:old.percent};
  else if(key===constants.w5&&Number.isFinite(value))pendingGlobal={manual:true,percent:Math.max(20,Math.min(500,Math.round(value*100)))};
  else return;
  drain();
 }
 function changeApp(modal,value){
  const key=modal.currentApp?.key;
  if(!appStates.get(key)?.available||!catalog.some(x=>x.key===key)||!Number.isFinite(value))return;
  pendingApps.set(key,{manual:true,percent:Math.max(20,Math.min(500,Math.round(value*100))),modal});
  drain();
 }
 function protect(){
  // Prevent original unbound controls from accepting pointer or keyboard
  // edits. The exact original supported rows remain fully interactive.
  const allowed=".MVRBoundGlobal,.MVRVideoRows,.MVRBoundAppOpen,.MVRBoundAppResolution,.AppVideoModal .Subsection.Top,.AppVideoModal .Subsection.Bottom,.SettingsSidebarButton,.AdvancedSettingsToggle,.AppVideoModal .Dropdown,.AppVideoModal .DropdownMenu";
  for(const x of document.querySelectorAll(".SettingsItem,.ButtonControl,.SliderControl,.SegmentedControlGroup,.RadioButtonsSet")){
   if(x.closest(allowed)||x.querySelector(allowed))continue;
   
   x.inert=true;
   x.style.opacity=".65";
  }
  const open=document.querySelector(".MVRBoundAppOpen");
  if(open)open.inert=!catalog.length;
  const global=document.querySelector(".MVRBoundGlobal");
  if(global)global.inert=!globalState?.available;
  const app=document.querySelector(".MVRBoundAppResolution");
  if(app)app.inert=!appState?.available;
 }
 async function mount({R,D,main,HR,localize,constants:c,environment,reactivity}){
  hr=HR;constants=c;
  const [values,schema]=await Promise.all(["/mvr-reference-defaults.json","/mvr-reference-schema.json"].map(x=>fetch(x).then(r=>r.json())));
  await localize(["vrmonitor","dashboard","bindingui"],"english");
  // These reference defaults populate the original layout only. All
  // unbound controls are inert; runtime fields are overridden by receipts.
  reactivity.runInAction(()=>{
   for(const [key,value] of Object.entries(values))hr.settings.set(key,value);
   hr.settings.set(constants.Vq,.2);
   hr.settings.set(constants.n8,5);
   hr.settings.set(constants.mA,.02);
   hr.settings.set(constants.HB,true);
   hr.settings.set(constants.F2,false);
   hr.settingsSchema=schema;
   hr.connected=true;
   hr.m_bIsSettingApp=true;
  });
  try{
   if(catalogBridge()){
    const list=await catalogBridge().postMessage({op:"list"});
    catalog=Array.isArray(list?.apps)?list.apps:[];
    activeKey=list?.activeKey||"";
   }else if(appBridge()){
    const state=await appBridge().postMessage({op:"read"});
    if(state?.available){catalog=[{key:legacyKey,name:state.applicationName,supportsGorillaPhysics:state.supportsGorillaPhysics}];activeKey=legacyKey;updateApp(legacyKey,state);}
   }
  }catch{
   // The native render catalog is optional for the independent game setting.
  }
  if(!catalog.some(app=>app.supportsGorillaPhysics===true))
   catalog=[...catalog,{key:gorillaKey,name:"Gorilla Tag",supportsGorillaPhysics:true,physicsOnly:true}];
  selectedKey=catalog.some(x=>x.key===activeKey)?activeKey:(catalog[0]?.key||"");
  await readAll();
  VRHTML.HasHMD=()=>!!globalState?.connected||videoState?.confirmedHz!=null;
  VRHTML.VRClient={GetGraphicsHardwareVendorInfo:()=>({bSupportsMotionSmoothing:isNativeDisplay()&&globalState?.smoothingSupported===true})};
  VRHTML.VRApplications.GetSceneApplicationKey=()=>activeKey;
  hr.apps=catalog.map(x=>({key:x.key,name:x.name,is_hidden:false,is_internal:false,is_dashboard_overlay:false}));
  hr.GetAppSettings=async key=>{
   if(!catalog.some(x=>x.key===key))throw Error("Unbound application");
   selectedKey=key;appState=appStates.get(key)||null;
   const ticket=++appReads,epoch=writeEpoch,startedDuringWrite=busy;
   if(isPhysicsOnlyApplication(key))return {};
   const state=await readApp(key);
   if(!startedDuringWrite&&epoch===writeEpoch&&(ticket===appReads||key!==selectedKey))updateApp(key,state);
   const a=appSettings(key);if(!a)throw Error("App profile unavailable");return a;
  };
  hr.SetAppSettings=()=>{throw Error("Unbound app setting")};
  hr.ResetAppSettings=async key=>{
   if(!catalog.some(x=>x.key===key)||!appStates.get(key)?.available||busy)throw Error("Unbound application");
   busy=true;
   ++writeEpoch;
   try{
    const r=await saveApp(key,appStates.get(key),false,100);
    updateApp(key,r.state);if(r.result!=="saved")throw Error(r.result);return appSettings(key);
   }finally{finishWrite()}
  };
  hr.setRoute=(page,section,params)=>{hr.route=section?[page,section,...(params||[])]:[page]};
  hr.setRoutePageSectionParams=params=>{hr.route=[hr.route[0],hr.route[1],...params]};
  hr.route=["video_settings"];
  const root=document.getElementById("root");
  root.style.height="calc(100% - 30px)";
  document.documentElement.style.backgroundColor="#0a0f14";document.body.style.backgroundColor="#0a0f14";
  D.H(root).render(R.createElement(main,{env:"desktop-window"}));
  const banner=document.createElement("div");banner.id="mvr-video-status";
  Object.assign(banner.style,{position:"fixed",bottom:0,left:0,right:0,padding:"6px",background:"#262c35",color:"white",font:"12px Arial",zIndex:2147483647,pointerEvents:"none"});
  document.body.appendChild(banner);setNativeStatus();
  const observer=new MutationObserver(protect);
  observer.observe(root,{childList:true,subtree:true});
  timer=setInterval(()=>{readAll();protect()},250);
  addEventListener("pagehide",()=>{clearInterval(timer);observer.disconnect()},{once:true});
  protect();
 }
 window.MVRIntegratedVideo=Object.freeze({mount:o=>mount(o).catch(e=>{document.body.dataset.mvrError=String(e)+"\n"+(e.stack||"");console.error(e)}),set,changeApp,isGorillaApplication,isPhysicsOnlyApplication,defaultApplicationKey,isNativeDisplay});
})();
