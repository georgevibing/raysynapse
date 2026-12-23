// SPDX-License-Identifier: MIT
// Small model and picture files for the import tests, written here so that none has to be stored.
import { PNG } from 'pngjs';

export const text = (value) => new TextEncoder().encode(value);
export const png = (width, height, pixel) => {
  const out = new PNG({ width, height });
  for (let i = 0; i < width * height; ++i) out.data.set(pixel(i % width, Math.floor(i / width)), i * 4);
  return new Uint8Array(PNG.sync.write(out));
};

// An FBX file as text: one triangle in centimetres with a material, and with a bone that turns if asked.
export function fbx({ application = 'Maya', colour = [0.5, 0.5, 0.5], properties = '', picture = null, slot = 'DiffuseColor', walk = false, up = 1 } = {}) {
  const curve = (id, values) => ` AnimationCurve: ${id}, "AnimCurve::", "" {
  KeyVer: 4008
  KeyTime: *2 {
   a: 0,46186158000
  }
  KeyValueFloat: *2 {
   a: ${values}
  }
  KeyAttrFlags: *1 {
   a: 260
  }
  KeyAttrDataFloat: *4 {
   a: 0,0,0,0
  }
  KeyAttrRefCount: *1 {
   a: 2
  }
 }
`;
  return text(`; FBX 7.4.0 project file
FBXHeaderExtension:  {
 FBXHeaderVersion: 1003
 FBXVersion: 7400
 SceneInfo: "SceneInfo::GlobalInfo", "UserData" {
  Properties70:  {
   P: "Original|ApplicationName", "KString", "", "", "${application}"
  }
 }
}
GlobalSettings:  {
 Version: 1000
 Properties70:  {
  P: "UpAxis", "int", "Integer", "",${up}
  P: "UpAxisSign", "int", "Integer", "",1
  P: "FrontAxis", "int", "Integer", "",${up === 2 ? 1 : 2}
  P: "FrontAxisSign", "int", "Integer", "",${up === 2 ? -1 : 1}
  P: "CoordAxis", "int", "Integer", "",0
  P: "CoordAxisSign", "int", "Integer", "",1
  P: "UnitScaleFactor", "double", "Number", "",1
 }
}
Objects:  {
 Geometry: 1, "Geometry::Leaf", "Mesh" {
  Vertices: *9 {
   a: 0,0,0,100,0,0,0,100,0
  }
  PolygonVertexIndex: *3 {
   a: 0,1,-3
  }
  LayerElementUV: 0 {
   Version: 101
   Name: "map1"
   MappingInformationType: "ByPolygonVertex"
   ReferenceInformationType: "Direct"
   UV: *6 {
    a: 0,0,1,0,0,1
   }
  }
  LayerElementMaterial: 0 {
   Version: 101
   Name: ""
   MappingInformationType: "AllSame"
   ReferenceInformationType: "IndexToDirect"
   Materials: *1 {
    a: 0
   }
  }
  Layer: 0 {
   Version: 100
   LayerElement:  {
    Type: "LayerElementUV"
    TypedIndex: 0
   }
   LayerElement:  {
    Type: "LayerElementMaterial"
    TypedIndex: 0
   }
  }
 }
 Model: 2, "Model::Leaf", "Mesh" {
 }
 Material: 3, "Material::Paint", "" {
  ShadingModel: "phong"
  Properties70:  {
   P: "DiffuseColor", "Color", "", "A",${colour}
${properties}
  }
 }
${picture ? ` Texture: 4, "Texture::Picture", "" {\n  FileName: "${picture}"\n  RelativeFilename: "${picture}"\n }\n` : ''}${walk ? ` NodeAttribute: 9, "NodeAttribute::Arm", "LimbNode" {
  TypeFlags: "Skeleton"
 }
 Model: 5, "Model::Arm", "LimbNode" {
  Properties70:  {
   P: "Lcl Translation", "Lcl Translation", "", "A",0,50,0
  }
 }
 Deformer: 6, "Deformer::Skin", "Skin" {
  Version: 101
 }
 Deformer: 7, "SubDeformer::Arm", "Cluster" {
  Version: 100
  Indexes: *3 {
   a: 0,1,2
  }
  Weights: *3 {
   a: 1,1,1
  }
  Transform: *16 {
   a: 1,0,0,0,0,1,0,0,0,0,1,0,0,-50,0,1
  }
  TransformLink: *16 {
   a: 1,0,0,0,0,1,0,0,0,0,1,0,0,50,0,1
  }
 }
 AnimationStack: 20, "AnimStack::Armature|Wave", "" {
  Properties70:  {
   P: "LocalStop", "KTime", "Time", "",46186158000
   P: "ReferenceStop", "KTime", "Time", "",46186158000
  }
 }
 AnimationLayer: 21, "AnimLayer::Base", "" {
 }
 AnimationCurveNode: 22, "AnimCurveNode::R", "" {
  Properties70:  {
   P: "d|X", "Number", "", "A",0
   P: "d|Y", "Number", "", "A",0
   P: "d|Z", "Number", "", "A",0
  }
 }
${curve(23, '0,90')}` : ''}}
Connections:  {
 C: "OO",2,0
 C: "OO",1,2
 C: "OO",3,2
${picture ? ` C: "OP",4,3, "${slot}"\n` : ''}${walk ? ' C: "OO",5,0\n C: "OO",9,5\n C: "OO",6,1\n C: "OO",7,6\n C: "OO",5,7\n C: "OO",21,20\n C: "OO",22,21\n C: "OP",22,5, "Lcl Rotation"\n C: "OP",23,22, "d|Z"\n' : ''}}
`);
}

