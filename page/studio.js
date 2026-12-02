(function(){
  var $s=function(id){return document.getElementById(id);},cloud=null,city=null,nasDirty=false,cloudDirty=false,loaded=false,themeAccent=2,themeBackground=1;
  async function call(path,data,attempt){
    var ctrl=new AbortController(),timer=setTimeout(function(){ctrl.abort();},45000);
    try{var r=await fetch(api(path),data===undefined?{signal:ctrl.signal}:{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(data),signal:ctrl.signal});if(!r.ok){var text=await r.text();if(/busy/.test(text)&&(attempt||0)<12){clearTimeout(timer);await new Promise(function(ok){setTimeout(ok,1000);});return call(path,data,(attempt||0)+1);}throw Error(text||('HTTP '+r.status));}return await r.json();}catch(e){if(e.name==='AbortError')throw Error('设备响应超时，可能正在刷屏，请稍后重试');throw e;}finally{clearTimeout(timer);}
  }
  function status(id,text){$s(id).textContent=text;}

  function dateParts(){var d=new Date();return {date:d,year:d.getFullYear(),month:d.getMonth()+1,day:d.getDate(),week:d.getDay()};}
  function previewWeather(j){
    j=j||{};var d=dateParts(),style=Number($s('cwStyle').value),selected=(city&&city.name)||j.city||'',match=j.weather_city===selected,w=match&&j.weather&&j.weather.current,daily=match&&j.weather&&j.weather.daily;
    var data={year:d.year,month:d.month,day:d.day,wday:d.week,city:selected,temp:w?Number(w.temperature_2m):0,code:w?w.weather_code:0,ready:!!w,cached:!!j.weather_cached,updated:j.weather_time||'',days:daily&&daily.temperature_2m_min?Math.min(7,daily.temperature_2m_min.length):0,lo:daily&&daily.temperature_2m_min||[],hi:daily&&daily.temperature_2m_max||[],codes:daily&&daily.weather_code||[],dates:daily&&daily.time||[]};
    var theme=XcWeatherFace.render($s('cwPreview'),data,style,themeAccent,themeBackground);themeAccent=theme.accent;
    document.querySelectorAll('[data-weather-style]').forEach(function(b){var n=Number(b.dataset.weatherStyle);XcWeatherFace.render(b.querySelector('canvas'),data,n,themeAccent,themeBackground);b.classList.toggle('selected',n===style);b.setAttribute('aria-pressed',n===style?'true':'false');});
    document.querySelectorAll('[data-theme-colour]').forEach(function(b){var on=Number(b.dataset.themeColour)===(b.dataset.themeRole==='accent'?themeAccent:themeBackground);b.setAttribute('aria-pressed',on?'true':'false');b.textContent=on?'✓':'';});
    $s('cwPush').disabled=!w||!j.font_ready||!!j.busy||!!j.weather_stale;
    status('cwPrereq',!j.font_ready?'推送前请到设备设置安装中文字体':!w?'请先选择城市并获取天气':j.weather_stale?'缓存已过期或时间未校准，请重新获取天气':j.weather_cached?'显示上次缓存：'+(j.weather_time||'')+'，建议先更新':j.busy?'设备正在处理，请稍候':'');
    $s('cwOrientation').textContent=style>=3?'横版 · 768 × 552':'竖版 · 552 × 768';
  }
  function cloudConfig(mode,enabled){return {action:'configure',mode:0,enabled:enabled,style:Number($s('cwStyle').value),accent:themeAccent,background:themeBackground,tz:-new Date().getTimezoneOffset(),epoch:Math.floor(Date.now()/1000),city:city?city.name:(cloud&&cloud.city||''),latitude:city?city.latitude:(cloud&&cloud.latitude||0),longitude:city?city.longitude:(cloud&&cloud.longitude||0)};}
  async function saveCloud(mode,on){if(!loaded)throw Error('设备设置尚未读取，请稍候');if(!city&&!cloud.city)throw Error('请先搜索并选择城市');cloud=await call('/api/cloud',cloudConfig(0,on));cloudDirty=false;return cloud;}
  function showCloud(j,initial){cloud=j;if(initial||!loaded){$s('cwStyle').value=String(j.style||0);themeAccent=Number.isInteger(j.accent)?j.accent:2;themeBackground=Number.isInteger(j.background)?j.background:1;if(j.city){city={name:j.city,latitude:j.latitude,longitude:j.longitude};$s('cwCities').replaceChildren(new Option(j.city,'saved'));$s('cwCities').value='saved';}loaded=true;}
    if(!cloudDirty)$s('cwAuto').checked=!!j.enabled;
    status('cwStatus',j.status||'');status('fontStatus',j.font_ready?'中文字体已安装':'尚未安装中文字体');
    if(j.cities){var picker=$s('cwCities'),signature=JSON.stringify(j.cities);if(signature!==picker.dataset.results){var keep=city;picker.replaceChildren(new Option('选择城市',''));j.cities.forEach(function(c,i){picker.add(new Option([c.name,c.admin1,c.country].filter(Boolean).join(' · '),String(i)));});picker.dataset.results=signature;picker._cities=j.cities;if(keep){picker.add(new Option(keep.name,'saved'));picker.value='saved';}}}
    previewWeather(j);
  }
  var polling=false;
  async function poll(initial){if(polling)return;polling=true;try{showCloud(await call('/api/cloud'),initial);}catch(e){status('cwStatus','读取设备状态失败：'+e.message);}finally{polling=false;}}
  async function action(mode,job,on){try{await saveCloud(0,on);if(job!=='configure'&&!(on&&job==='refresh')){await call('/api/cloud',{action:job});status('cwStatus','设备正在处理，请稍候…');}else status('cwStatus','设置已保存');poll(false);}catch(e){status('cwStatus',e.message);}}
  $s('cwAuto').onchange=function(){cloudDirty=true;};
  $s('cwFind').onclick=async function(){try{var q=$s('cwSearch').value.trim();if(q.length<2)throw Error('请输入至少两个字的城市名称');await call('/api/cloud',{action:'search',query:q,epoch:Math.floor(Date.now()/1000),tz:-new Date().getTimezoneOffset()});status('cwStatus','正在搜索城市…');}catch(e){status('cwStatus',e.message);}};
  $s('cwSearch').addEventListener('keydown',function(e){if(e.key==='Enter')$s('cwFind').click();});
  $s('cwCities').onchange=function(){if(this.value==='saved')return;city=this.value===''?null:this._cities&&this._cities[Number(this.value)];previewWeather(cloud);};
  $s('cwStyle').onchange=function(){previewWeather(cloud);};
  $s('cwFetch').onclick=function(){action(0,'preview',false);};
  $s('cwSave').onclick=function(){action(0,$s('cwAuto').checked?'refresh':'configure',$s('cwAuto').checked);};
  $s('cwPush').onclick=function(){action(0,'refresh',$s('cwAuto').checked);};
  var styles=$s('cwLayouts');XcWeatherFace.names.forEach(function(name,n){var b=document.createElement('button');b.type='button';b.dataset.weatherStyle=n;b.setAttribute('aria-label',name);var cv=document.createElement('canvas'),label=document.createElement('b'),sub=document.createElement('small');label.textContent=name;sub.textContent=n>=3?'横向':'竖向';b.append(cv,label,sub);b.onclick=function(){$s('cwStyle').value=String(n);previewWeather(cloud);};styles.append(b);});
  [['cwAccent','accent'],['cwBackground','background']].forEach(function(pair){XcWeatherFace.colours.forEach(function(c,n){var b=document.createElement('button');b.type='button';b.dataset.themeColour=n;b.dataset.themeRole=pair[1];b.style.background=c;b.style.color=XcWeatherFace.colours[XcWeatherFace.contrast(n)];b.setAttribute('aria-label',(pair[1]==='accent'?'强调色':'底色')+'：'+['黑','白','黄','红'][n]);b.onclick=function(){if(pair[1]==='accent')themeAccent=n;else themeBackground=n;previewWeather(cloud);};$s(pair[0]).append(b);});});
  document.querySelectorAll('[data-weather-palette]').forEach(function(b){b.onclick=function(){var colours=this.dataset.weatherPalette.split(',').map(Number);themeAccent=colours[0];themeBackground=colours[1];previewWeather(cloud);};});
  var designer=$s('cwDesigner'),designNodes=[];
  $s('cwDesign').onclick=function(){[$s('cwPreview'),$s('cwDesignOptions')].forEach(function(node,i){designNodes.push({node:node,home:node.parentNode,next:node.nextSibling});$s(i?'cwDesignerOptions':'cwDesignerStage').append(node);});designer.showModal();};
  designer.addEventListener('close',function(){designNodes.forEach(function(o){o.home.insertBefore(o.node,o.next);});designNodes=[];});
  $s('cwDesignDone').onclick=function(){designer.close();};
  $s('fontInstall').onclick=async function(){var f=$s('fontFile').files[0];if(!f){status('fontStatus','请选择刷机包中的中文字体 .mkf 文件');return;}try{var r=await fetch(api('/api/font'),{method:'POST',headers:{'Content-Type':'application/octet-stream'},body:f});if(!r.ok)throw Error(await r.text());status('fontStatus','字体安装成功');poll(false);}catch(e){status('fontStatus',e.message);}};
  async function loadNas(){try{var j=await call('/api/library');syncSleepPolicy(j.sleep_paused);if(!nasDirty){$s('nasAddress').value=j.address||'';$s('nasUser').value=j.username||'';$s('nasDir').value=j.directory||'';$s('nasInterval').value=j.interval||300;$s('nasMode').value=j.mode||'sequential';$s('nasFit').value=j.fit||'contain';$s('nasEnabled').checked=!!j.enabled;$s('nasRecursive').checked=!!j.recursive;$s('nasPass').placeholder=j.password_set?'已保存（留空保持密码）':'请输入 NAS 密码';}status('nasStatus',(j.enabled?'已开启 · ':'已停止 · ')+(j.status||'')+(j.files?'\n照片数量：'+j.files:'')+(j.current_file?'\n本次尝试：'+j.current_file:'')+(j.failed_attempts?'\n失败尝试：'+j.failed_attempts:'')+((j.skipped_heic||j.skipped_video)?'\n已忽略 HEIC：'+(j.skipped_heic||0)+'，视频：'+(j.skipped_video||0):'')+(j.recipe_ms?'\n上次混色：'+(j.recipe_ms/1000).toFixed(1)+' 秒':'')+(j.last_file?'\n最近成功：'+j.last_file:''));}catch(e){status('nasStatus',e.message);}}
  ['nasAddress','nasUser','nasPass','nasDir','nasInterval','nasMode','nasFit','nasEnabled','nasRecursive'].forEach(function(id){$s(id).addEventListener('input',function(){nasDirty=true;});});
  $s('nasSave').onclick=async function(){try{var j={address:$s('nasAddress').value.trim(),username:$s('nasUser').value,directory:$s('nasDir').value.trim(),interval:Number($s('nasInterval').value),mode:$s('nasMode').value,fit:$s('nasFit').value,colour:'basic',enabled:$s('nasEnabled').checked,recursive:$s('nasRecursive').checked};if($s('nasPass').value)j.password=$s('nasPass').value;await call('/api/library',j);$s('nasPass').value='';nasDirty=false;loadNas();poll(false);}catch(e){status('nasStatus',e.message);}};
  $s('studioScanWifi').onclick=async function(){this.disabled=true;try{for(var i=0;i<30;i++){var j=await call('/api/wifi/scan');if(j.error)throw Error('WiFi 正忙，请稍后重试');if(!j.scanning){var select=$s('studioNetworks');select.replaceChildren(new Option('选择 WiFi',''));var seen={};j.networks.forEach(function(n){if(!seen[n.ssid]){seen[n.ssid]=true;select.add(new Option(n.ssid+' · '+n.rssi+' dBm',n.ssid));}});break;}await new Promise(function(ok){setTimeout(ok,700);});}}catch(e){status('stamsg',e.message);}finally{this.disabled=false;}};
  $s('studioNetworks').onchange=function(){$s('staSsid').value=this.value;};
  $s('studioRepeat').onclick=function(){stepDone=false;this.hidden=true;goEl.disabled=false;goEl.textContent=GO_LABEL;};
  $s('go').style.display='none';
  var oldUpdate=updateSteps;updateSteps=function(){oldUpdate();$s('studioRepeat').hidden=!stepDone;if(stepDone){goEl.disabled=true;goEl.textContent='已推送 · 请核对屏幕';$s('studioRepeat').hidden=false;}};
  if(location.pathname==='/settings'&&location.hash==='#lan'){var details=Array.from(document.querySelectorAll('#tab-device details')).find(function(d){return d.querySelector('#staSsid');});if(details)details.open=true;}
  var browserURL=/^\d+\.\d+\.\d+\.\d+$/.test(location.hostname)?location.origin:'http://192.168.4.1';
  $s('browserAddress').textContent=browserURL;
  var ua=typeof navigator!=='undefined'?navigator.userAgent:'';
  $s('openNormalBrowser').href=/Android/i.test(ua)?'intent://'+browserURL.replace(/^https?:\/\//,'')+'/#Intent;scheme=http;action=android.intent.action.VIEW;category=android.intent.category.BROWSABLE;S.browser_fallback_url='+encodeURIComponent(browserURL)+';end':browserURL;
  if(/Android/i.test(ua)&&/; wv\)|CaptivePortal/i.test(ua))$s('browserHelp').open=true;
  $s('copyBrowserAddress').onclick=async function(){try{if(navigator.clipboard&&window.isSecureContext){await navigator.clipboard.writeText(browserURL);}else{var input=document.createElement('textarea');input.value=browserURL;document.body.append(input);input.select();var copied=document.execCommand('copy');input.remove();if(!copied)throw Error('copy');}status('browserHelpStatus','已复制，请在手机浏览器粘贴打开');}catch(e){status('browserHelpStatus','请长按上面的地址，复制到手机浏览器打开');}};
  // Only state/data are polled; external weather requests are explicit
  // actions or the device's autonomous 15-minute worker, never browser timers.
  $s('internalCarousel').addEventListener('toggle',function(){if(this.open)carRefresh();});
  poll(true);loadNas();setInterval(function(){if(globalThis.recipeSending||window.xcNetBusy||document.hidden)return;poll(false);if($s('tab-device').style.display!=='none')loadNas();},4000);
})();

