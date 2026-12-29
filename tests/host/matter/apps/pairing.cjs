// Run pairing: the pairing journey from an empty home, on the config page and in two apps at once: Home
// Assistant's Matter server, which is told of changes, and the official controller (page_apps.py).
const {chromium}=require('playwright'), fs=require('fs');
const t0=Date.now(), say=(...x)=>console.log('##',((Date.now()-t0)/1000).toFixed(1),...x), sleep=ms=>new Promise(r=>setTimeout(r,ms));
let bad=0; const ok=(what,v,...x)=>{ if(!v) bad++; say(v?'OK  ':'WRONG',what,...x); };
const until=async(what,f,s=30)=>{ const t=Date.now(); let v,e; while(Date.now()-t<s*1000){ v=await f().catch(x=>{e=x;}); if(v){ ok(what,true,((Date.now()-t)/1000).toFixed(1),'s'); return v;} await sleep(200);} ok(what,false,e?e.message.slice(0,150):''); };
async function app(limit,...c){ try{fs.unlinkSync('/dev/shm/ans')}catch{} fs.writeFileSync('/dev/shm/do',JSON.stringify([limit,...c])+'\n');
  for(let i=0;i<(limit+20)*10;i++){ if(fs.existsSync('/dev/shm/ans')) return JSON.parse(fs.readFileSync('/dev/shm/ans')); await sleep(100);} return ['none']; }
