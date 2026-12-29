// Run schedules: a browser with the page of Home Assistant's Matter server and the config page side
// by side.
const {chromium}=require('playwright'), fs=require('fs');
const t0=Date.now(), say=(...x)=>console.log('##',((Date.now()-t0)/1000).toFixed(1),...x), sleep=ms=>new Promise(r=>setTimeout(r,ms));
let bad=0; const ok=(what,v,...x)=>{ if(!v) bad++; say(v?'OK  ':'WRONG',what,...x); };
const until=async(what,f,s=40)=>{ const t=Date.now(); let v; while(Date.now()-t<s*1000){ v=await f().catch(e=>{last=e;return false}); if(v){ ok(what,true,((Date.now()-t)/1000).toFixed(1),'s'); return v;} await sleep(200);} ok(what,false); };
(async()=>{
  let ws; for(;;){ try{ ws=await new Promise((y,n)=>{const w=new WebSocket('ws://127.0.0.1:5580/ws'); w.onopen=()=>y(w); w.onerror=n;}); break;}catch(e){ if(Date.now()-t0>150000){say('NO SERVER FAILED');process.exit(1)} await sleep(300);} }
  let id=0; const wait={}; ws.onmessage=m=>{const d=JSON.parse(m.data); if(d.message_id&&wait[d.message_id]) wait[d.message_id](d);};
  const cmd=(command,args)=>new Promise(r=>{const i=String(++id); wait[i]=r; ws.send(JSON.stringify({message_id:i,command,args}))});
  say('SERVER up');
  const b=await chromium.launch(), p=await b.newPage({viewport:{width:420,height:760},deviceScaleFactor:2}), d=await b.newPage({viewport:{width:1100,height:1000},deviceScaleFactor:2});
  for (const x of [p,d]) { x.setDefaultTimeout(60000); x.on('pageerror',e=>{say('PAGE ERROR',e.message)}); }
  await p.goto('http://127.0.0.1:8080/'); await p.click('#ask'); await sleep(1500); fs.writeFileSync('/dev/shm/button','\n');
  await p.waitForSelector('#home:visible'); const tab=n=>p.locator('nav button',{hasText:n}).click();
  await tab('Bridge'); await p.getByRole('button',{name:'Add an app'}).click(); await p.waitForFunction(()=>/^\d{4}-\d{3}-\d{4}$/.test(document.querySelector('.code')?.textContent));
  const code=(await p.locator('.code').textContent()).replaceAll('-','');
  let r=await cmd('commission_with_code',{code,network_only:true}); ok('paired',r.result!==undefined,JSON.stringify(r).slice(0,150)); const n=r.result.node_id;
  let at={}; await until('names',async()=>{const q=await cmd('get_node',{node_id:n}); at={}; for(const k in q.result.attributes) if(/^\d+.57.5$/.test(k)) at[q.result.attributes[k]]=+k.split('/')[0]; return at.Lounge;}); say(JSON.stringify(at));
  const zone=await p.evaluate(()=>home.zones.find(r=>r.name==='Lounge').id);
  const week=()=>p.evaluate(async id=>{const r=await settled('GET','schedule/'+id); return r.schedule?JSON.stringify(unpack(r.schedule)):JSON.stringify(r);},zone);
  await d.goto('http://127.0.0.1:5580/#node/'+n+'/'+at.Lounge+'/513'); const btn=(x)=>d.locator('thermostat-cluster-commands').getByRole('button',{name:x,exact:true});
  await btn('New schedule').waitFor(); say('PANEL', (await d.locator('thermostat-cluster-commands').innerText()).replace(/\s+/g,' ').slice(0,300)); await d.screenshot({path:'/out/1-panel.png',fullPage:true});
  const time=(i,t)=>d.getByLabel('Transition '+i+' time').fill(t), heat=(i,v)=>d.getByLabel('Transition '+i+' heating setpoint (°C)').fill(v);
  const dialog=async()=>{const t=await until('a dialog says why',async()=>{const x=await d.locator('md-dialog').last().innerText(); return x.trim()&&x;}); say('DIALOG',t.replace(/\s+/g,' ')); await d.screenshot({path:'/out/dialog.png'}); await d.locator('md-dialog').last().getByRole('button').last().click();};
  await btn('New schedule').click(); await time(1,'06:30'); await heat(1,'21');
  if(await p.evaluate(()=>call('GET','schedules').then(s=>!s.time_zone))) { say('no time zone'); await btn('Create schedule').click(); await dialog(); ok('none is made',(await week()).includes('no_schedule'),await week());
    await tab('Schedules'); await p.getByRole('button',{name:'Set time zone'}).click(); await p.locator('#keys button',{hasText:'Enter another'}).click(); await sleep(500); await p.locator('#name').fill('GMT0BST,M3.5.0/1,M10.5.0'); await p.locator('#keys button',{hasText:'Save'}).click(); await sleep(3000); }
  await btn('Add transition').click(); await time(2,'22:15'); await heat(2,'16.5'); await d.screenshot({path:'/out/2-new.png',fullPage:true});
  await btn('Create schedule').click(); await until('made',async()=>await btn('Edit').isVisible());
  let w=await week(); ok('the config page has it',w==='{"days":"every","weeks":[[{"t":"00:00","v":16.5},{"t":"06:30","v":21},{"t":"22:15","v":16.5}]]}',w);
  await until('it is the active one',async()=>(await d.locator('.schedule-chip .active-badge').count())===1); ok('and cannot be removed',await btn('Remove').isDisabled()); await d.screenshot({path:'/out/3-made.png',fullPage:true});
  await tab('Schedules'); await until('the page says so',async()=>(await p.locator('main, body').first().innerText()).includes('On schedule')); await p.screenshot({path:'/out/4-page.png',fullPage:true});
  /* change it: another time at the weekend, off at night there */
  await btn('Edit').click(); await btn('Add transition').click(); const days=i=>d.getByRole('group',{name:'Transition '+i+' days'}).getByRole('button');
  const names=await days(3).allInnerTexts(); say('DAYS',names.join(' ')); for(let i=0;i<7;i++){ const on=(await days(3).nth(i).getAttribute('aria-pressed'))==='true', want=/^S/.test(names[i].trim()); if(on!==want) await days(3).nth(i).click(); }
  await time(3,'23:30'); await d.getByLabel('Transition 3 system mode').selectOption({label:'Off'}); await d.screenshot({path:'/out/5-edit.png',fullPage:true}); await btn('Save schedule').click();
  await until('saved',async()=>await btn('Edit').isVisible()); w=await week(); ok('changed on the config page',w.includes('"days":"each"')&&(w.match(/"t":"23:30","v":null/g)||[]).length===2,w);
  /* the config page changes it, the app shows that */
  r=await p.evaluate(async id=>{const hex=pack('every',[[{t:'00:00',v:15},{t:'05:45',v:22.5},{t:'21:00',v:null}]]); const r=await settled('POST','change',['schedule_set',id,hex].join('\n')); return JSON.stringify([r,(await settled('GET','schedule/'+id)).schedule===hex]);},zone); say('PAGE SAVES',r);
  await until('the app shows the page\'s week',async()=>{const t=await d.locator('.transitions-list').innerText(); return /5:45/.test(t)&&/22\.5/.test(t)&&!/6:30/.test(t);}); await d.screenshot({path:'/out/6-from-page.png',fullPage:true});
  /* changed by hand, and back */
  fs.writeFileSync('/dev/shm/button','hand\n'); await until('not active after a change by hand',async()=>await btn('Set active').isEnabled()); await btn('Set active').click();
  await until('active again',async()=>(await d.locator('.schedule-chip .active-badge').count())===1&&(await btn('Set active').isDisabled())); await until('on the page too',async()=>(await p.evaluate(id=>call('GET','schedules').then(s=>JSON.stringify(s.schedules.find(x=>x.zone===id))),zone)).includes('"manual":false')||(await p.locator('body').innerText()).includes('On schedule'));
  /* a full day: 13 changes that the panel lets through with none at midnight */
  await btn('Edit').click(); for(let i=await d.locator('.transition-edit-row').count();i<12;i++) await btn('Add transition').click();
  const rows=await d.locator('.transition-edit-row').count(); for(let i=1;i<=rows;i++){ await time(i,String(i).padStart(2,'0')+':00'); if(await d.getByLabel('Transition '+i+' heating setpoint (°C)').count()===0) await d.getByLabel('Transition '+i+' system mode').selectOption({label:'Heat (schedule)'}); await heat(i,String(10+i)); for(let k=0;k<7;k++) if((await days(i).nth(k).getAttribute('aria-pressed'))!=='true') await days(i).nth(k).click(); }
  const before=await week(); say('ROWS',rows,'can be saved',await btn('Save schedule').isEnabled()); await btn('Save schedule').click(); await dialog(); ok('the old week stays',(await week())===before); await btn('Cancel').click();
  /* remove it */
  fs.writeFileSync('/dev/shm/button','hand\n'); await until('it can be removed',async()=>await btn('Remove').isEnabled()); await btn('Remove').click(); await d.locator('md-dialog').last().getByRole('button',{name:'Remove'}).click();
  await until('removed',async()=>await d.getByText('No schedules configured').isVisible()); w=await week(); ok('on the page too',w.includes('no_schedule'),w); await d.screenshot({path:'/out/7-removed.png',fullPage:true});
  say(bad?'FAILED '+bad:'ALL DONE'); process.exit(0);
})().catch(e=>{say('FAILED',e.stack);process.exit(1)});
