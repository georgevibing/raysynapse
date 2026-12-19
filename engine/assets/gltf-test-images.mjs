// SPDX-License-Identifier: MIT
// Synthetic 4x4 red alternatives. The source PNG has a different pattern.
// ffmpeg -f lavfi -i color=red:s=4x4 -frames:v 1 -c:v libwebp -lossless 1 red.webp
// basisu -ktx2 -uastc -file red.png -output_file red.ktx2
const alternatives = [
  ['EXT_texture_webp', 'image/webp', 'UklGRhwAAABXRUJQVlA4TA8AAAAvA8AAAAcQ9Y/+ByKi/wEA'],
  [
    'KHR_texture_basisu',
    'image/ktx2',
    'q0tUWCAyMLsNChoKAAAAAAEAAAAEAAAABAAAAAAAAAAAAAAAAQAAAAEAAAACAAAAaAAAACwAAACUAAAAJAAAAAAAAAAAAAAAAAAAAAAAAAC4AAAAAAAAABYAAAAAAAAAEAAAAAAAAAAsAAAAAAAAAAIAKACmAQIAAwMAAAAAAAAAAAAAAAB/AAAAAAAAAAAA/////x8AAABLVFh3cml0ZXIAQmFzaXMgVW5pdmVyc2FsIDEuMTYAACi1L/0gEG0AADi3HwDgH3oAAQAFMAI=',
  ],
];

export async function* alternateTextureGlbs(doc, io) {
  for (const [extension, mime, content] of alternatives) {
    // Write both images, then add the fallback link that the normal exporter omits.
    const alternate = doc.createTexture().setMimeType(mime).setImage(Buffer.from(content, 'base64'));
    const bytes = Buffer.from(await io.writeBinary(doc));
    alternate.dispose();
    const end = 20 + bytes.readUInt32LE(12);
    for (const mode of ['optional', 'required', 'both-required', 'shared', 'missing']) {
      const gltf = JSON.parse(bytes.toString('utf8', 20, end));
      gltf.extensionsUsed = [...(gltf.extensionsUsed ?? []), extension];
      const source = gltf.images.length - 1;
      if (mode.endsWith('required')) gltf.extensionsRequired = [extension];
      for (const texture of gltf.textures) {
        texture.extensions = { [extension]: { source } };
        if (mode === 'required' || mode === 'missing') delete texture.source;
      }
      if (mode === 'shared') gltf.textures.push({ source });
      const text = JSON.stringify(gltf);
      const chunk = Buffer.from(text.padEnd(Math.ceil(text.length / 4) * 4));
      const output = Buffer.concat([bytes.subarray(0, 20), chunk, bytes.subarray(end)]);
      output.writeUInt32LE(output.length, 8);
      output.writeUInt32LE(chunk.length, 12);
      yield { extension, mime, mode, glb: output };
    }
  }
}
