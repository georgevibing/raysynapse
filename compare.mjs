// Error of a real frame against the exact light: node compare.mjs s1012 1 red.png green.png blue.png
// Each PNG is a 1920x1080 frame drawn with fx.measurement = Measurement::exposed and fx.channel 0, 1, 2.
// Its pixels hold a float: R<<24 | G<<16 | B<<8. The exact files hold 480x270 points, RGB and 1 where valid.
import {readFileSync} from 'node:fs'; import {inflateSync} from 'node:zlib'; import {dirname,join} from 'node:path'; import {fileURLToPath} from 'node:url';
const here=dirname(fileURLToPath(import.meta.url)),[scene,view,...files]=process.argv.slice(2);
if(files.length!==3) throw Error('Usage: node compare.mjs <scene> <view 1 or 2> <red.png> <green.png> <blue.png>');
function png(path){
  const b=readFileSync(path),w=b.readUInt32BE(16),h=b.readUInt32BE(20),n={2:3,6:4}[b[25]]; if(b[24]!==8||!n||w!==1920||h!==1080) throw Error(`${path}: need a 1920x1080 8-bit RGB or RGBA PNG`);
  const z=[]; for(let i=8;i<b.length;){const l=b.readUInt32BE(i); if(b.toString('latin1',i+4,i+8)==='IDAT') z.push(b.subarray(i+8,i+8+l)); i+=l+12;}
  const s=inflateSync(Buffer.concat(z)),r=w*n,o=Buffer.alloc(r*h);
  for(let y=0;y<h;y++){const f=s[y*(r+1)]; for(let x=0;x<r;x++){const a=x>=n?o[y*r+x-n]:0,u=y?o[(y-1)*r+x]:0,c=x>=n&&y?o[(y-1)*r+x-n]:0,p=a+u-c,A=Math.abs(p-a),U=Math.abs(p-u),C=Math.abs(p-c); o[y*r+x]=s[y*(r+1)+1+x]+[0,a,u,(a+u)>>1,A<=U&&A<=C?a:U<=C?u:c][f];}}
  return (x,y)=>{const i=(y*w+x)*n,q=Buffer.from([o[i],o[i+1],o[i+2],0]); return q.readFloatBE(0);};
}
const e=readFileSync(join(here,'exact',`${scene}-view${view}.f32`)),at=i=>e.readFloatLE(i*4); let off=0,sum=0,got=0;
files.map(png).forEach((read,c)=>{for(let y=0;y<270;y++)for(let x=0;x<480;x++){const i=(y*480+x)*4; if(!at(i+3)) continue; const v=read(4*x+2,4*y+2),r=at(i+c); off+=Math.abs(v-r); sum+=r; got+=v;}});
console.log(`${scene} view ${view}: error ${(off/sum).toFixed(3)}, brightness against exact ${(got/sum).toFixed(3)}`);
