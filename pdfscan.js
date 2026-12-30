const fs=require('fs'), zlib=require('zlib');
const buf=fs.readFileSync('C:/Project1C/PanelLed/novastar.pdf');
let out=[], idx=0;
while(true){
  const s=buf.indexOf('stream',idx); if(s<0) break;
  let p=s+6; if(buf[p]===13)p++; if(buf[p]===10)p++;
  const e=buf.indexOf('endstream',p); if(e<0) break;
  const data=buf.slice(p,e);
  let dec=null;
  try{dec=zlib.inflateSync(data);}catch(err){ try{dec=zlib.inflateRawSync(data);}catch(e2){} }
  if(dec) out.push(dec);
  idx=e+9;
}
const all=Buffer.concat(out).toString('latin1');
console.log('decoded', all.length);
for (const key of ['MRV','MRV336','MRV-336','MRV 336','336']) {
  const re=new RegExp(key.replace(/[.*+?^${}()|[\]\\]/g,'\\$&'),'gi');
  const m=all.match(re); console.log(key, m?m.length:0);
}
const i=all.toUpperCase().indexOf('MRV');
if(i>=0){ console.log('context:', all.slice(Math.max(0,i-300), i+300).replace(/[^\x20-\x7E]/g,' ')); }
