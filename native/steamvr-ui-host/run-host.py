#!/usr/bin/env python3
"""Isolated static web UI diagnostic. Never talks to Valve services or modifies Steam."""
import argparse,contextlib,http.server,json,mimetypes,os,pathlib,subprocess,tempfile,threading,urllib.parse,socketserver,base64,hashlib,struct,socket
h=pathlib.Path(__file__).resolve().parent
p=h.parents[1]
d=p/'research/steamvr-ui/depot-250824-221554093702792564/resources/webinterface'
a=argparse.ArgumentParser()
a.add_argument('--pages',nargs='+',choices=['settings_desktop','systemui'],default=['settings_desktop','systemui'])
a.add_argument('--offline-preview',action='store_true')
args=a.parse_args()
asset_root=d.parents[1]
schema=json.loads((asset_root/'resources/settingsschema.vrsettings').read_text())
defaults=json.loads((asset_root/'resources/settings/default.vrsettings').read_text())
values={f'/settings/{section}/{k}':v for section,items in defaults.items() if section!='!!__WARNING__' and isinstance(items,dict) for k,v in items.items()}
for page in args.pages:
 out=pathlib.Path(tempfile.mkdtemp(prefix='steamvr-ui-'+page+'-',dir=p/'research/tests'))
 print('Test output:',out,flush=True)
 requests=[]
 class Server(http.server.ThreadingHTTPServer):
  daemon_threads=True
  def server_bind(self):
   socketserver.TCPServer.server_bind(self)
   self.server_name="127.0.0.1"
   self.server_port=self.server_address[1]
 class Handler(http.server.BaseHTTPRequestHandler):
  def log_message(self,*a):pass
  def send_json(self,obj):
   body=json.dumps(obj,separators=(',',':')).encode()
   self.send_response(200);self.send_header('Content-Type','application/json')
   self.send_header('Content-Length',str(len(body)));self.send_header('Cache-Control','no-store')
   self.end_headers();self.wfile.write(body)
  def offline_socket(self):
   if self.headers.get('Origin')!=f'http://127.0.0.1:{self.server.server_port}':
    self.send_error(403);return
   key=self.headers.get('Sec-WebSocket-Key','')
   try:assert len(base64.b64decode(key,validate=True))==16
   except Exception:self.send_error(400);return
   accept=base64.b64encode(hashlib.sha1((key+'258EAFA5-E914-47DA-95CA-C5AB0DC85B11').encode()).digest()).decode()
   self.send_response(101);self.send_header('Upgrade','websocket');self.send_header('Connection','Upgrade');self.send_header('Sec-WebSocket-Accept',accept);self.end_headers();self.wfile.flush()
   self.close_connection=True;self.connection.settimeout(20)
   def send(obj):
    data=json.dumps(obj,separators=(',',':')).encode();n=len(data)
    head=bytes([129,n]) if n<126 else bytes([129,126])+struct.pack('!H',n) if n<65536 else bytes([129,127])+struct.pack('!Q',n)
    self.wfile.write(head+data);self.wfile.flush()
   try:
    for _ in range(200):
     h=self.rfile.read(2)
     if len(h)!=2:break
     opcode=h[0]&15;n=h[1]&127
     if opcode==8:break
     if not h[0]&128 or not h[1]&128:break
     if n==126:n=struct.unpack('!H',self.rfile.read(2))[0]
     elif n==127:n=struct.unpack('!Q',self.rfile.read(8))[0]
     if n>1048576:break
     mask=self.rfile.read(4);data=self.rfile.read(n)
     if len(mask)!=4 or len(data)!=n:break
     data=bytes(x^mask[i%4] for i,x in enumerate(data))
     if opcode!=1:continue
     msg=data.decode('utf-8','replace');verb=msg.split(' ',1)[0]
     requests.append(('WS',verb,101))
     if verb=='settings_open':
      send({'jsonid':'vr_settings','values':values})
      send({'jsonid':'vr_settings_schema','schema':schema,'is_steamvr_main':False})
     elif verb=='websocket_open':
      send({'jsonid':'vr_system_status','devices':[],'connected':False})
     # No other commands are executed or forwarded. No authentication simulated.
   except (OSError,ValueError,struct.error):pass
  def do_GET(self):
   path=urllib.parse.urlsplit(self.path)
   if self.headers.get('Host')!=f'127.0.0.1:{self.server.server_port}':self.send_error(403);return
   if self.headers.get('Upgrade','').lower()=='websocket':
    if args.offline_preview:self.offline_socket();return
    requests.append(('websocket',path.path,501));self.send_error(501,'VR service unavailable in isolated diagnostic');return
   if args.offline_preview and path.path in ['/drivers/list.json','/app/list.json','/settings_getinfo','/settings_getugc','/settings_reloadschema']:
    requests.append(('GET',path.path,200))
    self.send_json({'/drivers/list.json':{'drivers':[]},'/app/list.json':{'apps':[]},'/settings_getinfo':{'refresh_rates':{'supported_rates':[]}},'/settings_getugc':{},'/settings_reloadschema':{'schema':schema}}[path.path]);return
   rel=path.path.lstrip('/')
   if path.path=='/fonts/get_font':
    font=urllib.parse.parse_qs(path.query).get('font',[''])[0]
    if not font or pathlib.PurePath(font).name!=font or not font.endswith('.ttf'):self.send_error(400);return
    rel='fonts/'+font
   f=(d/urllib.parse.unquote(rel)).resolve()
   if not f.is_relative_to(d.resolve()) or not f.is_file():
    requests.append(('GET',path.path,404));self.send_error(404,'Not a local static asset');return
   body=f.read_bytes()
   requests.append(('GET',path.path,200))
   self.send_response(200)
   self.send_header('Content-Type',mimetypes.guess_type(f.name)[0] or 'application/octet-stream')
   self.send_header('Content-Length',str(len(body)))
   self.send_header('Cache-Control','no-store')
   self.send_header('Content-Security-Policy',"default-src 'self' data: blob:; script-src 'self' 'unsafe-inline' 'unsafe-eval'; style-src 'self' 'unsafe-inline'; connect-src 'self' ws://127.0.0.1:"+str(self.server.server_port)+"; object-src 'none'; frame-src 'none'; form-action 'none'; base-uri 'none'")
   self.end_headers();self.wfile.write(body)
  def do_POST(self):requests.append(('POST',self.path.split('?')[0],405));self.send_error(405)
 with Server(('127.0.0.1',0),Handler) as server:
  threading.Thread(target=server.serve_forever,daemon=True).start()
  url=f'http://127.0.0.1:{server.server_port}/dashboard/{page}.html'
  with (out/'host.log').open('w') as f:
   rc=subprocess.run([str(h/'SteamVRUIHost'),url,str(out)],stdout=f,stderr=subprocess.STDOUT,timeout=25,env=dict(os.environ,MVR_UI_OFFLINE_PREVIEW='1' if args.offline_preview else '0')).returncode
  server.shutdown()
 (out/'requests.json').write_text(json.dumps(requests,indent=2))
 print('Exit:',rc,'HTTP requests:',len(requests),'successful:',sum(r[2]==200 for r in requests),flush=True)
 print((out/'host.log').read_text(errors='replace')[-8000:],flush=True)
 print('Missing routes:',sorted(set((r[0],r[1],r[2]) for r in requests if r[2]!=200))[:40],flush=True)
