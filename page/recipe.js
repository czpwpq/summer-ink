/* Profile3: preserve original style/colour quantization. Refine neutral K/W
   only. Factory black ID18 must retain its identity through composition. */
var moinkRecipe=(function(){
  var palette=[[0,0,0],[255,253,255],[255,189,17],[188,0,0],[213,223,233],[136,141,148],[73,81,87],[143,123,67],[186,188,186],[235,236,238],[151,0,0],[216,58,16],[235,119,68],[137,110,25],[187,155,48],[38,53,53],[118,136,144],[158,171,183]];
  var histories=[[1,3,1,0],[1,0,0,0],[2,0,0,0],[3,0,0,0],[1,1,0,0],[1,3,1,2],[1,3,1,1],[2,3,0,1],[1,3,1,3],[1,2,0,2],[3,3,0,0],[3,0,0,1],[3,0,0,3],[2,2,0,0],[2,3,0,3],[1,1,1,0],[1,2,0,0],[1,1,1,2]];
  palette.push([0,0,0]);histories.push([0,0,0,0]);
  function enabled(){return !!($('recipePhoto')&&$('recipePhoto').checked);}
  function map(buf,w,h,settings){return warmMap(buf,w,h,settings);}
  function recipeQuantize(mapped,w,h,settings){
    settings=settings||(typeof cfg==='object'?cfg:DEF);
    var ids=quantize(mapped,w,h,settings),ramp=[0,15,6,16,5,17,8,4,9,1];
    var tones=ramp.map(function(id){var p=palette[id];return .2126*p[0]+.7152*p[1]+.0722*p[2];});
    for(var y=0;y<h;y++)for(var x=0;x<w;x++){
      var i=y*w+x,r=mapped[i*3],g=mapped[i*3+1],b=mapped[i*3+2];
      if(ids[i]>=2||Math.max(r,g,b)-Math.min(r,g,b)>18){if(ids[i]===0)ids[i]=18;continue;}
      var target=.2126*r+.7152*g+.0722*b,k=1;while(k<ramp.length-1&&tones[k]<target)k++;
      var t=Math.max(0,Math.min(1,(target-tones[k-1])/(tones[k]-tones[k-1])));
      var hash=Math.imul(x,374761393)^Math.imul(y,668265263);hash=Math.imul(hash^(hash>>>13),1274126177);var threshold=((hash^(hash>>>16))>>>0)/4294967296;
      ids[i]=ramp[t>threshold?k:k-1];
    }
    return ids;
  }
  function composite(cw,ch){
    var cv=document.createElement('canvas');cv.width=cw;cv.height=ch;
    var originalIDs=new Uint8Array(cw*ch);originalIDs.fill(1);
    var ctx=cv.getContext('2d',{willReadFrequently:true});ctx.fillStyle='#fff';ctx.fillRect(0,0,cw,ch);
    if(img&&cr&&crReady){
      var r0=contentRect(),s=cw/EW,r={x:Math.round(r0.x*s),y:Math.round(r0.y*s),w:Math.round(r0.w*s),h:Math.round(r0.h*s)},cc=getCropCanvas(r.w,r.h);
      if(cc&&cc.width&&cc.height){
        var mapped=map(toBuf(cc),r.w,r.h,cfg),pixels=recipeQuantize(mapped,r.w,r.h,cfg),im=ctx.createImageData(r.w,r.h);
        for(var y=0;y<r.h;y++)for(var x=0;x<r.w;x++){var i=y*r.w+x,p=palette[pixels[i]],xx=x+r.x,yy=y+r.y;if(xx>=0&&xx<cw&&yy>=0&&yy<ch)originalIDs[yy*cw+xx]=pixels[i];im.data[i*4]=p[0];im.data[i*4+1]=p[1];im.data[i*4+2]=p[2];im.data[i*4+3]=255;}
        ctx.putImageData(im,r.x,r.y);
      }
    }
    drawObjs(ctx,cfg.textOn?cfg.objsImg:[],cw,ch);
    var rgba=ctx.getImageData(0,0,cw,ch).data,ids=new Uint8Array(cw*ch);
    for(var i=0;i<ids.length;i++){var prior=palette[originalIDs[i]];if(rgba[i*4]===prior[0]&&rgba[i*4+1]===prior[1]&&rgba[i*4+2]===prior[2]){ids[i]=originalIDs[i];continue;}var best=0,distance=Infinity;for(var k=0;k<palette.length;k++){var p=palette[k],dr=rgba[i*4]-p[0],dg=rgba[i*4+1]-p[1],db=rgba[i*4+2]-p[2],d=dr*dr+dg*dg+db*db;if(d<distance){distance=d;best=k;}}ids[i]=best;}
    return ids;
  }
  function frames(ids){
    var output=[];
    for(var s=0;s<4;s++){
      var codes=new Uint8Array(ids.length);
      for(var i=0;i<ids.length;i++)codes[i]=histories[ids[i]][s];

      output.push(frameWithHeader(packIdx(rotateCW(codes,EW,EH))));
    }
    return output;
  }
  async function push(){
    if(PANEL.id!==1||PANEL.w!==768||PANEL.h!==552){msg('实验混色需要 A1 / 768×552 顺序驱动','err');return;}
    if(window.recipeSending)return;
    window.recipeSending=true;goEl.disabled=true;stepDone=false;
    try{
      var payloads=frames(composite(EW,EH)),session=0,last;
      for(var s=0;s<4;s++){
        goEl.textContent='混色 '+(s+1)+'/4';msg(s?'正在生成中间色，请等待…':'正在建立四色底图，请等待…','');
        var ctrl=new AbortController(),timer=setTimeout(function(){ctrl.abort();},35000);
        try{
          var r=await fetch(api('/api/recipe?stage='+s+(s?'&session='+session:'&profile=3')),{method:'POST',headers:{'Content-Type':'application/octet-stream'},body:payloads[s],signal:ctrl.signal});
          if(!r.ok)throw Error(await r.text());last=await r.json();if(!last.ok)throw Error(last.error);session=last.session;
        }finally{clearTimeout(timer);}
      }
      stepDone=true;msg('混色已完成，用时 '+(last.elapsed_ms/1000).toFixed(1)+' 秒，请核对屏幕','ok');
    }catch(e){msg('混色已停止：'+e.message+'。重新推送会从新底图开始。','err');}
    finally{window.recipeSending=false;goEl.disabled=false;goEl.textContent=GO_LABEL;updateSteps();}
  }
  if($('recipePhoto')){$('recipePhoto').checked=!!cfg.recipe;$('recipePhoto').onchange=function(){cfg.recipe=this.checked;saveCfg();schedulePreview(false);};}
  return {palette:palette,histories:histories,map:map,quantize:recipeQuantize,enabled:enabled,composite:composite,frames:frames,push:push};
})();
