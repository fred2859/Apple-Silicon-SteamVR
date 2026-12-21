"""Read-only Index physical identification from the actual linked DP transport.
No IOServiceOpen, display mode setting, capture, firmware or entitlement change.
Retains only mode/identity metadata; never raw serial-bearing EDID bytes."""
from pathlib import Path
import plistlib,subprocess,json,sys,hashlib
from fractions import Fraction
def ck(v,msg):
    if not v:raise ValueError(msg)
def readclass(name):
    return plistlib.loads(subprocess.check_output(['ioreg','-a','-r','-c',name,'-l','-w','0'],timeout=5))
def run():
    candidates=[]
    for port in readclass('IOPortTransportStateDisplayPort'):
        e=port.get('EDID')
        if not isinstance(e,bytes) or len(e)<128 or e[:8]!=bytes.fromhex('00ffffffffffff00'):continue
        if int.from_bytes(e[8:10],'big')!=0x5996 or int.from_bytes(e[10:12],'little')!=0x91a8:continue
        candidates.append((port,e))
    ck(len(candidates)==1,'exactly one physically identified Index DP sink')
    port,b=candidates[0]
    ck(port.get('HPD_StateDescription')=='High' and port.get('LaneCount')==4 and port.get('SinkCount')==1,'live trained link')
    ck(len(b)==256 and b[126]==1 and all(sum(b[i:i+128])%256==0 for i in (0,128)),'both EDID checksums')
    e=b[128:];ck(e[0]==0x70 and e[1]==0x12 and 5+e[2]<127,'expected DisplayID 1.2 extension')
    # Type-I detailed timing data. Pixel clock in 10kHz units plus 1;
    # active and blanking dimensions in pixels/lines plus 1.
    # No display timing is applied. Unsupported blocks are inventoried.
    off=5;end=5+e[2];modes=[];blocks=[]
    while off<end:
        ck(off+3<=end,'data block header bound')
        tag,revision,size=e[off:off+3];ck(off+3+size<=end,'data block bound')
        blocks.append({'tag':tag,'revision':revision,'payload_bytes':size})
        if tag==3:
            ck(size>0 and size%20==0,'type I length')
            for pos in range(off+3,off+3+size,20):
                t=e[pos:pos+20]
                clock=(int.from_bytes(t[:3],'little')+1)*10000
                h,hb,v,vb=[int.from_bytes(t[i:i+2],'little')+1 for i in (4,6,12,14)]
                exact=Fraction(clock,(h+hb)*(v+vb));hz=float(exact)
                ck(h==2880 and v==1600 and min(hb,vb)>0,'expected Index geometry')
                modes.append({'width':h,'height':v,'pixel_clock_hz':clock,'h_total':h+hb,'v_total':v+vb,'refresh_fraction':[exact.numerator,exact.denominator],'refresh_hz':hz,'nominal_hz':round(hz)})
        off+=size+3
    ck(off==end,'complete bounded extension payload')
    ck(sorted(m['nominal_hz'] for m in modes)==[80,90,120,144],'four actual advertised modes')
    identities=[]
    for obj in readclass('AppleCLCD2'):
        a=obj.get('DisplayAttributes',{}).get('ProductAttributes',{})
        if a.get('ManufacturerID')=='VLV' and a.get('ProductID')==0x91a8:
            identities.append({'manufacturer':a['ManufacturerID'],'product':a['ProductID'],'product_name':a.get('ProductName')})
    ck(len(identities)==1,'actual external framebuffer identity')
    return {'vendor':'VLV','vendor_id':0x5996,'product_id':0x91a8,'edid_sha256':hashlib.sha256(b).hexdigest(),'edid_blocks':2,'checksums_valid':True,'extension_version':'1.2','blocks':blocks,'modes':modes,'framebuffer_identities':identities,'physical_scanout_verified':False,'undocumented_60_72_advertised':False,'reference':'https://code.googlesource.com/linux/torvalds/linux/+/78273df7f646f8daf2604ec714bea0897cd03aae/drivers/gpu/drm/drm_edid.c','scope':'observed read-only advertised timings, not actual mode or present timing'}
if __name__=='__main__':
    try:
        r=run();print(json.dumps(r,indent=2))
    except (ValueError,subprocess.SubprocessError) as e:
        print('EDID_PROBE_FAIL',e,file=sys.stderr);sys.exit(2)