(async()=>{
  let ws; for(;;){ try{ ws=await new Promise((y,n)=>{const w=new WebSocket('ws://127.0.0.1:5580/ws'); w.onopen=()=>y(w); w.onerror=n;}); break;}catch(e){ if(Date.now()-t0>150000){say('NO SERVER FAILED');process.exit(1)} await sleep(300);} }
  while(!fs.existsSync('/dev/shm/ctl.up')) await sleep(200);
  let id=0; const wait={}, ev=[]; ws.onmessage=m=>{const d=JSON.parse(m.data); if(d.message_id&&wait[d.message_id]) return wait[d.message_id](d); if(d.event){ ev.push(d); say('EVENT',d.event,JSON.stringify(d.data).slice(0,150)); }};
  const cmd=(command,args)=>new Promise(r=>{const i=String(++id); wait[i]=r; ws.send(JSON.stringify({message_id:i,command,args}))});
  await cmd('start_listening',{});
  const line=l=>{say('HOME',l); fs.writeFileSync('/dev/shm/button',l+'\n');};
  const b=await chromium.launch(), p=await b.newPage({viewport:{width:420,height:760},deviceScaleFactor:2}); p.setDefaultTimeout(30000);
  p.on('pageerror',e=>ok('page error',false,e.message)); const shot=n=>p.screenshot({path:'/out/'+n+'.png',fullPage:true});
  line('none'); await p.goto('http://127.0.0.1:8080/'); await p.click('#ask'); await sleep(1500); line(''); await p.waitForSelector('#home:visible');

  /* on the page */
  const card=n=>p.locator('#list section').filter({has:p.getByRole('heading',{name:n,exact:true})}), fresh=p.locator('section.new'), tab=()=>p.innerText('nav button');
  const zones=()=>p.evaluate(()=>call('GET','home').then(h=>h.zones));
  const answer=n=>p.locator('#keys button').nth(n).click();
  const rename=async(from,to)=>{ await card(from).getByRole('button',{name:'Rename'}).click(); await p.fill('#name',to); await answer(0); };
  /* in the apps: {number: [name, its device types]}, without the bridge itself and the list of devices */
  let n; const node=async()=>(await cmd('get_node',{node_id:n})).result.attributes;
  const label=(a,name)=>{ const k=Object.keys(a).find(k=>/^\d+.57.5$/.test(k)&&a[k]===name); return k?+k.split('/')[0]:0; };
  const type=(a,e)=>(a[e+'/29/0']||[]).map(t=>t[0]??t.deviceType);
  const thermostats=a=>Object.keys(a).filter(k=>/^\d+.29.0$/.test(k)).map(k=>+k.split('/')[0]).filter(e=>type(a,e).includes(0x301)).map(e=>a[e+'/57/5']).sort();
  const same=async(what,want)=>{ want=JSON.stringify([...want].sort()); await until(what+': Home Assistant has '+want,async()=>JSON.stringify(thermostats(await node()))===want);
    const r=await app(25,'thermostats',0); ok('the official controller too',r[0]==='ok'&&JSON.stringify(r[1].sort())===want,JSON.stringify(r)); };
  const write=(e,path,value)=>cmd('write_attribute',{node_id:n,attribute_path:e+'/'+path,value});

  ok('nothing is paired',(await zones()).length===0&&(await p.innerText('#list')).includes('No zones. To pair a device'));
  const code=async()=>{ await p.getByRole('button',{name:'Add an app'}).click(); await p.waitForFunction(()=>/^\d{4}-\d{3}-\d{4}$/.test(document.querySelector('.code')?.textContent)); return (await p.locator('.code').textContent()).replaceAll('-',''); };
  let r=await cmd('commission_with_code',{code:await code(),network_only:true}); ok('Home Assistant pairs with an empty home',r.result!==undefined,JSON.stringify(r).slice(0,150)); n=r.result.node_id;
  await p.locator('nav button',{hasText:'Bridge'}).click(); r=await app(60,'pair',0,await code()); ok('and the official controller',r[0]==='ok',JSON.stringify(r)); await p.locator('nav button',{hasText:'Zones'}).click();
  await same('nothing yet',[]);

  line('valve'); await until('the page has the new zone',async()=>await fresh.count()===1&&await card('Zone 1').count()===1); ok('counted in the tab',await tab()==='Zones (1)',await tab()); await shot('1-first');
  await same('the first valve',['Zone 1']); let a=await node(); const first=label(a,'Zone 1'); say('NAMES',JSON.stringify(Object.fromEntries(Object.entries(a).filter(([k])=>/.57.5$/.test(k)))));

  await rename('Zone 1','Study'); await until('renamed on the page',async()=>(await node())[first+'/57/5']==='Study'); await same('the same thermostat',['Study']);
  r=await write(first,'57/5','Office'); await until('renamed in an app, the page has it',async()=>await card('Office').count()===1); ok('still new',await fresh.count()===1);
  await same('the other app too',['Office']); a=await node(); ok('its valve is called after it',label(a,'Office TRV')!==0);

  line('receiver'); await until('the receiver controls it',async()=>typeof (await zones())[0].controller==='number'); await same('no thermostat of its own',['Office']);
  await write(first,'513/18',2150); await until('its target from an app',async()=>(await node())[first+'/513/18']===2150);
  line('thermostat'); await until('a zone for the wall thermostat',async()=>await card('Zone 2').count()===1); await same('two zones',['Office','Zone 2']); const second=label(await node(),'Zone 2');

  await card('Office').getByRole('button',{name:'Done',exact:true}).click(); await until('done with one',async()=>await fresh.count()===1); await same('nothing changes',['Office','Zone 2']);
  line('valve'); await until('a third zone',async()=>await card('Zone 3').count()===1); await same('three zones',['Office','Zone 2','Zone 3']); a=await node(); const third=label(a,'Zone 3'), moved=label(a,'Zone 3 TRV'); await shot('2-three');
  ok('each has a number of its own',new Set([first,second,third,moved]).size===4,[first,second,third,moved].join(' '));

  /* joined: "Same room as another device?" */
  const menu=card('Zone 3').getByLabel('Same room as another device?'), says=await menu.locator('option').allInnerTexts(); say('MENU',says.join(' | '));
  const kept=a=>JSON.stringify(Object.entries(a).filter(([k])=>[first,second].includes(+k.split('/')[0])&&!/^\d+.(1026|1029|29)./.test(k))), was=kept(a); ev.length=0;
  await menu.selectOption({index:says.findIndex(x=>x.includes('Office'))}); const text=await p.innerText('#box'); ok('it says what goes',text.includes('Delete Zone 3?')&&text.includes('will disappear from your apps'),text.replace(/\s+/g,' ')); await shot('3-join');
  await answer(1); await sleep(1500); ok('Cancel keeps it',(await zones()).length===3);
  await menu.selectOption({index:says.findIndex(x=>x.includes('Office'))}); await answer(0); await until('it goes on the page',async()=>await card('Zone 3').count()===0);
  await same('its thermostat goes',['Office','Zone 2']); ok('Home Assistant is told so',ev.some(e=>e.event==='endpoint_removed'&&e.data.endpoint_id===third)); ok('and of no other one',!ev.some(e=>/^endpoint/.test(e.event)&&e.data.endpoint_id!==third));
  await until('its valve is the other zone\'s',async()=>(await node())[moved+'/57/5']==='Office TRV 2'); a=await node(); ok('the others are as they were',kept(a)===was&&a[first+'/513/18']===2150);
  if(kept(a)!==was){ const o=new Map(JSON.parse(was)); for(const [k,v] of JSON.parse(kept(a))) if(JSON.stringify(o.get(k))!==JSON.stringify(v)) say('CHANGED',k,JSON.stringify(o.get(k)),JSON.stringify(v)); }

  line('valve'); await until('the next one',async()=>await card('Zone 3').count()===1); await same('the same name again',['Office','Zone 2','Zone 3']); const fourth=label(await node(),'Zone 3'); ok('but not the number of the old one',fourth!==third,third+' '+fourth);

  /* a device that waits */
  line('receiver'); await sleep(4000); line('valve'); const waits=p.locator('section.new',{hasText:'has no zone yet'}); await until('with two controllers it waits',async()=>await waits.count()===1); await shot('4-waits');
  await same('no thermostat for it',['Office','Zone 2','Zone 3']); const c=waits.getByLabel('New zone with controller'); const chosen=await c.locator('option').last().getAttribute('value'); await c.selectOption(chosen); ok('its name is filled in',await p.inputValue('#name')==='Zone 4',await p.inputValue('#name')); await p.fill('#name','Attic'); await answer(0);
  await same('until the owner chooses',['Attic','Office','Zone 2','Zone 3']); a=await zones(); ok('with that controller',a.find(z=>z.name==='Attic').controller===parseInt(chosen)&&parseInt(chosen)!==a.find(z=>z.name==='Office').controller,JSON.stringify(a)); await shot('5-attic');

  /* the only device of a zone is removed */
  await card('Attic').locator('.links button').click(); await p.locator(':focus').getByRole('button',{name:'Remove'}).click(); ok('it says that the zone goes',(await p.innerText('#box')).includes('last device in Attic')); await answer(0); await same('removed',['Office','Zone 2','Zone 3']);
  r=await app(20,'read',0,first); ok('the first zone kept its target to the end',r[1]===2150,JSON.stringify(r));
  say(bad?'FAILED '+bad:'ALL DONE'); process.exit(0);
})().catch(e=>{say('FAILED',e.stack);process.exit(1)});
