// The tag and the asset names of a release. Scripts, the workflows and the release test agree on these.
// One SDK was published under its own tag before releases were unified. Its names stay as published.
export const legacySdk = "0.1.0-cpp.1";
// The channel of a version: alpha, beta or stable. A version in no channel is never released.
export function channel(version) {
  const match = /^(?:0|[1-9]\d*)\.(?:0|[1-9]\d*)\.(?:0|[1-9]\d*)(?:-(alpha|beta)\.[1-9]\d*)?$/.exec(version);
  return match ? match[1] ?? "stable" : null;
}
// The name a reader sees: Alpha 5, Beta 1, or the version itself when it is stable.
export function label(version) {
  const match = /-(alpha|beta)\.(\d+)$/.exec(version);
  return match ? match[1][0].toUpperCase() + match[1].slice(1) + " " + match[2] : version;
}
export function names(version) {
  const legacy = version === legacySdk;
  return {
    tag: (legacy ? "sdk-" : "v") + version,
    web: `raysynapse-${version}-web.zip`,
    source: `raysynapse-${version}-source.zip`,
    sdk: legacy ? `raysynapse-${version}.tar.gz` : `raysynapse-${version}-sdk.tar.gz`,
    vcpkg: legacy ? `raysynapse-vcpkg-${version}.zip` : `raysynapse-${version}-vcpkg.zip`,
    sums: "SHA256SUMS.txt",
    // GitHub marks alpha and beta as prereleases. A stable release becomes the latest.
    prerelease: channel(version) !== "stable",
  };
}
