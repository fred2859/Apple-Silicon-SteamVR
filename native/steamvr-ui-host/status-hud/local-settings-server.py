#!/usr/bin/env python3
"""Read-only local Valve asset host. All native writes use scoped WebKit IPC.
Parent holds stdin open; EOF shuts down the service. No Steam server contact."""
import http.server, pathlib, hashlib, json, base64, struct, urllib.parse, mimetypes, threading, sys
root=pathlib.Path(sys.argv[1]).resolve()
assets=root/'resources/webinterface'
dashboard=assets/'dashboard'
def pinned(name,digest):
 b=(dashboard/name).read_bytes()
 if hashlib.sha256(b).hexdigest()!=digest:raise RuntimeError("Reference asset changed: "+name)
 return b.decode()
html=pinned('settings_desktop.html','b1239b49fa85c6456d963b7a3bed7de631156d5fe943ddf8b0937adf653361c5')
entry=pinned('settings_desktop.js','eecf75c8860c1b16339f4723aa170109465dbea3773fce729d504a4cf1f64be5')
shared=pinned('chunk~8012d0c89.js','af6bdee7a75fd55030ca1ac35a72c900f28bbb464ec5b1a7c424c685e6533f98')
settings=pinned('chunk~0d3b9ff33.js','f45c160116e59a4c8af7bc3c8e41525d44dcfb8c4915052a5ded721dd97371fe')
def replace(s,a,b):
 assert s.count(a)==1,a
 return s.replace(a,b)
