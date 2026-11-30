/* Compile a local RGB photo with the exact shipped JS selector and frame packer. */
const fs=require('fs'),vm=require('vm'),assert=require('assert'),path=require('path');
const root=path.resolve(__dirname,'..'),page=fs.readFileSync(root+'/page/index.html','utf8');
function fn(name){let start=page.indexOf('function '+name+'('),at=page.indexOf('{',start),depth=1,end=at+1;for(;depth;end++){if(page[end]==='{')depth++;if(page[end]==='}')depth--;}return page.slice(start,end);}
const ctx={atob,Uint8Array,Math,Infinity,PANEL:{w:768,h:552,id:1},EW:552,EH:768,$:()=>null,window:{}};vm.createContext(ctx);
vm.runInContext(['rotateCW','packIdx','crc16','frameWithHeader'].map(fn).join('\n')+'\n'+fs.readFileSync(root+'/page/recipe.js','utf8'),ctx);
vm.runInContext(page.slice(page.indexOf('var PAL ='),page.indexOf('function contentRect(')),ctx);
ctx.DEF=Object.assign({},ctx.DEF,process.argv[5]?JSON.parse(process.argv[5]):{});
const rgb=fs.readFileSync(process.argv[2]),out=process.argv[3];assert.strictEqual(rgb.length,552*768*3);
let mapped=rgb;
if(process.argv[4]==='default'||process.argv[4]==='naive'){
 mapped=ctx.moinkRecipe.map(new Float64Array(rgb),552,768,Object.assign({},ctx.DEF,process.argv[4]==='naive'?{mode:'naive'}:{}));
 let basic=ctx.quantize(ctx.warmMap(new Float64Array(rgb),552,768,ctx.DEF),552,768,ctx.DEF);
 fs.writeFileSync(path.join(out,'reference-basic.bin'),ctx.frameWithHeader(ctx.packIdx(ctx.rotateCW(basic,552,768))));
 let preview=Buffer.alloc(rgb.length);for(let i=0;i<basic.length;i++)for(let c=0;c<3;c++)preview[i*3+c]=ctx.PAL[basic[i]][c];fs.writeFileSync(path.join(out,'reference-basic.rgb'),preview);
}
let ids=ctx.moinkRecipe.quantize(mapped,552,768),hist=Array(ctx.moinkRecipe.palette.length).fill(0),preview=Buffer.alloc(rgb.length);
for(let i=0;i<ids.length;i++){let id=ids[i];hist[id]++;for(let c=0;c<3;c++)preview[i*3+c]=ctx.moinkRecipe.palette[id][c];}
ctx.moinkRecipe.frames(ids).forEach((frame,s)=>fs.writeFileSync(path.join(out,'stage'+s+'.bin'),frame));
fs.writeFileSync(path.join(out,'photo-preview.rgb'),preview);fs.writeFileSync(path.join(out,'photo-ids.bin'),ids);
fs.writeFileSync(path.join(out,'photo-histogram.json'),JSON.stringify(hist));console.log('Compiled shipped photo JS:',hist.join(','));
