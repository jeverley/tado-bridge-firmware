# Run five_apps: four apps of the official controller and Home Assistant's server (server.mjs) as
# the fifth, with the bridge ended in the middle of a write.
import asyncio, sys, time, os, json, signal, subprocess, random
import chip.native
from chip.ChipStack import ChipStack
import chip.CertificateAuthority as CA
import chip.clusters as C
from chip.clusters.Types import NullValue as Null
from chip.ChipDeviceCtrl import DiscoveryType, ChipDeviceController
CommissioningWindowPasscode=ChipDeviceController.CommissioningWindowPasscode
code=sys.argv[1]; chip.native.Init()
stack=ChipStack(persistentStoragePath='/dev/shm/chip.json', enableServerInteractions=False)
m=CA.CertificateAuthorityManager(stack); ctl=[]
for i in range(4):
    a=m.NewCertificateAuthority(); f=a.NewFabricAdmin(vendorId=0xFFF1+i,fabricId=1)
    ctl.append(f.NewController(nodeId=112233,paaTrustStorePath=os.environ['W']+'/paa'))
N=[0x4321+i for i in range(4)]; t0=time.time(); T=C.Thermostat.Attributes; B=C.BridgedDeviceBasicInformation.Attributes; O=C.OperationalCredentials; ACL=C.AccessControl
def say(*x): print('##',round(time.time()-t0,1),*x,flush=True)
def home(l): say('HOME',l); open('/dev/shm/home','w').write(l+'\n')
got=[{} for _ in range(4)]; subs=[None]*4
def hears(i):
    def told(path,tr): got[i][(path.Path.EndpointId,path.AttributeName[0].upper()+path.AttributeName[1:])]=tr.GetAttribute(path)
    return told
async def until(what,f,s=20):
    t=time.time()
    while time.time()-t<s:
        if f(): say('OK  ',what,round(time.time()-t,2),'s'); return True
        await asyncio.sleep(0.05)
    say('MISSING',what); return False
def ha_has(l):
    try: return l in open('/dev/shm/ha.log').read().split('\n')
    except OSError: return False
async def ha(what,args):
    if os.path.exists('/dev/shm/ha.done'): os.unlink('/dev/shm/ha.done')
    open('/dev/shm/ha.do.new','w').write(json.dumps([what,args])); os.rename('/dev/shm/ha.do.new','/dev/shm/ha.do')
    await until('HA '+what,lambda: os.path.exists('/dev/shm/ha.done'),40); return json.load(open('/dev/shm/ha.done'))
async def watch(i):
    subs[i]=await ctl[i].ReadAttribute(N[i],[('*')],reportInterval=(0,20),keepSubscriptions=False)
    subs[i].SetAttributeUpdateCallback(hears(i)); subs[i].SetResubscriptionAttemptedCallback(lambda t,e,n,i=i: say('RESUBSCRIBE',i,e,n))
    say('SUBSCRIBED',i,sum(len(c) for e in subs[i].GetAttributes().values() for c in e.values()))
async def all_told(v,s=20):
    home(f'temp 1 {v}'); return await until(f'all five told {v}',lambda: all(g.get((2,'LocalTemperature'))==v for g in got) and ha_has(f'2/513/0={v}'),s)
async def rules(i): return (await ctl[i].ReadAttribute(N[i],[(0,ACL.Attributes.Acl)],fabricFiltered=True))[0][ACL][ACL.Attributes.Acl]
E=ACL.Structs.AccessControlEntryStruct
def acl(n): return [E(privilege=5,authMode=2,subjects=[112233],targets=Null)]+[E(privilege=3,authMode=2,subjects=[1000+k],targets=[ACL.Structs.AccessControlTargetStruct(cluster=0x201,endpoint=2,deviceType=Null)]) for k in range(n-1)]
HOME='room 1 Lounge\ntemp 1 1950\nhumidity 1 4510\nplan 1 1800\nroom 2 Kitchen\ntemp 2 2040\nhumidity 2 5230\n'
async def restart(n,tasks=()):
    ts=[asyncio.create_task(t) for t in tasks]
    await asyncio.sleep(random.random()*0.6 if ts else 0)
    os.kill(int(open('/dev/shm/bridge.pid').read()),signal.SIGKILL); say('KILLED'); await asyncio.sleep(1)
    open('/dev/shm/home','w').write(HOME); subprocess.run(['bash',os.environ['H']+'/bridge.sh',f'/out/record{n}'])
    for t in ts:
        try: say('WRITE CUT',str(await asyncio.wait_for(t,60))[:90])
        except Exception as e: say('WRITE CUT',repr(e)[:120])
