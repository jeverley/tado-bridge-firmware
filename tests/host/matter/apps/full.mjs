// Run full_home: 16 rooms, 63 devices and hot water, through Home Assistant's Matter server.
import fs from 'fs';
const code=process.argv[2]; let ws; const t0=Date.now(); const T=()=>'## '+((Date.now()-t0)/1000).toFixed(1); const say=(...x)=>console.log(T(),...x);
const home=l=>{say('HOME',l); fs.writeFileSync('/dev/shm/home',l+'\n');}; const sleep=ms=>new Promise(r=>setTimeout(r,ms));
for(;;){ try{ ws=await new Promise((ok,no)=>{const w=new WebSocket('ws://127.0.0.1:5580/ws'); w.onopen=()=>ok(w); w.onerror=no;}); break;}catch(e){ if(Date.now()-t0>130000){console.log('NO SERVER');process.exit(1)} await sleep(300);}}
say('connected'); let id=0; const wait={}, got={}, ev=[];
ws.onmessage=m=>{const d=JSON.parse(m.data); if(d.message_id&&wait[d.message_id]){wait[d.message_id](d); return;} if(!d.event) return;
 if(d.event==='attribute_updated') got[d.data[1]]=d.data[2]; ev.push(d.event+':'+JSON.stringify(d.data).slice(0,60)); say('EVENT',d.event,JSON.stringify(d.data).slice(0,230));};
const cmd=(command,args)=>new Promise(r=>{const i=String(++id); wait[i]=r; ws.send(JSON.stringify({message_id:i,command,args}))});
const until=async(what,f,s=10)=>{const t=Date.now(); while(Date.now()-t<s*1000){ if(f()){say('OK  ',what,(Date.now()-t)/1000,'s');return;} await sleep(50);} say('MISSING',what);};
await cmd('start_listening',{});
let r=await cmd('commission_with_code',{code,network_only:true}); say(r.error_code!==undefined?'FAILED':'PAIRED',JSON.stringify(r).slice(0,300));
if(r.error_code===undefined){ const n=r.result.node_id; await sleep(3000);
 r=await cmd('get_node',{node_id:n}); fs.writeFileSync('/out/node.json',JSON.stringify(r.result));
 const w=async(p,v)=>{const r=await cmd('write_attribute',{node_id:n,attribute_path:p,value:v}); say('WRITE',p,v,JSON.stringify(r.result??r).slice(0,200));};
 const c=async(ep,cl,name,payload)=>{const r=await cmd('device_command',{node_id:n,endpoint_id:ep,cluster_id:cl,command_name:name,payload}); say('COMMAND',ep,name,JSON.stringify(r).slice(0,200));};
 await sleep(20000); r=await cmd('get_node',{node_id:n}); fs.writeFileSync('/out/full.json',JSON.stringify(r.result)); say('attributes',Object.keys(r.result.attributes).length,'parts',(r.result.attributes['1/29/3']??[]).length);
 const e63=Object.entries(r.result.attributes).find(([k,v])=>/^[0-9]+.57.5$/.test(k)&&v==='Room number 15 TRV 3'); say('last',JSON.stringify(e63));
 home('temp 63 2222'); await until('change in a full home',()=>got[e63[0].split('/')[0]+'/1026/0']===2222,20);
 r=await cmd('remove_node',{node_id:n}); say('REMOVE',JSON.stringify(r).slice(0,200)); await sleep(3000); say('ALL DONE');}
process.exit(0);