# Use the original per-app component hook only in hosts with the scoped adapter.
a='null!==this.m_nFovScaleMultiplier&&(g.HR.showAdvancedSettings'
physics='window.MVRVideoSettings&&window.MVRVideoSettings.isGorilla(this.currentApp.key)&&s.createElement(window.MVRVideoSettings.row(s,v),{appKey:this.currentApp.key,physicsOnly:true}),'
shared=replace(shared,a,physics+a)
# Keep the actual modal and app selector when only game physics is available.
a='render(){var e,t,r,n,a,i,l;const c=D(this.m_appSettings);'
shared=replace(shared,a,a+'const mvrPhysicsOnly=window.MVRIntegratedVideo?.isPhysicsOnlyApplication(this.currentApp?.key)===true;')
a='showResetButton:this.hasCurrentApp(),onResetRequested:this.resetAppToDefaults'
shared=replace(shared,a,'showResetButton:this.hasCurrentApp()&&!mvrPhysicsOnly,onResetRequested:this.resetAppToDefaults')
a='this.hasCurrentApp()&&s.createElement(s.Fragment,null,!_.p.isPlaytimeProfile&&c'
shared=replace(shared,a,'this.hasCurrentApp()&&(mvrPhysicsOnly?'+physics.rstrip(',')+':s.createElement(s.Fragment,null,!_.p.isPlaytimeProfile&&c')
a='flDefaultNoiseFloor:0})),!this.hasCurrentApp()'
shared=replace(shared,a,'flDefaultNoiseFloor:0}))),!this.hasCurrentApp()')
a='null===VRHTML||void 0===VRHTML?void 0:VRHTML.VRApplications.GetSceneApplicationKey(),showOverlays:!1'
shared=replace(shared,a,'window.MVRIntegratedVideo?.defaultApplicationKey()||('+a.split(',showOverlays')[0]+'),showOverlays:!1')
# External routes omit the native SteamVR motion smoothing UI, including its placeholder.
a='x=(0,i.PA)((()=>VRHTML?W()?'
shared=replace(shared,a,'x=(0,i.PA)((()=>VRHTML&&(!window.MVRIntegratedVideo||window.MVRIntegratedVideo.isNativeDisplay())?W()?')
a='null!==this.m_eSmoothingMode&&!this.m_disableAsyncReprojection&&(W()?'
shared=replace(shared,a,'(!window.MVRIntegratedVideo||window.MVRIntegratedVideo.isNativeDisplay())&&'+a)
# Keep the original global refresh position while reading timing from its owner.
a='s.createElement(B,{settingsPageName:C.Name})'
shared=replace(shared,a,'window.MVRVideoSettings?s.createElement(window.MVRVideoSettings.row(s,v),{displayOnly:true}):'+a)
a='onResolutionSliderChange(e){'
shared=replace(shared,a,a+'if(window.MVRIntegratedVideo&&location.pathname.endsWith("/mvr-video.html"))return window.MVRIntegratedVideo.changeApp(this,e);')
# Bind original global supersampling controls at their existing locations.
a='s.createElement(x,null),s.createElement(O,null),s.createElement(v.Al,{name:"/settings/steamvr/doNotFadeToGrid"'
shared=replace(shared,a,'s.createElement(x,null),location.pathname.endsWith("/mvr-video.html")?s.createElement("div",{className:"MVRBoundGlobal"},s.createElement(O,null)):s.createElement(O,null),s.createElement(v.Al,{name:"/settings/steamvr/doNotFadeToGrid"')
a='label:(0,p.we)("#Settings_Advanced_Supersampling_Header"),onLabel:(0,p.we)("#Settings_Advanced_Supersampling_Auto")'
shared=replace(shared,a,'label:(0,p.we)("#Settings_Advanced_Supersampling_Header"),onLabel:location.pathname.endsWith("/mvr-video.html")?"Runtime default":(0,p.we)("#Settings_Advanced_Supersampling_Auto")')
a='className:"ButtonControl",onClick:()=>{var e;return null===(e=this.m_refAppVideoSettingsModal.current)'
shared=replace(shared,a,'className:location.pathname.endsWith("/mvr-video.html")?"ButtonControl MVRBoundAppOpen":"ButtonControl",onClick:()=>{var e;return null===(e=this.m_refAppVideoSettingsModal.current)')
a='className:"SettingsItem"},s.createElement("div",{className:"Label"},(0,p.we)(m?"#Settings_Advanced_Supersampline_ResolutionPerEye":"#Settings_PerApplication_AppResTitle"))'
shared=replace(shared,a,'className:location.pathname.endsWith("/mvr-video.html")?"SettingsItem MVRBoundAppResolution":"SettingsItem"},s.createElement("div",{className:"Label"},(0,p.we)(m?"#Settings_Advanced_Supersampline_ResolutionPerEye":"#Settings_PerApplication_AppResTitle"))')
# No optimistic changes for any setting that has no real native handler.
a='SetSettingsStringValueWithoutSchema(e,t){'
settings=replace(settings,a,a+'if(window.MVRIntegratedVideo&&location.pathname.endsWith(\"/mvr-video.html\"))return window.MVRIntegratedVideo.set(this,e,t);if(window.MVRLocalSettings)return window.MVRLocalSettings.set(this,e,t);')
a='this.settingsSchema=e.schema,this.m_bSteamVRMain=e.is_steamvr_main)'
settings=replace(settings,a,a[:-1]+',window.MVRLocalSettings&&window.MVRLocalSettings.attach(this))')
# Separate original-component per-app view. Existing main settings UI remains
# reachable, but unbound controls cannot mutate native or vendor state.
begin='292:(e,t,r)=>{';end='}},r={};function n(e)'
assert entry.count(begin)==entry.count(end)==1
i=entry.index(begin)+len(begin);j=entry.index(end,i)
rates='var n=r(1635),i=r(6540),o=r(5338),l=r(6090),a=r(3714),u=r(1333),d=r(9118),s=r(1532),c=r(5802),v=r(6646),f=r(3470),p=r(1835),y=r(4007),b=r(7813),g=r(9125),m=r(6379),h=r(5026),w=r(8803);var R=i,D=o,V=r(3720);(0,b.configure)({enforceActions:"never"});D.H(document.getElementById("root")).render(R.createElement("div",{className:"SettingsMain Desktop",style:{padding:"30px",boxSizing:"border-box",width:"100%",height:"100%",background:"#0a0f14",color:"#DEE2E5"}},R.createElement("h1",null,"Gorilla Tag"),R.createElement(window.MVRVideoSettings.row(R,V),{appKey:"steam.app.1533390"})));'
rates_entry=entry[:i]+rates+entry[j:]
rates_html=replace(html,'src="settings_desktop.js?','src="mvr-rates.js?')
modal_prefix=rates[:rates.index('D.H(document.getElementById("root"))')]
video_entry=entry[:i]+modal_prefix+'window.MVRIntegratedVideo.mount({R:i,D:o,V:r(3720),main:f.z,HR:u.HR,localize:a.uV,constants:r(3606),environment:l,reactivity:b});'+entry[j:]
video_html=replace(html,'src="settings_desktop.js?','src="mvr-video.js?')
schema=json.loads((root/'resources/settingsschema.vrsettings').read_text())
defaults=json.loads((root/'resources/settings/default.vrsettings').read_text())
# These are reference defaults, not measured current settings. The UI
# explicitly labels all unbound sections and does not allow edits to them.
values={f'/settings/{s}/{k}':v for s,items in defaults.items() if s!='!!__WARNING__' and isinstance(items,dict) for k,v in items.items()}
values.pop('/settings/steamvr/showAdvancedSettings',None)
static={
 '/dashboard/settings_desktop.html':(html.encode(),'text/html'),
 '/dashboard/mvr-rates.html':(rates_html.encode(),'text/html'),
 '/dashboard/mvr-video.html':(video_html.encode(),'text/html'),
 '/dashboard/mvr-video.js':(video_entry.encode(),'application/javascript'),
 '/dashboard/mvr-rates.js':(rates_entry.encode(),'application/javascript'),
 '/dashboard/chunk~8012d0c89.js':(shared.encode(),'application/javascript'),
 '/dashboard/chunk~0d3b9ff33.js':(settings.encode(),'application/javascript'),
}
def within(f,parent):
 try:f.relative_to(parent);return True
 except ValueError:return False
class Server(http.server.ThreadingHTTPServer):
 daemon_threads=True
 def server_bind(self):
  import socketserver
  socketserver.TCPServer.server_bind(self)
  self.server_name='127.0.0.1';self.server_port=self.server_address[1]
