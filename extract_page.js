const fs=require('fs');
const src=fs.readFileSync('C:/Project1C/PanelLed/MC1368C_ESP32C3/MC1368C_ESP32C3.ino','utf8');
const a=src.indexOf('static void handleRoot()');
const b=src.indexOf('static void handleStatus()');
const block=src.slice(a,b);
let out='', i=0;
while(i<block.length){
  const c=block[i];
  if(c==='"'){
    let s=''; i++;
    while(i<block.length){
      const d=block[i];
      if(d==='\\'){ s+=block[i+1]; i+=2; continue; }
      if(d==='"'){ i++; break; }
      s+=d; i++;
    }
    out+=s;
  } else i++;
}
fs.writeFileSync('C:/Project1C/PanelLed/page_preview.html',out);
console.log('length', out.length);
console.log('buttons:', (out.match(/<button/g)||[]).length);
console.log('script tags:', (out.match(/<script/g)||[]).length);
console.log('has input:', out.includes('<input'));
console.log('ends:', JSON.stringify(out.slice(-120)));
