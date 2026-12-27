# Run groups: the official controller sets up a group and sets its rooms and the hot water by
# multicast. The keys are a pattern made up for this.
import asyncio, os, sys, time
import chip.native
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
T=C.Thermostat; A=T.Attributes; B=C.BridgedDeviceBasicInformation; G=C.Groups; K=C.GroupKeyManagement; H=C.OnOff; AC=C.AccessControl
got={}
def told(path,tr):
    v=tr.GetAttribute(path); got[(path.Path.EndpointId,path.AttributeName[0].upper()+path.AttributeName[1:])]=v; say('TOLD',path.Path.EndpointId,path.AttributeName,v)
def ok(what,x): say('OK  ' if x else 'MISSING',what)
async def until(what,f,s=8):
    t=time.time()
    while time.time()-t<s:
        if f(): say('OK  ',what,round(time.time()-t,2),'s'); return
        await asyncio.sleep(0.05)
    say('MISSING',what)
async def main():
    await ctl.CommissionWithCode(code,N,DiscoveryType.DISCOVERY_NETWORK_ONLY); say('PAIRED')
    sub=await ctl.ReadAttribute(N,[('*')],reportInterval=(0,10),keepSubscriptions=False)
    sub.SetAttributeUpdateCallback(told)
    d=sub.GetAttributes(); lab={d[ep][B][B.Attributes.NodeLabel]:ep for ep in d if B in d[ep]}; say(lab)
    say({k.__name__:v for k,v in d[0][K].items()}); say({k.__name__:v for k,v in d[2][G].items()})
    L,Ki,W=lab['Lounge'],lab['Kitchen'],lab['Hot water']
    ctl.InitGroupTestingData()
    g=0x0101; s=0x01a1; key=lambda b: bytes(range(b,b+16))
    r=await ctl.SendCommand(N,0,K.Commands.KeySetWrite(K.Structs.GroupKeySetStruct(groupKeySetID=s,groupKeySecurityPolicy=K.Enums.GroupKeySecurityPolicyEnum.kTrustFirst,
        epochKey0=key(0xa0),epochStartTime0=1110000,epochKey1=key(0xb0),epochStartTime1=1110001,epochKey2=key(0xc0),epochStartTime2=1110002)))
    say('KEYS',r); r=await ctl.SendCommand(N,0,K.Commands.KeySetRead(s)); ok('the keys are not told, their times are',r.groupKeySet.epochKey0 is NullValue and r.groupKeySet.epochStartTime2==1110002)
    r=await ctl.SendCommand(N,0,K.Commands.KeySetReadAllIndices()); ok('key sets',list(r.groupKeySetIDs)==[0,s])
    r=await ctl.WriteAttribute(N,[(0,K.Attributes.GroupKeyMap([K.Structs.GroupKeyMapStruct(groupId=g,groupKeySetID=s,fabricIndex=1)]))]); say('MAP',r)
    for e in (L,Ki,W):
        r=await ctl.SendCommand(N,e,G.Commands.AddGroup(g,'All')); ok(f'{e} in the group',r.status==0 and r.groupID==g)
    acl=(await ctl.ReadAttribute(N,[(0,AC.Attributes.Acl)]))[0][AC][AC.Attributes.Acl]
    e=AC.Structs.AccessControlEntryStruct(privilege=4,authMode=3,subjects=[g],targets=NullValue)
    r=await ctl.WriteAttribute(N,[(0,AC.Attributes.Acl(list(acl)+[e]))]); say('RULES',r)
    r=(await ctl.ReadAttribute(N,[(0,K)]))[0][K]; say(r)
    await asyncio.sleep(2); say('GROUP')
    ctl.WriteGroupAttribute(g,[(A.OccupiedHeatingSetpoint(2250),0)] if False else [(A.OccupiedHeatingSetpoint(2250),)])
    await until('both rooms at 22.5',lambda: got.get((L,'OccupiedHeatingSetpoint'))==2250 and got.get((Ki,'OccupiedHeatingSetpoint'))==2250)
    ctl.SendGroupCommand(g,T.Commands.SetpointRaiseLower(mode=0,amount=-10))
    await until('both a degree lower',lambda: got.get((L,'OccupiedHeatingSetpoint'))==2150 and got.get((Ki,'OccupiedHeatingSetpoint'))==2150)
    ctl.WriteGroupAttribute(g,[(A.SystemMode(0),)]); await until("all off",lambda: [got.get((x,"SystemMode"),0) for x in (L,Ki,W)]==[0,0,0] and (L,"SystemMode") in got); ctl.WriteGroupAttribute(g,[(A.SystemMode(4),)]); await until("all on",lambda: [got.get((x,"SystemMode")) for x in (L,Ki,W)]==[4,4,4])
    for i in range(5): ctl.SendGroupCommand(g,T.Commands.SetpointRaiseLower(mode=0,amount=2)); await asyncio.sleep(0.4)
    await until('five in a row',lambda: got.get((L,'OccupiedHeatingSetpoint'))==2250 and got.get((Ki,'OccupiedHeatingSetpoint'))==2250)
    r=await ctl.SendCommand(N,Ki,G.Commands.RemoveGroup(g)); ok('the kitchen leaves',r.status==0)
    ctl.SendGroupCommand(g,T.Commands.SetpointRaiseLower(mode=0,amount=-30)); await until('the lounge alone',lambda: got.get((L,'OccupiedHeatingSetpoint'))==1950)
    await asyncio.sleep(1); ok('the kitchen stays',got.get((Ki,'OccupiedHeatingSetpoint'))==2250)
    r=await ctl.WriteAttribute(N,[(0,AC.Attributes.Acl(list(acl)))]); ctl.WriteGroupAttribute(g,[(A.SystemMode(0),)]); await asyncio.sleep(3); ok("without a rule nothing",got.get((W,"SystemMode"))==4)
    r=await ctl.SendCommand(N,0,K.Commands.KeySetRemove(s)); say('KEYS GONE',r)
    r=(await ctl.ReadAttribute(N,[(0,K)]))[0][K]; say(r)
    sub.Shutdown(); say('ALL DONE')
try: asyncio.run(asyncio.wait_for(main(),200))
except BaseException as e: say('FAILED',repr(e))
import os; os._exit(0)
