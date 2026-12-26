# Run five_weeks: five apps write and read 16 full weeks at once.
import asyncio, sys, time, os, json, signal, subprocess, random
import chip.native, glob, ctypes
from chip.ChipStack import ChipStack
import chip.CertificateAuthority as CA
import chip.clusters as C
from chip.clusters.Types import NullValue as Null
from chip.ChipDeviceCtrl import DiscoveryType, ChipDeviceController
CommissioningWindowPasscode=ChipDeviceController.CommissioningWindowPasscode
code=sys.argv[1]; chip.native.Init(); ctypes.CDLL(chip.native.FindNativeLibraryPath(chip.native.Library.CONTROLLER)).pychip_logging_SetLogFilter(1)
stack=ChipStack(persistentStoragePath='/dev/shm/chip.json', enableServerInteractions=False)
m=CA.CertificateAuthorityManager(stack); ctl=[]
for i in range(4):
    a=m.NewCertificateAuthority(); f=a.NewFabricAdmin(vendorId=0xFFF1+i,fabricId=1)
    ctl.append(f.NewController(nodeId=112233,paaTrustStorePath=os.environ['W']+'/paa'))
N=[0x4321+i for i in range(4)]; t0=time.time(); T=C.Thermostat.Attributes; B=C.BridgedDeviceBasicInformation.Attributes; O=C.OperationalCredentials; ACL=C.AccessControl
oops=[]
def say(*x):
    if str(x[0]) in ('WRONG','MISSING'): oops.append(x[0])
    print('##',round(time.time()-t0,1),*x,flush=True)
def home(l): say('HOME',l); open('/dev/shm/home','w').write(l+'\n')
told_at=[0]*4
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

TC=C.Thermostat; ST=TC.Structs.ScheduleStruct; TR=TC.Structs.ScheduleTransitionStruct
def week(seed): # 84 different changes, in the longest numbers
    return [TR(dayOfWeek=1<<(i//12),transitionTime=0 if i%12==0 else i%12+256+12*(i//12),heatingSetpoint=500+(i*13+seed)%200*10) for i in range(84)]
def key(l): return sorted((t.dayOfWeek,t.transitionTime,t.heatingSetpoint) for t in l)
async def atomic(i,ep,kind,**k): 
    r=await ctl[i].SendCommand(N[i],ep,TC.Commands.AtomicRequest(requestType=kind,attributeRequests=[0x51],**k)); return r.statusCode, r.attributeStatus[0].statusCode
async def put(i,ep,seed,h=Null):
    a=await atomic(i,ep,0,timeout=30000)
    if a[0]!=0: return ('begin',a)
    w=await ctl[i].WriteAttribute(N[i],[(ep,T.Schedules([ST(scheduleHandle=h,systemMode=4,transitions=week(seed),builtIn=False)]))])
    if w[0].Status!=0: return ('write',w[0].Status)
    return ('commit',await atomic(i,ep,1))
async def again(f):
    for k in range(5):
        try: return await f()
        except Exception as e:
            if 'BUSY' not in str(e): raise
            say('BUSY, again',k); await asyncio.sleep(1)
async def main():
    await ctl[0].CommissionWithCode(code,N[0],DiscoveryType.DISCOVERY_NETWORK_ONLY); say('PAIRED',0)
    for i in range(1,4):
        p=await ctl[i-1].OpenCommissioningWindow(N[i-1],300,1000+i,100*i,CommissioningWindowPasscode.kTokenWithRandomPin)
        await ctl[i].CommissionWithCode(p.setupManualCode,N[i],DiscoveryType.DISCOVERY_NETWORK_ONLY); say('PAIRED',i)
    await until('server is up',lambda: os.path.exists('/dev/shm/ha.up'),200)
    p=await ctl[2].OpenCommissioningWindow(N[2],300,5000,777,CommissioningWindowPasscode.kTokenWithRandomPin); open('/dev/shm/ha.code.new','w').write(p.setupManualCode); os.rename('/dev/shm/ha.code.new','/dev/shm/ha.code')
    await until('HA paired',lambda: os.path.exists('/dev/shm/ha.paired') and open('/dev/shm/ha.paired').read()=='yes',150)
    A=C.BridgedDeviceBasicInformation; r=await ctl[0].ReadAttribute(N[0],[A.Attributes.NodeLabel]); eps={v[A][A.Attributes.NodeLabel]:e for e,v in r.items()}; eps={int(k.split()[1]):e for k,e in eps.items()}; say('ROOMS',len(eps))
    for i in range(4): await watch(i)
    bad=[]
    for n in range(1,17):
        t=time.time(); r=await put(n%4,eps[n],n)
        if r!=('commit',(0,0)): bad.append((n,r))
        if n<3: say('WRITTEN',n,r,round(time.time()-t,2),'s')
    say('WRONG' if bad else 'OK  ','16 full weeks written by four apps',bad)
    r=await asyncio.gather(*[put(i,eps[1+i],50+i,(await ctl[i].ReadAttribute(N[i],[(eps[1+i],T.Schedules)]))[eps[1+i]][TC][T.Schedules][0].scheduleHandle) for i in range(4)]); say('FOUR AT ONCE',r)
    wins=[i for i in range(4) if r[i]==('commit',(0,0))]; say('OK  ' if wins else 'WRONG','at least one saved, the weeks are compared next, winners',wins)
    want={n:key(week(50+n-1 if n-1 in wins else n)) for n in range(1,17)}
    async def all_of(i):
        t=time.time(); r=await again(lambda: ctl[i].ReadAttribute(N[i],[T.Schedules])); ok=len(r)==16 and all(len(r[eps[n]][TC][T.Schedules])==1 and key(r[eps[n]][TC][T.Schedules][0].transitions)==want[n] for n in want); return ok,round(time.time()-t,1)
    async def ha_all():
        t=time.time(); r=await ha('read_attribute',{'attribute_path':'*/513/81'}); x=r.get('result') or {}; return len(x)==16 and all(len(v)==1 and len(v[0]['4'])==84 for v in x.values()),round(time.time()-t,1), str(r)[:80]
    r=await asyncio.gather(*[all_of(i) for i in range(4)],ha_all()); say('OK  ' if all(x[0] for x in r) else 'WRONG','five apps read 16 full weeks at once',r)
    await asyncio.sleep(5); say('OK  ' if all(sum(1 for (e,a) in g if a=='Schedules')==16 for g in got) else 'WRONG','each app was told of every week',[sum(1 for (e,a) in g if a=='Schedules') for g in got])
    say('ALL DONE' if not bad and not oops else 'FAILED')
try: asyncio.run(asyncio.wait_for(main(),700))
except BaseException as e: say('FAILED',repr(e)[:300]); import traceback; traceback.print_exc()
os._exit(0)
