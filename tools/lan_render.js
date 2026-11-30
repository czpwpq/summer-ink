// Reuse the actual control-page algorithm; do not maintain a second colour pipeline.
const fs=require('fs'),vm=require('vm'),path=require('path');
const page=fs.readFileSync(path.join(__dirname,'../page/index.html'),'utf8');
const match=page.match(/<script>\r?\n"use strict";\r?\n([\s\S]*?)\r?\n<\/script>/);
if(!match)throw Error('control-page script missing');
const pure=match[1].slice(0,match[1].indexOf('var $ = function'));
const s={window:{},console,Uint8Array,Float64Array,Int32Array,Math,JSON,Date};
vm.createContext(s);vm.runInContext(pure,s);
const [w,h,panel]=process.argv.slice(2).map(Number);
if(!((w===768&&h===552)||(w===800&&h===600)))throw Error('geometry');
const rgb=fs.readFileSync(0);if(rgb.length!==w*h*3)throw Error('RGB length');
s.PANEL={id:panel,w,h};
const idx=s.quantize(s.warmMap(new Float64Array(rgb),h,w,s.DEF),h,w,s.DEF);
process.stdout.write(Buffer.from(s.frameWithHeader(s.packIdx(s.rotateCW(idx,h,w)))));
