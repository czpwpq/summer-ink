const fs=require('fs'),vm=require('vm'),assert=require('assert');
let active=0,max=0,calls=0,fail=true;
class XHR extends EventTarget{send(){active++;max=Math.max(max,active);setTimeout(()=>{active--;this.dispatchEvent(new Event('loadend'));},15);}}
const native=async(url)=>{calls++;active++;max=Math.max(max,active);await new Promise(r=>setTimeout(r,10));active--;if(url.endsWith('/todo')&&fail){fail=false;throw Error('network');}return new Response('{"ok":true}');};
const s={window:{fetch:native},XMLHttpRequest:XHR,Promise,Map,URL,Event,location:{href:'http://device/'},setTimeout};vm.createContext(s);vm.runInContext(fs.readFileSync(require('path').join(__dirname,'../page/transport.js'),'utf8'),s);
(async()=>{
await Promise.all(Array.from({length:10},(_,i)=>s.window.fetch('/api/status'+i).then(r=>r.json())));assert.equal(max,1);
let before=calls;await Promise.all(Array.from({length:8},()=>s.window.fetch('/api/info').then(r=>r.json())));assert.equal(calls,before+1);
const xhr=new XHR();xhr.send('frame');await s.window.fetch('/api/cloud');assert.equal(max,1);
await s.window.fetch('/api/todo',{method:'POST',body:'{}'});assert.equal(fail,false);assert.equal(max,1);
console.log('PASS transport: serialized requests, GET coalescing, XHR upload exclusion and idempotent todo network retry');
})().catch(e=>{console.error(e);process.exitCode=1;});
