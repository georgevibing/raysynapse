// Original two-sided railway ticket. Ink only. Use local OFL faces from the website.
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { createRequire } from 'node:module';
import { dirname } from 'node:path';
if (process.argv.length !== 3) throw Error('Pass the output path for the ink atlas, e.g. out/ticket/face.png');
mkdirSync(dirname(process.argv[2]), {recursive: true});
const {chromium} = createRequire(import.meta.url)(process.env.VIEWER_PLAYWRIGHT ?? '@playwright/test');
const fonts = ['@fontsource/ibm-plex-mono/files/ibm-plex-mono-latin-600-normal.woff2',
               '@fontsource-variable/manrope/files/manrope-latin-wght-normal.woff2']
              .map(f => readFileSync('node_modules/'+f).toString('base64'));
const b = await chromium.launch({channel:'chromium',headless:true,args:['--disable-gpu']});
try {
  const png = await (await b.newPage()).evaluate(async fonts => {
   for (const [i,f] of fonts.entries()) {
    const face = new FontFace('Ticket'+i, 'url(data:font/woff2;base64,'+f+')', {weight:i?'200 800':'600'});
    document.fonts.add(await face.load());
   }
   const c=document.createElement('canvas');
   c.width=c.height=2048;
   const g=c.getContext('2d');
   const ink='#133f45', paper='#f1d9a8', red='#9e3422', pale='#b7b08c';
   function rect(x,y,w,h,t=ink){g.fillStyle=t;g.fillRect(x,y,w,h);}
   function type(s,x,y,size,color=ink,face=0,spacing=0){
    g.fillStyle=color; g.font=(face?800:600)+' '+size+'px Ticket'+face;
    g.letterSpacing=spacing+'px';g.fillText(s,x,y);
   }
   function border(x,y,w,h,l,t=ink){g.strokeStyle=t;g.lineWidth=l;g.strokeRect(x,y,w,h);}
   function lines(x,y,width,height,n){
    g.save();g.beginPath();g.rect(x,y,width,height);g.clip();
    for(let i=0;i<n;++i){
     g.beginPath();
     for(let j=0;j<=width;j+=2){
      let h=y+i*height/n+22*Math.sin(j/44+.09*i)+11*Math.cos(j/23-.16*i);
      g.lineTo(x+j,h);
     }
     g.strokeStyle=pale;g.lineWidth=1.65;g.stroke();
    }
    g.restore();
   }
   rect(0,0,2048,2048,paper);
   for(let side=0;side<2;side++){
    g.save();g.translate(0,side*1024);
    border(78,67,1892,890,7);border(92,81,1864,862,2);
    if(!side){
     lines(112,110,1820,810,90);
     rect(116,109,1412,128);
     type('N I G H T   L I N E',173,200,75,paper,1);
     type('SINGLE     /    04',1024,197,40,paper);
     type('WESTHAVEN',165,411,136,ink,1,-2);
     type('NORTH PIER',165,573,136,ink,1,-2);
     rect(166,624,1319,5);
     for(let [x,k,v] of [[169,'DEP','23.48'],[555,'TRACK','07'],[893,'COACH','B'],[1214,'SEAT','16']]){
      type(k,x,707,42,red,0,5);type(v,x,808,95);
     }
     type('VIA  SALTMARSH   /   VALID FOR ONE JOURNEY',171,899,37);
     g.save();g.translate(1192,365);g.rotate(-.16);
     border(-176,-51,378,160,6,red);border(-166,-41,358,140,2,red);
     type('14 NOV',-138,54,76,red);g.restore();
     g.save();g.translate(1840,853);g.rotate(-Math.PI/2);
     type('A  372  671',0,0,98,red);type('INSPECTION  COUPON',0,-122,45,ink,0,4);g.restore();
     for(let i=0;i<30;i++)rect(1577,95+i*28,3,13);
    } else {
     type('NIGHT LINE    /    CONDITIONS OF CARRIAGE',140,203,53,ink,1,1);
     rect(140,244,1750,4);
     ['Keep both parts of this ticket until the end of the journey.',
     'Present this ticket to the guard on request. The coupon',
     'is valid only with the numbered portion attached.',
     'For connections at North Pier please ask the station staff.']
      .forEach((s,i)=>type(s,140,363+72*i,46));
     lines(140,663,1750,110,17);
     type('ISSUING OFFICE  07   /   WESTHAVEN',140,875,48);
     type('A  372  671',1465,875,50,red);
    }
    g.restore();
   }
   return c.toDataURL('image/png').split(',')[1];
  },fonts);
  writeFileSync(process.argv[2], Buffer.from(png,'base64'),{flag:'wx'});
} finally {
  await b.close();
}