async def main():
    await ctl[0].CommissionWithCode(code,N[0],DiscoveryType.DISCOVERY_NETWORK_ONLY); say('PAIRED',0); await watch(0)
    for i in range(1,4):
        p=await ctl[i-1].OpenCommissioningWindow(N[i-1],300,1000+i,100*i,CommissioningWindowPasscode.kTokenWithRandomPin)
        w=(await ctl[0].ReadAttribute(N[0],[(0,C.AdministratorCommissioning)]))[0][C.AdministratorCommissioning]; say('WINDOW',list(w.values())[-3:] if hasattr(w,'values') else w)
        await ctl[i].CommissionWithCode(p.setupManualCode,N[i],DiscoveryType.DISCOVERY_NETWORK_ONLY); say('PAIRED',i); await watch(i)
    await until('server is up',lambda: os.path.exists('/dev/shm/ha.up'),200)
    p=await ctl[2].OpenCommissioningWindow(N[2],300,5000,777,CommissioningWindowPasscode.kTokenWithRandomPin); open('/dev/shm/ha.code.new','w').write(p.setupManualCode); os.rename('/dev/shm/ha.code.new','/dev/shm/ha.code')
    await until('HA paired',lambda: os.path.exists('/dev/shm/ha.paired') and open('/dev/shm/ha.paired').read()=='yes',120)
    c=(await ctl[0].ReadAttribute(N[0],[(0,O.Attributes.CommissionedFabrics)]))[0][O][O.Attributes.CommissionedFabrics]; say('APPS',c)
    await asyncio.sleep(6); await all_told(1990)
    for i in range(4): say('LABEL',i,(await ctl[i].SendCommand(N[i],0,O.Commands.UpdateFabricLabel(f'App {i}'))).statusCode)
    for i in range(4): say('RULES',i,(await ctl[i].WriteAttribute(N[i],[(0,ACL.Attributes.Acl(acl(i+1)))]))[0].Status, len(await rules(i)))
    p=await ctl[0].OpenCommissioningWindow(N[0],300,1000,55,CommissioningWindowPasscode.kTokenWithRandomPin)
    try: await ctl[0].OpenCommissioningWindow(N[0],300,1000,56,CommissioningWindowPasscode.kTokenWithRandomPin); say('SECOND WINDOW opened?')
    except Exception as e: say('OK   second window refused',repr(e)[:80])
    await ctl[1].SendCommand(N[1],0,C.AdministratorCommissioning.Commands.RevokeCommissioning(),timedRequestTimeoutMs=5000); say('REVOKED')
    ts=[ctl[i].WriteAttribute(N[i],[(2,T.OccupiedHeatingSetpoint(2100+50*i))]) for i in range(4)]
    say('FOUR AT ONCE',[r[0].Status for r in await asyncio.gather(*ts)]); say('HA', str(await ha('write_attribute',{'attribute_path':'2/513/18','value':1950}))[:120])
    await until('all see the last',lambda: all(g.get((2,'OccupiedHeatingSetpoint'))==1950 for g in got))
    n=1
    for new in (4,2):
        before=len(await rules(3))
        await restart(n,[ctl[3].WriteAttribute(N[3],[(0,ACL.Attributes.Acl(acl(new)))])]); n+=1
        for i in range(4): ctl[i].ExpireSessions(N[i])
        t=time.time(); r=await rules(3); say('OK  ' if len(r) in (before,new) else 'WRONG','rules',before,'->',len(r),'wanted',new,'after',round(time.time()-t,1),'s')
        await all_told(1900+n,150)
        r=await asyncio.gather(*[ctl[i].ReadAttribute(N[i],[(0,O.Attributes.CurrentFabricIndex),(1,C.Descriptor.Attributes.PartsList)]) for i in range(4)]); say('INDEX',[list(x[0][O].values())[-1] for x in r],[list(x[1][C.Descriptor].values())[-1] for x in r])
    home('room 3 Study'); home('temp 3 1810'); await until('new room for all',lambda: all((g.get((1,'PartsList')) or [0])[-1]>3 for g in got)); say('PARTS',got[0].get((1,'PartsList')))
    say('HA REMOVES',str(await ha('remove_node',{}))[:100]); await asyncio.sleep(3)
    r=await ctl[1].SendCommand(N[1],0,O.Commands.RemoveFabric(fabricIndex=2)); say('REMOVE',r.statusCode); await asyncio.sleep(3)
    c=(await ctl[0].ReadAttribute(N[0],[(0,O.Attributes.CommissionedFabrics)]))[0][O][O.Attributes.CommissionedFabrics]; say('APPS LEFT',c)
    await restart(9); ctl[0].ExpireSessions(N[0]); c=(await ctl[0].ReadAttribute(N[0],[(0,O.Attributes.CommissionedFabrics)]))[0][O][O.Attributes.CommissionedFabrics]; say('APPS LEFT AFTER RESTART',c); say('ALL DONE')
try: asyncio.run(asyncio.wait_for(main(),500))
except BaseException as e: say('FAILED',repr(e)[:300]); import traceback; traceback.print_exc()
os._exit(0)