(function(){var dirty=false,loaded=false,categories='',categoryRows=[],running=false,multi=false;function el(id){return document.getElementById(id);}async function request(data){var ctrl=new AbortController(),timer=setTimeout(function(){ctrl.abort();},45000);try{var options=data?{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(data)}:{};options.signal=ctrl.signal;var r=await fetch(api('/api/gallery'),options);if(!r.ok)throw Error(await r.text());return await r.json();}catch(e){if(e.name==='AbortError')throw Error('开发板响应超时，请刷新页面重试');throw e;}finally{clearTimeout(timer);}}
function updateChoices(){var chosen=el('galleryCategory').value.split(',');el('galleryAll').checked=!el('galleryCategory').value;document.querySelectorAll('[data-gallery-category]').forEach(function(c){c.checked=chosen.includes(c.dataset.galleryCategory);});}
function show(j){multi=!!j.multi_category;var calendar=!!j.photo_calendar;syncSleepPolicy(j.sleep_paused,'network');el('gallerySleepPolicy').textContent=j.enabled?'自动更新已开启，休眠已暂停；关闭后恢复原设置。':j.sleep_paused?'联网任务正在结束，完成后恢复原休眠设置。':'自动更新已关闭，使用原休眠设置。';Array.from(el('galleryInterval').options).forEach(o=>{o.hidden=calendar&&![900,1800,3600,14400,43200,86400].includes(Number(o.value));});el('galleryOrder').disabled=calendar;el('galleryDeviceId').textContent=j.device_id||'需更新固件';el('galleryTokenState').textContent=j.token_set?'Token已保存，不回显；留空保持现有授权。':'尚未保存设备Token。';if(!loaded){el('galleryUrl').value=j.url||'';loaded=true;}if(!dirty){if(!Array.from(el('galleryInterval').options).some(o=>Number(o.value)===j.interval))el('galleryInterval').add(new Option(j.interval+' 秒',String(j.interval)));el('galleryInterval').value=j.interval;el('galleryOrder').value=j.order;el('galleryFit').value=j.fit;el('galleryEnabled').checked=j.enabled;el('galleryCategory').value=j.selected_categories||j.category||'';}
if(Array.isArray(j.categories))categoryRows=j.categories;var rows=categoryRows,sig=JSON.stringify(rows)+multi;if(sig!==categories){el('galleryCategoryChoices').replaceChildren();var roots=rows.filter(c=>c.is_root).length;rows.forEach(function(c){if(roots===1&&c.is_root)return;var label=document.createElement('label'),box=document.createElement('input'),name=document.createElement('span');box.type='checkbox';box.dataset.galleryCategory=c.id;name.textContent=c.name+' · '+c.count;box.onchange=function(){var chosen=el('galleryCategory').value?el('galleryCategory').value.split(','):[];if(this.checked){if(!multi&&chosen.length){this.checked=false;el('galleryStatus').textContent='请更新群晖server.py后使用分类多选';return;}if(chosen.length>=16){this.checked=false;el('galleryStatus').textContent='最多选择16个分类';return;}if(!chosen.includes(c.id))chosen.push(c.id);}else chosen=chosen.filter(id=>id!==c.id);el('galleryCategory').value=chosen.sort().join(',');dirty=true;updateChoices();};label.append(box,name);el('galleryCategoryChoices').append(label);});categories=sig;}updateChoices();el('galleryCategoryHint').textContent=j.catalog_busy?'正在连接图库并加载分类…':!rows.length?(j.catalog_status||'点击连接并加载分类'):multi?'可勾选多个分类，所选图片合并并去重；点保存设置生效。':'当前服务仅支持单分类；多选需更新群晖server.py。';el('galleryStatus').textContent=(j.status||'')+(j.http_status&&j.http_status!==200?' · HTTP '+j.http_status:'');el('galleryRefresh').disabled=!!j.busy;}
async function poll(){if(running)return;running=true;try{show(await request());}catch(e){el('galleryStatus').textContent=e.message;}finally{running=false;}}
async function save(on,load){if(!loaded)throw Error('请等待设备设置加载');var url=el('galleryUrl').value.trim();if((url||on)&&!/^https?:\/\//i.test(url))throw Error('请输入以 http:// 或 https:// 开头的图库网址');var config={action:'configure',load_categories:!!load,epoch:Math.floor(Date.now()/1000),tz:-new Date().getTimezoneOffset(),url:url,category:'',selected_categories:el('galleryCategory').value,interval:Number(el('galleryInterval').value),order:el('galleryOrder').value,fit:el('galleryFit').value,enabled:on};if(el('galleryToken').value.trim())config.token=el('galleryToken').value.trim();if(el('galleryClearToken').checked)config.clear_token=true;var state=await request(config);el('galleryToken').value='';el('galleryClearToken').checked=false;dirty=false;show(state);}
['galleryUrl','galleryToken','galleryClearToken','galleryInterval','galleryOrder','galleryFit'].forEach(function(id){el(id).addEventListener('input',function(){dirty=true;});});
el('galleryAll').onchange=function(){el('galleryCategory').value='';dirty=true;updateChoices();};
el('galleryEnabled').onchange=async function(){var on=this.checked;this.disabled=true;try{if(on)await save(true);else{var state=await request({action:'disable'});this.checked=false;syncSleepPolicy(state.sleep_paused,'network');el('gallerySleepPolicy').textContent=state.sleep_paused?'任务正在退出，随后恢复休眠。':'自动更新已关闭，原休眠设置已恢复。';}poll();}catch(e){this.checked=!on;el('galleryStatus').textContent=e.message;}finally{this.disabled=false;}};
el('galleryLoad').onclick=async function(){this.disabled=true;this.textContent='正在连接并加载分类…';try{await save(el('galleryEnabled').checked,true);poll();}catch(e){el('galleryCategoryHint').textContent='分类加载失败：'+e.message;el('galleryStatus').textContent=e.message;}finally{this.disabled=false;this.textContent='连接并加载分类';}};
el('gallerySave').onclick=async function(){try{await save(el('galleryEnabled').checked);poll();}catch(e){el('galleryStatus').textContent=e.message;}};
el('galleryRefresh').onclick=async function(){try{var on=el('galleryEnabled').checked;await save(on);if(!on)await request({action:'refresh'});poll();}catch(e){el('galleryStatus').textContent=e.message;}};poll();setInterval(function(){if(!globalThis.recipeSending&&!document.hidden)poll();},4000);
})();

/* Fixed-frame photo workspace. The crop and the final preview share one viewport. */
(function(){
  var el=function(id){return document.getElementById(id);},mode='',scrollY=0,zoomBase=0,resizeTimer,option=null;
  var pane=el('panePolaroid'),sheet=el('photoOptions'),stage=el('photoPreviewStage');
  function cropping(){return mode==='crop';}
  function fitPreview(){
    if(mode!=='preview')return;
    var r=stage.getBoundingClientRect(),w=Math.max(1,Math.min(r.width-24,(r.height-20)*EW/EH));
    prevWrapEl.style.width=w+'px';prevWrapEl.style.height=(w*EH/EW)+'px';layoutObjs();
  }
  function syncZoom(){
    if(!crReady||!zoomBase)return;
    var n=Math.round((cr.getImageData().width/cr.getImageData().naturalWidth)/zoomBase*100);
    el('photoZoom').max=Math.max(400,n);el('photoZoom').value=n;el('photoZoomValue').textContent=n+'%';
  }
  function resetZoom(){if(crReady){var cv=cr.getCanvasData(),b=cr.getCropBoxData();zoomBase=cr.getImageData().width/cr.getImageData().naturalWidth*Math.max(b.width/cv.width,b.height/cv.height);syncZoom();el('photoDone').disabled=false;}}
  function closeOptions(){
    if(option){option.home.insertBefore(option.node,option.next);option=null;}
    sheet.hidden=true;pane.classList.remove('photo-options');el('photoTools').querySelectorAll('button').forEach(function(b){b.setAttribute('aria-expanded','false');});
    requestAnimationFrame(fitPreview);
  }
  function open(next){
    if(!img)return;
    closeOptions();
    if(!mode){scrollY=window.scrollY;document.body.style.top=-scrollY+'px';document.body.classList.add('photo-active');try{history.pushState({photo:true},'');}catch(e){}}
    pane.style.height=Math.round(window.visualViewport?window.visualViewport.height:window.innerHeight)+'px';
    mode=next;pane.classList.toggle('photo-cropping',cropping());pane.classList.toggle('photo-preview',!cropping());
    el('photoTitle').textContent=cropping()?'编辑照片':'屏幕效果';el('photoDone').hidden=!cropping();el('photoDone').disabled=!crReady;
    el('photoBack').textContent=cropping()?'返回':'收起';el('photoResume').hidden=false;
    el('editLeft').style.display='';el('go').style.display='';
    if(cropping()){
      stepDone=false;clearTimeout(goResetTmr);goEl.textContent=GO_LABEL;el('studioRepeat').hidden=true;
      clearTimeout(previewTimer);previewWant=null;previewOK=false;goEl.disabled=true;
      if(crReady){var data=cr.getData();cr.resize();crCropMax();cr.setData(data);resetZoom();}
      el('photoDone').focus({preventScroll:true});
    }else{requestAnimationFrame(function(){fitPreview();cropInvalid();schedulePreview(false);});}
  }
  function close(){
    closeOptions();mode='';pane.classList.remove('photo-cropping','photo-preview');document.body.classList.remove('photo-active');document.body.style.top='';
    pane.style.height='';prevWrapEl.style.width='';prevWrapEl.style.height='';window.scrollTo(0,scrollY);
  }
  function done(){if(!crReady)return;open('preview');}
  window.xcPhotoStudio={open:open,cropping:cropping,syncZoom:syncZoom,resetZoom:resetZoom};
  el('photoDone').onclick=done;el('studioDone').onclick=done;
  el('photoCompose').onclick=el('studioEdit').onclick=function(){open('crop');};
  el('photoResume').onclick=function(){open('preview');};
  el('photoBack').onclick=function(){if(cropping()){open('preview');return;}if(history.state&&history.state.photo)history.back();else close();};
  window.addEventListener('popstate',function(e){if(mode&&!(e.state&&e.state.photo))close();});
  el('photoZoom').oninput=function(){if(crReady&&zoomBase)cr.zoomTo(zoomBase*Number(this.value)/100);};
  el('photoReplace').addEventListener('change',function(){takePickedFile(this);});
  el('photoOptionClose').onclick=closeOptions;
  document.querySelectorAll('[data-photo-option]').forEach(function(b){
    b.setAttribute('aria-expanded','false');b.onclick=function(){
      closeOptions();var node=el(b.dataset.photoOption);option={node:node,home:node.parentNode,next:node.nextSibling};
      el('photoOptionBody').append(node);
      el('photoOptionTitle').textContent=b.textContent;sheet.hidden=false;pane.classList.add('photo-options');b.setAttribute('aria-expanded','true');el('photoOptionClose').focus({preventScroll:true});
    };
  });
  el('photoZoom').addEventListener('change',function(){cropInvalid();});
  window.addEventListener('keydown',function(e){if(e.key!=='Escape'||!mode)return;e.preventDefault();if(!sheet.hidden)closeOptions();else el('photoBack').click();});
  function resized(){if(mode)pane.style.height=Math.round(window.visualViewport?window.visualViewport.height:window.innerHeight)+'px';clearTimeout(resizeTimer);resizeTimer=setTimeout(function(){if(mode==='preview')fitPreview();else if(cropping()&&crReady){var data=cr.getData();cr.resize();crCropMax();cr.setData(data);resetZoom();}},150);}
  window.addEventListener('resize',resized);if(window.visualViewport)window.visualViewport.addEventListener('resize',resized);
  if(window.ResizeObserver)new ResizeObserver(fitPreview).observe(stage);
})();
