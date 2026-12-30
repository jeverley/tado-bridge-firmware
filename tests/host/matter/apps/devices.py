# Run devices_sdk: the official controller pairs, and watches while devices, the hot water and its
# week change at home and by the app.
import asyncio, os, sys, time
import chip.native, chip.logging
from chip.ChipStack import ChipStack
import chip.CertificateAuthority as CA
import chip.clusters as C
from chip.clusters.Types import NullValue
from chip.ChipDeviceCtrl import DiscoveryType
code=sys.argv[1]
chip.native.Init()
stack=ChipStack(persistentStoragePath='/dev/shm/chip.json', enableServerInteractions=False)
m=CA.CertificateAuthorityManager(stack); a=m.NewCertificateAuthority(); f=a.NewFabricAdmin(vendorId=0xFFF1,fabricId=1)
ctl=f.NewController(nodeId=112233,paaTrustStorePath=os.environ['W']+'/paa')
N=0x4321; t0=time.time()
def say(*x): print('##',round(time.time()-t0,1),*x,flush=True)
def home(line): say('HOME',line); open('/dev/shm/home','w').write(line+'\n')
T=C.Thermostat; A=T.Attributes; B=C.BridgedDeviceBasicInformation
got={}
def told(path,tr):
    v=tr.GetAttribute(path); got[(path.Path.EndpointId,path.AttributeName[0].upper()+path.AttributeName[1:])]=v; say('TOLD',path.Path.EndpointId,path.AttributeName,v)
async def until(what,f,s=8):
    t=time.time()
    while time.time()-t<s:
        if f(): say('OK  ',what,round(time.time()-t,2),'s'); return
        await asyncio.sleep(0.05)
    say('MISSING',what)
