# The two apps of the official controller that page.cjs and pairing.cjs tell what to do.
import asyncio, sys, time, json, os
import chip.native
from chip.ChipStack import ChipStack
import chip.CertificateAuthority as CA
import chip.clusters as C
from chip.ChipDeviceCtrl import DiscoveryType
chip.native.Init(); stack=ChipStack(persistentStoragePath='/dev/shm/chip.json', enableServerInteractions=False)
m=CA.CertificateAuthorityManager(stack); ctl=[]
for i in range(2):
    a=m.NewCertificateAuthority(); f=a.NewFabricAdmin(vendorId=0xFFF1+i,fabricId=1)
    ctl.append(f.NewController(nodeId=112233,paaTrustStorePath=os.environ['W']+'/paa'))
N=[0x4321,0x4322]; T=C.Thermostat.Attributes; O=C.OperationalCredentials; B=C.BridgedDeviceBasicInformation
async def do(c):
    i=c[1]
    if c[0]=='pair': await ctl[i].CommissionWithCode(c[2],N[i],DiscoveryType.DISCOVERY_NETWORK_ONLY); return 'paired'
    if c[0]=='name': return str(await ctl[i].SendCommand(N[i],0,O.Commands.UpdateFabricLabel(c[2])))
    if c[0]=='read': return (await ctl[i].ReadAttribute(N[i],[(c[2],T.OccupiedHeatingSetpoint)]))[c[2]][C.Thermostat][T.OccupiedHeatingSetpoint]
    if c[0]=='set': return str(await ctl[i].WriteAttribute(N[i],[(c[2],T.OccupiedHeatingSetpoint(c[3]))]))
    if c[0]=='thermostats':
        d=await ctl[i].ReadAttribute(N[i],[C.Descriptor.Attributes.DeviceTypeList,B.Attributes.NodeLabel])
        return [d[e][B][B.Attributes.NodeLabel] for e in d if any(t.deviceType==0x301 for t in d[e][C.Descriptor][C.Descriptor.Attributes.DeviceTypeList])]
async def main():
    loop=asyncio.get_running_loop()
    while True:
        l=await loop.run_in_executor(None,sys.stdin.readline); c=json.loads(l); t=time.time()
        try: r=['ok',await asyncio.wait_for(do(c[1:]),c[0])]
        except BaseException as e: r=['no',repr(e)[:160]]
        open('/dev/shm/ans.new','w').write(json.dumps(r+[round(time.time()-t,1)])); os.rename('/dev/shm/ans.new','/dev/shm/ans')
open('/dev/shm/ctl.up','w').write('1'); asyncio.run(main())
