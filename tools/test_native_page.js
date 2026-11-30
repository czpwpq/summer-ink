const fs=require('fs'),vm=require('vm'),assert=require('assert'),path=require('path');
const root=path.join(__dirname,'../page');
const entry=fs.readFileSync(path.join(root,'entry.html'),'utf8');
assert.equal((entry.match(/<section/g)||[]).length,1);
assert(entry.includes('role="dialog"'));
assert(entry.includes('href="/upload"'));
assert(entry.includes('href="/smb"'));
assert(!/<input|<button|SMB|WiFi|共享相册/.test(entry));
for(const file of ['entry','smb','network'])assert(fs.readFileSync(path.join(root,file+'.html'),'utf8').includes('href="/settings"'));
const html=fs.readFileSync(path.join(root,'smb.html'),'utf8');
const script=html.match(/<script>([\s\S]*?)<\/script>/)[1];
const elements=new Map();
function el(id){if(!elements.has(id))elements.set(id,{value:'',checked:false,textContent:'',placeholder:'',disabled:false,addEventListener(){},replaceChildren(){},append(){}});return elements.get(id);}
let state={address:'smb://192.168.1.10/photo',username:'reader',directory:'family',interval:300,mode:'random',recursive:true,enabled:true,password_set:true,status:'已开启',last_file:'',files:0};
let saved,interval;
const ctx={document:{getElementById:el,createElement:()=>({}),createTextNode:s=>s},setInterval:fn=>{interval=fn;},fetch:async(p,opt)=>{if(p==='/api/settings')return {ok:true,json:async()=>({sta_ip:'192.168.1.10'})};if(opt){saved=JSON.parse(opt.body);state={...state,...saved};}return {ok:true,json:async()=>({...state})};}};
vm.createContext(ctx);vm.runInContext(script,ctx);
async function flush(){await new Promise(r=>setImmediate(r));}
(async()=>{
 await flush();assert.equal(el('username').value,'reader');assert(el('enabled').checked);assert.equal(el('password').value,'');
 el('password').value='nas-secret';el('interval').value='120';await el('save').onclick();
 assert.equal(saved.username,'reader');assert.equal(saved.password,'nas-secret');assert.equal(saved.address,'smb://192.168.1.10/photo');assert.equal(saved.interval,120);assert.equal(el('password').value,'');
 el('enabled').checked=false;await el('save').onclick();assert.equal(saved.enabled,false);assert(!('password' in saved));
 el('interval').value='0';const prior=saved;await el('save').onclick();assert.equal(saved,prior);assert(el('status').textContent.includes('60'));
 state.enabled=true;el('interval').value='120';await interval();await flush();assert(el('enabled').checked);
 // A successful manual upload is reflected by the firmware's disabled state.
 state.enabled=false;await interval();await flush();assert.equal(el('enabled').checked,false);
 console.log('PASS: entry navigation, settings links, SMB credential submission, password retention, stop/save, interval validation, manual-stop polling');
})().catch(e=>{console.error(e);process.exitCode=1;});