async def main():
    await ctl.CommissionWithCode(code,N,DiscoveryType.DISCOVERY_NETWORK_ONLY); say('PAIRED')
    sub=await ctl.ReadAttribute(N,[('*')],reportInterval=(0,10),keepSubscriptions=False)
    say('SUBSCRIBED',sub.GetReportingIntervalsSeconds())
    d=sub.GetAttributes()
    for ep in d:
        if ep: 
            for cl in d[ep]: say(ep,cl.__name__,{k.__name__:v for k,v in d[ep][cl].items()})
    sub.SetAttributeUpdateCallback(told); sub.SetErrorCallback(lambda e,t: say('ERROR',e)); sub.SetResubscriptionAttemptedCallback(lambda t,e,n: say('RESUBSCRIBE',e,n))
    lab={}
    async def names():
        d=await ctl.ReadAttribute(N,[B]); lab.clear()
        for ep in d: lab[d[ep][B][B.Attributes.NodeLabel]]=ep
        say('NAMES',dict(lab))
    P=C.PowerSource; H=C.OnOff
    await names(); trv,wall,water=lab['Lounge TRV'],lab['Lounge wall thermostat'],lab['Hot water']
    home('temp 20 2150'); await until('TRV temperature',lambda: got.get((trv,'MeasuredValue'))==2150)
    home('battery 2 2500'); await until('battery',lambda: got.get((lab['Kitchen TRV'],'BatPercentRemaining')) is not None)
    home('fault 20 13'); await until('battery low',lambda: got.get((trv,'BatChargeLevel'))==2)
    home('fault 20 0'); await until('battery fine',lambda: got.get((trv,'BatChargeLevel'))==0)
    home('quiet 20'); await until('TRV quiet',lambda: got.get((trv,'Reachable'))==False); say('its zone',got.get((2,'Reachable')))
    home('heard 20'); await until('TRV heard',lambda: got.get((trv,'Reachable'))==True)
    home('quiet 2'); await until('the zone with its only TRV quiet',lambda: got.get((lab['Kitchen'],'Reachable'))==False)
    home('heard 2'); await until('that zone again',lambda: got.get((lab['Kitchen'],'Reachable'))==True)
    evs=[]
    es=await ctl.ReadEvent(N,[(water,C.WaterHeaterManagement,1)],reportInterval=(0,10),keepSubscriptions=True)
    es.SetEventUpdateCallback(lambda e,t: (evs.append(e),say('EVENT',e.Header.EventNumber,e.Data)))
    allev=await ctl.ReadEvent(N,[('*')]); 
    for e in allev: say('HAD',e.Header.EndpointId,e.Header.EventNumber,e.Header.Priority,e.Data,e.Status)
    names_=[type(e.Data).__name__ for e in allev]; nums=[e.Header.EventNumber for e in allev]
    say('OK   all events read' if {'StartUp','BootReason','AccessControlEntryChanged','ReachableChanged'}<=set(names_) and nums==sorted(set(nums)) else 'WRONG events',names_,nums)
    late=await ctl.ReadEvent(N,[('*')],eventNumberFilter=nums[-2]); say('OK   from a number on' if [e.Header.EventNumber for e in late]==nums[-2:] else 'WRONG filter',late)
    EW=C.WaterHeaterManagement.Events
    def ev_(i,t,**k): return len(evs)==i+1 and type(evs[i].Data) is t and all(getattr(evs[i].Data.boostInfo,x)==v for x,v in k.items())
    W=C.WaterHeaterManagement; WM=C.WaterHeaterMode; X=W.Structs.WaterHeaterBoostInfoStruct
    say('TYPES',got.get((water,'DeviceTypeList')),(await ctl.ReadAttribute(N,[(water,C.Descriptor)]))[water])
    def is_(on,boost,mode): return got.get((water,'SystemMode'))==(4 if on else 0) and got.get((water,'BoostState'))==boost and got.get((water,'CurrentMode'))==mode
    await ctl.WriteAttribute(N,[(water,A.SystemMode(4))]); await until('hot water on by the app',lambda: is_(True,0,1))
    home('water off'); await until('hot water off at home',lambda: is_(False,0,0))
    r=await ctl.SendCommand(N,water,WM.Commands.ChangeToMode(newMode=2)); say('NO SCHEDULE',r); say('OK   refused in words' if r.status==3 and r.statusText else 'WRONG mode')
    home('water plan off'); await until('its schedule',lambda: got.get((water,'CurrentMode'))==2)
    await ctl.SendCommand(N,water,W.Commands.Boost(boostInfo=X(duration=9))); await until('boost',lambda: is_(True,1,2)); await until('event boost started',lambda: ev_(0,EW.BoostStarted,duration=9,oneShot=None,emergencyBoost=None,temporarySetpoint=None))
    await until('boost over',lambda: is_(False,0,2),16); await until('event boost ended',lambda: ev_(1,EW.BoostEnded))
    await ctl.SendCommand(N,water,W.Commands.Boost(boostInfo=X(duration=600,oneShot=True,emergencyBoost=True,temporarySetpoint=5500))); await until('boost again',lambda: is_(True,1,2)); await until('event with all it was asked',lambda: ev_(2,EW.BoostStarted,duration=600,oneShot=True,emergencyBoost=True,temporarySetpoint=5500))
    await ctl.SendCommand(N,water,W.Commands.CancelBoost()); await until('boost stopped',lambda: is_(False,0,2)); await until('event boost stopped',lambda: ev_(3,EW.BoostEnded)); es.Shutdown()
    r=await ctl.SendCommand(N,water,WM.Commands.ChangeToMode(newMode=1)); say('MODE',r); await until('mode on',lambda: is_(True,0,1))
    r=await ctl.SendCommand(N,water,WM.Commands.ChangeToMode(newMode=2)); await until('mode schedule',lambda: is_(False,0,2))
    ST=C.Thermostat.Structs.ScheduleStruct; TR=C.Thermostat.Structs.ScheduleTransitionStruct; SC=A.Schedules
    async def atom(kind,**k):
        r=await ctl.SendCommand(N,water,C.Thermostat.Commands.AtomicRequest(requestType=kind,attributeRequests=[0x51],**k)); return r.statusCode, r.attributeStatus[0].statusCode
    async def have(): return (await ctl.ReadAttribute(N,[(water,SC)]))[water][C.Thermostat][SC]
    h=(await have())[0].scheduleHandle; mine=[TR(dayOfWeek=0x7F,transitionTime=360,heatingSetpoint=5500),TR(dayOfWeek=0x3E,transitionTime=450,systemMode=0),TR(dayOfWeek=0x41,transitionTime=600,systemMode=0)]
    b=await atom(0,timeout=30000); w=await ctl.WriteAttribute(N,[(water,SC([ST(scheduleHandle=h,systemMode=4,transitions=mine,builtIn=False)]))]); e=await atom(1); l=await have()
    key=lambda l: sorted((t.dayOfWeek,t.transitionTime,t.heatingSetpoint if t.systemMode is None else t.systemMode) for t in l)
    say('OK  ' if b==(0,0) and w[0].Status==0 and e==(0,0) and len(l)==1 and key(l[0].transitions)==key(mine) else 'WRONG','the week of the hot water',b,w,e,l)
    b=await atom(0,timeout=30000); w=await ctl.WriteAttribute(N,[(water,SC([ST(scheduleHandle=h,systemMode=4,transitions=[TR(dayOfWeek=0x7F,transitionTime=360,heatingSetpoint=6000)],builtIn=False)]))]); e=await atom(2)
    l=await have(); say('OK  ' if [x.Status for x in w]==[0,0x87] and e==(0,0) and len(l)==1 and key(l[0].transitions)==key(mine) else 'WRONG','60 C refused with a relay, and the week stays',w,e)
    r=await ctl.ReadAttribute(N,[(water,A.LocalTemperature)]); v=r[water][T][A.LocalTemperature]; say('OK   water temperature empty' if v==NullValue else 'WRONG',v)
    r=await ctl.WriteAttribute(N,[(water,A.OccupiedHeatingSetpoint(2100))]); say('OK   21 refused' if r[0].Status!=0 else 'WRONG 21',r)
    home('water wired 71'); await until('limits of OpenTherm',lambda: got.get((water,'AbsMinHeatSetpointLimit'))==3000 and got.get((water,'AbsMaxHeatSetpointLimit'))==6500)
    home('water measures 4812'); await until('water temperature',lambda: got.get((water,'LocalTemperature'))==4812)
    await ctl.WriteAttribute(N,[(water,A.OccupiedHeatingSetpoint(5000))]); await until('hot water at 50',lambda: is_(True,0,1) and got.get((water,'OccupiedHeatingSetpoint'))==5000)
    r=await ctl.WriteAttribute(N,[(water,A.OccupiedHeatingSetpoint(6600))]); say('OK   66 refused' if r[0].Status!=0 else 'WRONG 66',r)
    await ctl.SendCommand(N,water,W.Commands.Boost(boostInfo=X(duration=600,temporarySetpoint=6000))); await until('boost at 60',lambda: is_(True,1,1))
    v=(await ctl.ReadAttribute(N,[(water,A.OccupiedHeatingSetpoint)]))[water][T][A.OccupiedHeatingSetpoint]; say('OK   target stays 50' if v==5000 else 'WRONG target',v)
    await ctl.SendCommand(N,water,W.Commands.CancelBoost()); await until('boost at 60 over',lambda: is_(False,0,2))
    home('water max 6000'); await until('limit of the boiler',lambda: got.get((water,'AbsMaxHeatSetpointLimit'))==6000)
    r=await ctl.WriteAttribute(N,[(water,B.Attributes.NodeLabel('Cylinder'))]); await until('hot water renamed',lambda: got.get((water,'NodeLabel'))=='Cylinder')
    r=await ctl.WriteAttribute(N,[(trv,B.Attributes.NodeLabel('Mine'))]); say('WRITE a TRVs name',r)
    n=max(lab.values())+1
    home('valve 21 1'); home('serial 21 VA2123456789'); home('temp 21 2222'); await until('TRV added',lambda: got.get((n,'NodeLabel'))=='Lounge TRV 2' and n in got.get((1,'PartsList'),[]))
    home('valve 21 2'); await until('TRV moved',lambda: got.get((n,'NodeLabel'))=='Kitchen TRV 2')
    home('leave 21'); await until('TRV removed',lambda: n not in got.get((1,'PartsList')))
    home('valve 21 1'); home('serial 21 VA3123456789'); await until('another in its slot',lambda: got.get((n+1,'NodeLabel'))=='Lounge TRV 2')
    home('water none'); await until('no hot water',lambda: water not in got.get((1,'PartsList')))
    home('water off'); await until('hot water again',lambda: water in got.get((1,'PartsList')))
    ctl.ExpireSessions(N); sub.Shutdown()
    r=await ctl.ReadAttribute(N,[(2,A.LocalTemperature)]); say('new connection',r); say('ALL DONE')
try: asyncio.run(asyncio.wait_for(main(),200))
except BaseException as e: say('FAILED',repr(e))
import os; os._exit(0)
