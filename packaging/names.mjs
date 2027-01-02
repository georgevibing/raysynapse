// The tag and asset names of a release, shared by the scripts, the workflows and the release test.

// The channel of a version: alpha, beta or stable. A version in no channel is never released.
export function channel(version) {
  const match = /^(?:0|[1-9]\d*)\.(?:0|[1-9]\d*)\.(?:0|[1-9]\d*)(?:-(alpha|beta)\.[1-9]\d*)?$/.exec(version);
  return match ? match[1] ?? "stable" : null;
}
// The display name of a version: Alpha 5, Beta 1, or the version itself when it is stable.
export function label(version) {
  const match = /-(alpha|beta)\.(\d+)$/.exec(version);
  return match ? match[1][0].toUpperCase() + match[1].slice(1) + " " + match[2] : version;
}
export function names(version) {
  return {
    tag: "v" + version,
    web: `raysynapse-${version}-web.zip`,
    source: `raysynapse-${version}-source.zip`,
    sdk: `raysynapse-${version}-sdk.tar.gz`,
    vcpkg: `raysynapse-${version}-vcpkg.zip`,
    npm: `raysynapse-${version}-npm.tgz`,
    sums: "SHA256SUMS.txt",
    // GitHub marks alpha and beta as prereleases. A stable release becomes the latest.
    prerelease: channel(version) !== "stable",
  };
}

// The npm tag of a version. npm i raysynapse installs the tag latest. Until there is a stable version
// that is the newest alpha or beta. Afterwards those get a tag of their own and latest stays stable.
export function npmTag(version, latest) {
  const kind = channel(version);
  return kind === "stable" || !latest || channel(latest) !== "stable" ? "latest" : kind;
}
