// Home Assistant's Matter server as one of five apps: does what five.py and weeks.py ask for
// through files in /dev/shm.
import fs from 'fs';
const t0=Date.now(); const say=(...x)=>console.log('## '+((Date.now()-t0)/1000).toFixed(1),...x); const sleep=ms=>new Promise(r=>setTimeout(r,ms)); let ws;
for(;;){ try{ ws=await new Promise((ok,no)=>{const w=new WebSocket('ws://127.0.0.1:5580/ws'); w.onopen=()=>ok(w); w.onerror=no;}); break;}catch(e){ if(Date.now()-t0>200000){say('NO SERVER');process.exit(1)} await sleep(300);}}
say('connected'); fs.writeFileSync('/dev/shm/ha.up','1'); let id=0; const wait={};
ws.onmessage=m=>{const d=JSON.parse(m.data); if(d.message_id&&wait[d.message_id]){wait[d.message_id](d); return;} if(!d.event) return;
 if(d.event==='attribute_updated') fs.appendFileSync('/dev/shm/ha.log',d.data[1]+'='+JSON.stringify(d.data[2])+'\n'); say('EVENT',d.event,JSON.stringify(d.data).slice(0,160));};
const cmd=(command,args)=>new Promise(r=>{const i=String(++id); wait[i]=r; ws.send(JSON.stringify({message_id:i,command,args}))});
await cmd('start_listening',{});
while(!fs.existsSync('/dev/shm/ha.code')) await sleep(200);
const code=fs.readFileSync('/dev/shm/ha.code','utf8').trim();
let r=await cmd('commission_with_code',{code,network_only:true}); say(r.error_code!==undefined?'FAILED':'PAIRED',JSON.stringify(r).slice(0,200));
fs.writeFileSync('/dev/shm/ha.paired',r.error_code===undefined?'yes':'no'); const n=r.result?.node_id;
for(;;){ if(fs.existsSync('/dev/shm/ha.do')){ const j=JSON.parse(fs.readFileSync('/dev/shm/ha.do','utf8')); fs.unlinkSync('/dev/shm/ha.do'); r=await cmd(j[0],{node_id:n,...j[1]}); say('DID',j[0],JSON.stringify(r).slice(0,300)); fs.writeFileSync('/dev/shm/ha.done.new',JSON.stringify(r)); fs.renameSync('/dev/shm/ha.done.new','/dev/shm/ha.done'); } await sleep(100); }