class Handler(http.server.BaseHTTPRequestHandler):
 def log_message(self,*a):pass
 def host(self):return f'127.0.0.1:{self.server.server_port}'
 def send_body(self,body,kind):
  self.send_response(200);self.send_header('Content-Type',kind);self.send_header('Content-Length',str(len(body)))
  self.send_header('Cache-Control','no-store')
  self.send_header('X-Content-Type-Options','nosniff')
  self.send_header('Content-Security-Policy',"default-src 'self' data: blob:; script-src 'self' 'unsafe-inline' 'unsafe-eval'; style-src 'self' 'unsafe-inline'; connect-src 'self' ws://"+self.host()+"; object-src 'none'; frame-src 'none'; form-action 'none'; base-uri 'none'")
  self.end_headers()
  try:self.wfile.write(body)
  except OSError:pass
 def json(self,obj):self.send_body(json.dumps(obj,separators=(',',':')).encode(),'application/json')
 def websocket(self):
  if self.headers.get('Origin')!='http://'+self.host():self.send_error(403);return
  key=self.headers.get('Sec-WebSocket-Key','')
  try:assert len(base64.b64decode(key,validate=True))==16
  except Exception:self.send_error(400);return
  accept=base64.b64encode(hashlib.sha1((key+'258EAFA5-E914-47DA-95CA-C5AB0DC85B11').encode()).digest()).decode()
  self.send_response(101);self.send_header('Upgrade','websocket');self.send_header('Connection','Upgrade');self.send_header('Sec-WebSocket-Accept',accept);self.end_headers();self.wfile.flush()
  self.close_connection=True;self.connection.settimeout(1800)
  def read(n):
   b=self.rfile.read(n)
   if len(b)!=n:raise EOFError()
   return b
  def send(obj):
   b=json.dumps(obj,separators=(',',':')).encode();n=len(b)
   h=bytes([129,n]) if n<126 else bytes([129,126])+struct.pack('!H',n) if n<65536 else bytes([129,127])+struct.pack('!Q',n)
   self.wfile.write(h+b);self.wfile.flush()
  try:
   while True:
    h=read(2);op=h[0]&15;n=h[1]&127
    if op==8:break
    if not h[0]&128 or not h[1]&128:break
    if n==126:n=struct.unpack('!H',read(2))[0]
    elif n==127:n=struct.unpack('!Q',read(8))[0]
    if n>1048576:break
    mask=read(4);b=read(n);b=bytes(x^mask[i%4] for i,x in enumerate(b))
    if op!=1:continue
    verb=b.decode('utf-8','replace').split(' ',1)[0]
    if verb=='settings_open':
     send({'jsonid':'vr_settings','values':values})
     send({'jsonid':'vr_settings_schema','schema':schema,'is_steamvr_main':False})
    elif verb=='websocket_open':send({'jsonid':'vr_system_status','devices':[],'connected':False})
    # No action, mailbox or launch command is executed.
  except (EOFError,OSError,ValueError,struct.error):pass
 def do_GET(self):
  if self.headers.get('Host')!=self.host():self.send_error(403);return
  u=urllib.parse.urlsplit(self.path)
  if self.headers.get('Upgrade','').lower()=='websocket':
   if u.path!='/':self.send_error(404);return
   self.websocket();return
  if u.path in static:self.send_body(*static[u.path]);return
  if u.path=='/mvr-reference-defaults.json':self.json(values);return
  if u.path=='/mvr-reference-schema.json':self.json(schema);return
  replies={'/drivers/list.json':{'drivers':[]},'/app/list.json':{'apps':[]},'/settings_getinfo':{'refresh_rates':{'supported_rates':[],'supports_multiple_rates':False},'os_type':-1},'/settings_getugc':{},'/settings_reloadschema':{'schema':schema}}
  if u.path in replies:self.json(replies[u.path]);return
  if u.path=='/settings_get':
   key=urllib.parse.parse_qs(u.query).get('name',[''])[0]
   self.json(values.get(key));return
  rel=urllib.parse.unquote(u.path).lstrip('/')
  if u.path=='/fonts/get_font':
   font=urllib.parse.parse_qs(u.query).get('font',[''])[0]
   if not font or pathlib.Path(font).name!=font or not font.endswith('.ttf'):self.send_error(400);return
   rel='fonts/'+font
  f=(assets/rel).resolve()
  if not within(f,assets.resolve()) or not f.is_file():self.send_error(404);return
  self.send_body(f.read_bytes(),mimetypes.guess_type(f.name)[0] or 'application/octet-stream')
 def do_POST(self):self.send_error(405,'Use scoped native settings handler')
with Server(('127.0.0.1',0),Handler) as server:
 print(server.server_port,flush=True)
 def parent():
  try:sys.stdin.buffer.read()
  finally:server.shutdown()
 threading.Thread(target=parent,daemon=True).start()
 server.serve_forever(poll_interval=.1)
