/* One active device request per page, shared by fetch and legacy XHR uploads. */
(function(){
  var nativeFetch=window.fetch.bind(window),nativeSend=XMLHttpRequest.prototype.send;
  var tail=Promise.resolve(),gets=new Map();
  function device(url){try{return new URL(url,location.href).pathname.indexOf('/api/')===0;}catch(e){return false;}}
  function run(task){var result=tail.then(function(){window.xcNetBusy=true;return task();});tail=result.catch(function(){}).then(function(){window.xcNetBusy=false;});return result;}
  window.fetch=function(input,options){var url=typeof input==='string'?input:input.url;if(!device(url))return nativeFetch(input,options);
    var method=(options&&options.method||input.method||'GET').toUpperCase(),key=method==='GET'?url:null;
    if(key&&gets.has(key))return gets.get(key).then(function(r){return r.clone();});
    var request=run(async function(){for(var attempt=0;;attempt++){try{var r=await nativeFetch(input,options);await r.clone().arrayBuffer();return r;}catch(e){if(attempt>=1||!(key||new URL(url,location.href).pathname==='/api/todo')||(options&&options.signal&&options.signal.aborted))throw e;await new Promise(function(ok){setTimeout(ok,300);});}}});
    if(key){gets.set(key,request);request.then(function(){gets.delete(key);},function(){gets.delete(key);});}
    return request.then(function(r){return r.clone();});
  };
  XMLHttpRequest.prototype.send=function(body){var xhr=this;run(function(){return new Promise(function(resolve){xhr.addEventListener('loadend',resolve,{once:true});try{nativeSend.call(xhr,body);}catch(e){resolve();throw e;}});}).catch(function(){xhr.dispatchEvent(new Event('error'));});};
})();
