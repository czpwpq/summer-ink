const fs=require('fs'),vm=require('vm'),assert=require('assert');
const page=fs.readFileSync(__dirname+'/../page/index.html','utf8');
const context={atob,Uint8Array,Uint8ClampedArray,Float64Array,Int32Array,Math,JSON,Infinity,Date,$:()=>null,window:{},PANEL:{w:768,h:552,id:1},EW:552,EH:768};
vm.createContext(context);
vm.runInContext(page.slice(page.indexOf('var PAL ='),page.indexOf('function contentRect(')),context);
function fn(name){let start=page.indexOf('function '+name+'('),at=page.indexOf('{',start),depth=1,end=at+1;for(;depth;end++){if(page[end]==='{')depth++;if(page[end]==='}')depth--;}return page.slice(start,end);}
vm.runInContext(['rotateCW','packIdx','crc16','frameWithHeader'].map(fn).join('\n'),context);
vm.runInContext(fs.readFileSync(__dirname+'/../page/recipe.js','utf8'),context);
const recipe=context.moinkRecipe;
for(const mode of ['natural','adaptive','gray','naive']){
 const settings=Object.assign({},context.DEF,{mode,warmBoost:.42}),saved=JSON.stringify(settings),raw=new Float64Array(64*64*3);
 const colours=[[220,140,90],[30,90,140],[120,120,120],[240,230,200],[80,22,40],[65,140,70]];
 for(let i=0;i<64*64;i++)for(let c=0;c<3;c++)raw[i*3+c]=colours[Math.floor(i/64)%colours.length][c];
 const expected=context.warmMap(new Float64Array(raw),64,64,settings),mapped=recipe.map(new Float64Array(raw),64,64,settings);
 assert.deepStrictEqual(Array.from(mapped),Array.from(expected),'same style must have identical mapping');assert.strictEqual(JSON.stringify(settings),saved);
 const base=context.quantize(mapped,64,64,settings),copy=Array.from(mapped),output=recipe.quantize(mapped,64,64,settings);
 assert.deepStrictEqual(Array.from(mapped),copy);assert.deepStrictEqual(Array.from(output),Array.from(recipe.quantize(mapped,64,64,settings)));
 for(let i=0;i<base.length;i++){
  const rgb=Array.from(mapped.slice(i*3,i*3+3));
  if(base[i]>=2||Math.max(...rgb)-Math.min(...rgb)>18)assert.strictEqual(output[i],base[i]===0?18:base[i],'preserve original colour choice and factory black');
  else assert([0,15,6,16,5,17,8,4,9,1].includes(output[i]));
 }
}
const settings=Object.assign({},context.DEF),neutral=new Float64Array(64*64*3).fill(120);
const basic=context.quantize(neutral,64,64,settings),refined=recipe.quantize(neutral,64,64,settings);
const tone=id=>{const p=recipe.palette[id];return .2126*p[0]+.7152*p[1]+.0722*p[2];};
let mean=0,variance=0,oldVariance=0;for(const id of refined){mean+=tone(id)/4096;variance+=(tone(id)-120)**2/4096;}
for(const id of basic)oldVariance+=(tone(id)-120)**2/4096;
assert(Math.abs(mean-120)<3);assert(variance<oldVariance*.5,'reduce neutral pixel contrast');
// Same RGB black has two drive histories. The real canvas composition path
// must preserve factory-black identity, including when no text is drawn.
const savedQuantize=context.quantize;context.quantize=()=>new Uint8Array([0,0,3,1]);
let rgba=new Uint8ClampedArray(16),overlay=false;
const drawing={fillRect(){rgba.fill(255);},createImageData(w,h){return {data:new Uint8ClampedArray(w*h*4)};},putImageData(im){rgba.set(im.data);},getImageData(){return {data:rgba};}};
context.document={createElement(){return {getContext(){return drawing;}};}};
Object.assign(context,{EW:4,EH:1,img:{},cr:{},crReady:true,cfg:Object.assign({},context.DEF,{mode:'naive',autoLevels:0,sharpen:0}),contentRect:()=>({x:0,y:0,w:4,h:1}),getCropCanvas:()=>({width:4,height:1}),toBuf:()=>new Float64Array([20,0,0,80,80,80,220,0,0,255,255,255]),drawObjs(){if(overlay){rgba[8]=255;rgba[9]=255;rgba[10]=255;}}});
const composite=recipe.composite(4,1);assert.strictEqual(composite[0],18);assert.strictEqual(composite[2],3);
overlay=true;assert.strictEqual(recipe.composite(4,1)[2],1,'text/overlay changes must still map');
context.quantize=savedQuantize;context.EW=552;context.EH=768;
const ids=new Uint8Array(552*768);
for(let i=0;i<ids.length;i++)ids[i]=(i*7+Math.floor(i/552)*3)%19;
const frames=recipe.frames(ids);assert.strictEqual(frames.length,4);
for(let stage=0;stage<4;stage++){
 const frame=frames[stage];assert.strictEqual(frame.length,106000);assert.deepStrictEqual(Array.from(frame.slice(0,8)),[165,90,1,1,3,0,2,40]);
 assert.strictEqual((frame[12]<<8)|frame[13],context.crc16(frame.slice(16)));
 const history=[[1,3,1,0],[1,0,0,0],[2,0,0,0],[3,0,0,0],[1,1,0,0],[1,3,1,2],[1,3,1,1],[2,3,0,1],[1,3,1,3],[1,2,0,2],[3,3,0,0],[3,0,0,1],[3,0,0,3],[2,2,0,0],[2,3,0,3],[1,1,1,0],[1,2,0,0],[1,1,1,2],[0,0,0,0]];
 for(let y=0;y<768;y+=17)for(let x=0;x<552;x+=19){let id=ids[y*552+x],want=history[id][stage],offset=16+(551-x)*192+(y>>2);assert.strictEqual((frame[offset]>>(6-2*(y%4)))&3,want);}

}
assert(page.includes('id="recipePhoto"')&&page.includes('id="nasColour"'));
console.log('PASS: all original styles and protected colour choices; neutral pixel contrast; factory-black identity through canvas composition; overlays; 19 drive identities, four frame CRCs and portrait orientation');