// A square for an OBJ file, with a UV map.
export const quad = 'v 0 0 0\nv 1 0 0\nv 1 1 0\nv 0 1 0\nvt 0 0\nvt 1 0\nvt 1 1\nvt 0 1\n';

// The corners of one triangle.
export const corners = [[0, 0, 0], [2, 0, 0], [0, 3, 0]];
export function ply(format, { faces = '3 0 1 2', colours = true } = {}) {
  const [size, ...ring] = faces ? faces.split(' ').map(Number) : [];
  const head = `ply\nformat ${format} 1.0\ncomment written by a test\nelement vertex 3\nproperty float x\nproperty float y\nproperty float z\n${colours ? 'property uchar red\nproperty uchar green\nproperty uchar blue\n' : ''}element face ${faces ? 1 : 0}\nproperty list uchar int vertex_indices\nend_header\n`;
  if (format === 'ascii') return text(head + corners.map((p) => [...p, ...(colours ? [255, 0, 188] : [])].join(' ')).join('\n') + `\n${faces}\n`);
  const body = Buffer.alloc(3 * 15 + (faces ? 1 + 4 * size : 0)), big = format === 'binary_big_endian';
  corners.forEach((p, i) => {
    p.forEach((x, k) => body[big ? 'writeFloatBE' : 'writeFloatLE'](x, i * 15 + k * 4));
    body.set([255, 0, 188], i * 15 + 12);
  });
  if (faces) body[45] = size;
  ring.forEach((x, k) => body[big ? 'writeInt32BE' : 'writeInt32LE'](x, 46 + k * 4));
  return new Uint8Array(Buffer.concat([Buffer.from(head), body]));
}

// An OpenEXR picture of 32-bit floats without compression.
export function exr(width, height, pixel) {
  const parts = [], attribute = (name, type, data) => parts.push(Buffer.from(`${name}\0${type}\0`), Buffer.from(Uint32Array.of(data.length).buffer), Buffer.from(data));
  const box = new Uint8Array(Int32Array.of(0, 0, width - 1, height - 1).buffer), float = (...x) => new Uint8Array(Float32Array.from(x).buffer);
  parts.push(Buffer.from([0x76, 0x2f, 0x31, 0x01, 2, 0, 0, 0]));
  attribute('channels', 'chlist', Buffer.concat([...'BGR'].map((name) => Buffer.concat([Buffer.from(name + '\0'), Buffer.from(Int32Array.of(2, 0, 1, 1).buffer)])).concat(Buffer.from([0]))));
  attribute('compression', 'compression', [0]);
  attribute('dataWindow', 'box2i', box);
  attribute('displayWindow', 'box2i', box);
  attribute('lineOrder', 'lineOrder', [0]);
  attribute('pixelAspectRatio', 'float', float(1));
  attribute('screenWindowCenter', 'v2f', float(0, 0));
  attribute('screenWindowWidth', 'float', float(1));
  parts.push(Buffer.from([0]));
  const start = parts.reduce((sum, part) => sum + part.length, 0) + height * 8, line = width * 12;
  parts.push(Buffer.from(BigUint64Array.from({ length: height }, (_, y) => BigInt(start + y * (line + 8))).buffer));
  for (let y = 0; y < height; ++y) {
    parts.push(Buffer.from(Int32Array.of(y, line).buffer));
    for (const c of [2, 1, 0]) parts.push(Buffer.from(Float32Array.from({ length: width }, (_, x) => pixel(x, y)[c]).buffer));
  }
  return new Uint8Array(Buffer.concat(parts));
}

// A USD scene as text, and an archive of files as .usdz: stored, never compressed.
export const usda = (body, head = 'metersPerUnit = 1') => text(`#usda 1.0\n(\n  ${head}\n)\n${body}`);
export function usdz(files) {
  const parts = [], index = [], field = (size, value) => Uint8Array.from({ length: size }, (_, i) => (value >>> (i * 8)) & 255);
  let at = 0;
  for (const [name, bytes] of Object.entries(files)) {
    const sizes = [...field(4, 0), ...field(4, bytes.length), ...field(4, bytes.length), ...field(2, name.length), ...field(2, 0)], label = text(name);
    index.push(Uint8Array.from([...field(4, 0x02014b50), ...field(4, 0), ...field(8, 0), ...sizes, ...field(10, 0), ...field(4, at), ...label]));
    parts.push(Uint8Array.from([...field(4, 0x04034b50), ...field(10, 0), ...sizes, ...label]), bytes);
    at += 30 + name.length + bytes.length;
  }
  const size = index.reduce((sum, part) => sum + part.length, 0), count = index.length;
  return new Uint8Array(Buffer.concat([...parts, ...index, Uint8Array.from([...field(4, 0x06054b50), ...field(4, 0), ...field(2, count), ...field(2, count), ...field(4, size), ...field(4, at), 0, 0])]));
}
