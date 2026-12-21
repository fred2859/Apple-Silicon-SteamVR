/* Native authority adapter for the pinned, original full settings page.
 * Only Advanced Settings has a real binding here. The actual Gorilla Tag
 * rates view uses the same scoped authority. No false native capability
 * advertisement, generic writes, external services or account simulation. */
(() => {
 "use strict";
 const ADV="/settings/steamvr/showAdvancedSettings";
 let settings=null, busy=false, reading=false, state=null;
 const call=body=>window.webkit.messageHandlers.mvrVideoSettings.postMessage(body);
 function apply(s) {
  if(!s || s.appKey!=="steam.app.1533390" || (state && (state.session!==s.session || state.revision>s.revision)))return;
  state=s;
  if(settings && settings.settings.get(ADV)!==s.advancedSettings)settings.settings.set(ADV,s.advancedSettings);
  const label=document.getElementById("mvr-route-status");
  if(label)label.textContent="Native settings bridge | "+s.displayRoute+" | "+(s.confirmedHz==null?"No confirmed display timing":s.confirmedHz+" Hz")+" | Full driver capabilities not yet bound";
 }
 async function read() {
  if(busy || reading)return;
  reading=true;
  try{apply(await call({op:"read"}));}catch(_){}finally{reading=false;}
 }
 async function set(hr,key,value) {
  if(key!==ADV || typeof value!=="boolean" || !state || busy)return;
  busy=true;
  try{
   const s=state;
   const reply=await call({op:"setAdvancedSettings",value:value?1:0,appKey:s.appKey,session:s.session,revision:s.revision});
   apply(reply.state);
  }catch(_){state=null;}
  finally{busy=false;}
 }
 window.MVRLocalSettings=Object.freeze({attach(hr){settings=hr;if(state)apply(state);read();},set});
 const timer=setInterval(read,250);
 addEventListener("pagehide",()=>clearInterval(timer),{once:true});
 addEventListener("DOMContentLoaded",()=>{
  document.documentElement.style.backgroundColor="#0a0f14";
  document.body.style.backgroundColor="#0a0f14";
  document.getElementById("root").style.height="calc(100% - 30px)";
  if(!location.pathname.endsWith("/settings_desktop.html"))return;
  const banner=document.createElement("div");
  banner.id="mvr-route-status";
  Object.assign(banner.style,{position:"fixed",bottom:"0",left:"0",right:"0",padding:"6px",background:"#262c35",color:"#fff",font:"12px system-ui",zIndex:2147483647,pointerEvents:"none"});
  banner.textContent="Native settings bridge | awaiting confirmed runtime state";
  document.body.appendChild(banner);
  const status=document.createElement("div");
  Object.assign(status.style,{position:"fixed",top:"0",right:"0",padding:"5px",background:"#704a20",color:"white",font:"11px Arial",zIndex:2147483646,pointerEvents:"none"});
  status.textContent="Only bound settings are editable. Other values are reference defaults.";
  document.body.appendChild(status);
  // Valve renders its real sidebar and Advanced toggle. Unbound page
  // actions stay visibly inactive until their native handlers exist.
  function lockPages(){for(const x of document.querySelectorAll(".SettingsPageContainer")){x.inert=true;x.style.opacity=".65";}}
  new MutationObserver(lockPages).observe(document.getElementById("root"),{childList:true,subtree:true});
  lockPages();
  read();
 });
})();
