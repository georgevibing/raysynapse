import {createServer} from "node:http";
import {createReadStream, statSync, realpathSync} from "node:fs";
import {resolve, sep, extname} from "node:path";
const root = realpathSync("out/site");
const mime = {html:"text/html; charset=utf-8",css:"text/css",js:"text/javascript",mjs:"text/javascript",
 wasm:"application/wasm",json:"application/json",woff2:"font/woff2",mp4:"video/mp4",webp:"image/webp",
 svg:"image/svg+xml",jpg:"image/jpeg",txt:"text/plain; charset=utf-8",wgsl:"text/plain"};
const port = Number(process.argv[2] ?? 8080);
createServer((req,res)=>{
 try {
  let path = decodeURIComponent(new URL(req.url,"http://127.0.0.1").pathname);
  if (path.endsWith("/")) path+="index.html";
  const file = realpathSync(resolve(root,"."+path));
  if (!file.startsWith(root+sep) || !statSync(file).isFile()) throw new Error();
  res.writeHead(200,{"Content-Type":mime[extname(file).slice(1)] || "application/octet-stream"});
  createReadStream(file).on("error",()=>res.destroy()).pipe(res);
 } catch {res.writeHead(404);res.end("File not found");}
}).listen(port,"127.0.0.1",()=>console.log("http://127.0.0.1:"+port+"/"));
