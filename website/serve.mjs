import {createServer} from "node:http";
import {createReadStream, statSync, realpathSync} from "node:fs";
import {resolve, sep, extname} from "node:path";
import {pipeline} from "node:stream";
const root = realpathSync(process.argv[3] ?? "out/site");
const mime = {html:"text/html; charset=utf-8",css:"text/css",js:"text/javascript",mjs:"text/javascript",
 wasm:"application/wasm",json:"application/json",woff2:"font/woff2",mp4:"video/mp4",mp3:"audio/mpeg",webp:"image/webp",
 svg:"image/svg+xml",jpg:"image/jpeg",png:"image/png",txt:"text/plain; charset=utf-8",md:"text/markdown; charset=utf-8",wgsl:"text/plain"};
const port = Number(process.argv[2] ?? 8080);

// Video players seek with single byte ranges. Send the full file for
// unsupported units, multipart requests or validators we cannot match.
function byteRange(req, size) {
 const range = req.headers.range;
 if (req.method !== "GET" || !range || req.headers["if-range"] ||
     !/^bytes=/i.test(range) || range.includes(",")) return;
 const match = /^bytes=(\d*)-(\d*)$/i.exec(range);
 if (!match) return null;
 const [, first, last] = match;
 const start = first ? Number(first) : Math.max(0, size - Number(last));
 const end = first && last ? Math.min(Number(last), size - 1) : size - 1;
 return start <= end ? {start, end} : null;
}

const server = createServer((req,res)=>{
 try {
  let path = decodeURIComponent(new URL(req.url,"http://127.0.0.1").pathname);
  if (path.endsWith("/")) path+="index.html";
  const file = realpathSync(resolve(root,"."+path));
  if (!file.startsWith(root+sep)) throw new Error();
  const stat = statSync(file);
  if (!stat.isFile()) throw new Error();
  const range = byteRange(req, stat.size);
  res.setHeader("Accept-Ranges", "bytes");
  if (range === null) {
   res.writeHead(416, {"Content-Range": "bytes */"+stat.size, "Content-Length": 0});
   return res.end();
  }
  if (range) res.setHeader("Content-Range", `bytes ${range.start}-${range.end}/${stat.size}`);
  res.writeHead(range ? 206 : 200, {
   "Content-Type": mime[extname(file).slice(1)] || "application/octet-stream",
   "Content-Length": range ? range.end - range.start + 1 : stat.size
  });
  if (req.method === "HEAD") return res.end();
  pipeline(createReadStream(file, range), res, () => {});
 } catch {res.writeHead(404);res.end("File not found");}
});
server.listen(port,"127.0.0.1",()=>console.log("http://127.0.0.1:"+server.address().port+"/"));
