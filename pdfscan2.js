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
let i=0, n=0;
while((i=all.toUpperCase().indexOf('MRV', i))>=0 && n<19){
  console.log('---', n, 'at', i, ':', all.slice(Math.max(0,i-120), i+120).replace(/[^\x20-\x7E]/g,' ').replace(/\s+/g,' '));
  i+=3; n++;
}
