// The image resizing of @gltf-transform/functions builds functions from text, which a strict
// content security policy blocks. Importing a model never calls it.
const unused = () => { throw Error('This part of glTF Transform is not available in the browser'); };
export const getPixels = unused, savePixels = unused, lanczos2 = unused, lanczos3 = unused;
export default unused;
