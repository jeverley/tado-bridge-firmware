// Run page: a browser with the config page adds and removes two apps (page_apps.py).
const {chromium}=require('playwright'), fs=require('fs');
const t0=Date.now(), say=(...x)=>console.log('##',((Date.now()-t0)/1000).toFixed(1),...x), sleep=ms=>new Promise(r=>setTimeout(r,ms));
let bad=0; const ok=(what,v,...x)=>{ if(!v) bad++; say(v?'OK  ':'WRONG',what,...x); };
async function app(limit,...c){ try{fs.unlinkSync('/dev/shm/ans')}catch{} fs.writeFileSync('/dev/shm/do',JSON.stringify([limit,...c])+'\n');
  for(let i=0;i<(limit+20)*10;i++){ if(fs.existsSync('/dev/shm/ans')){const r=JSON.parse(fs.readFileSync('/dev/shm/ans')); say('APP',c.join(' '),JSON.stringify(r)); return r;} await sleep(100);} return ['none']; }
(async()=>{
  while(!fs.existsSync('/dev/shm/ctl.up')) await sleep(200);
  const b=await chromium.launch(), p=await b.newPage({viewport:{width:420,height:760},deviceScaleFactor:2});
  p.on('pageerror',e=>{bad++;say('WRONG page error',e.message)});
  await p.goto('http://127.0.0.1:8080/'); await p.click('#ask'); await sleep(1500); fs.writeFileSync('/dev/shm/button','\n');
  await p.waitForSelector('#home:visible',{timeout:20000}); say('UNLOCKED');
  const tabs=await p.$$eval('nav button:not([hidden])',e=>e.map(x=>x.textContent)); ok('tabs '+tabs.join(', '),tabs.length===5);
  await p.getByRole('tab',{name:'Bridge'}).or(p.getByRole('button',{name:'Bridge',exact:true})).first().click();
  const sec=p.locator('section',{hasText:'Matter apps'}), text=()=>sec.innerText(), shot=n=>p.screenshot({path:'/out/'+n+'.png',fullPage:true});
  ok('no app yet',(await text()).includes('No apps paired')); await shot('1-none');
  const add=async()=>{ const t=Date.now(); await sec.getByRole('button',{name:'Add an app'}).click(); const c=sec.locator('.code'); await c.waitFor(); await p.waitForFunction(()=>/^\d{4}-\d{3}-\d{4}$/.test(document.querySelector('.code')?.textContent)); const v=await c.textContent(); say('CODE shows after',Date.now()-t,'ms'); return v; };
  const until=async(what,f,s=25)=>{ const t=Date.now(); while(Date.now()-t<s*1000){ if(f(await text().catch(()=>''))) return ok(what,true,((Date.now()-t)/1000).toFixed(1),'s'); await sleep(100);} ok(what,false,await text().catch(()=>'gone')); };
  let code=await add(); ok('15 minutes',(await text()).includes('Expires in 15 minutes')); await shot('2-code');
  ok('pairs with the code of the page',(await app(60,'pair',0,code.replaceAll('-','')))[0]==='ok');
  await until('the code goes, the app shows',t=>/App \d+/.test(t)&&!/\d{4}-\d{3}/.test(t)&&t.includes('Add an app'));
  ok('names itself',(await app(20,'name',0,'<b>Home</b> & me'))[0]==='ok');
  await until('its name as text',t=>t.includes('<b>Home</b> & me')); await shot('3-paired');
  const was=await app(20,'read',0,2); ok('reads a zone',was[0]==='ok');
  ok('sets it',(await app(20,'set',0,2,2150))[0]==='ok'); const got=await app(20,'read',0,2); ok('it is set',got[1]===2150);
  const old=await add(); await sec.getByRole('button',{name:'Stop'}).click(); await until('stopped',t=>t.includes('Add an app'));
  ok('a stopped code pairs nobody',(await app(12,'pair',1,old.replaceAll('-','')))[0]==='no');
  code=await add(); ok('another code',code!==old);
  ok('a second app',(await app(60,'pair',1,code.replaceAll('-','')))[0]==='ok');
  await until('both show',t=>t.includes('<b>Home</b> & me')&&/App \d+/.test(t)); await shot('4-two');
  await sec.getByRole('button',{name:'Remove'}).first().click(); await shot('5-ask'); await p.locator('#keys button',{hasText:'Cancel'}).click(); await sleep(500);
  ok('cancel keeps it',(await text()).includes('<b>Home</b> & me')&&(await app(20,'read',0,2))[0]==='ok');
  await sec.getByRole('button',{name:'Remove'}).first().click(); await p.locator('#keys button',{hasText:'Remove'}).click();
  await until('removed from the list',t=>!t.includes('Home')&&/App \d+/.test(t)); await shot('6-removed');
  ok('the removed app sets nothing',(await app(12,'set',0,2,2300))[0]==='no');
  const other=await app(20,'read',1,2); ok('the other one goes on, target as it was',other[1]===2150);
  const home=await p.evaluate(()=>call('GET','home').then(h=>JSON.stringify(h.apps))); say('HOME',home);
  say(bad?'FAILED '+bad:'ALL DONE'); process.exit(0);
})().catch(e=>{say('FAILED',e.stack);process.exit(1)});
