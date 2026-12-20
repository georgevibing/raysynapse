// The tag and the asset names of a release. Scripts, the workflows and the release test agree on these.
// One SDK was published under its own tag before releases were unified. Its names stay as published.
export const legacySdk = "0.1.0-cpp.1";
export function names(version) {
  const legacy = version === legacySdk;
  return {
    tag: (legacy ? "sdk-" : "v") + version,
    web: `raysynapse-${version}-web.zip`,
    source: `raysynapse-${version}-source.zip`,
    sdk: legacy ? `raysynapse-${version}.tar.gz` : `raysynapse-${version}-sdk.tar.gz`,
    vcpkg: legacy ? `raysynapse-vcpkg-${version}.zip` : `raysynapse-${version}-vcpkg.zip`,
    sums: "SHA256SUMS.txt",
  };
}
