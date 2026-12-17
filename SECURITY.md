# Security Policy

## Supported versions

This repository is an early developer preview. Security fixes are handled on a best-effort basis with no formal support SLA during alpha.

| Version | Status |
|---|---|
| `0.1.0-alpha.1` | Developer preview (best-effort fixes only) |

## Reporting a vulnerability

Do not open a public issue, pull request or discussion for a suspected security vulnerability.

Use **GitHub Private Vulnerability Reporting** on this repository's **Security** tab when it is enabled. No separate email address or external reporting service is configured for this preview. If Private Vulnerability Reporting is not enabled yet, open a brief public issue without technical exploit details asking a maintainer to enable private reporting.

Include these details in a private report.

- Affected file path or component (for example `engine/assets/pack.cpp`, `examples/model-viewer/web/pack-glb.mjs` or `examples/model-viewer/serve.mjs`)
- Release tag or commit hash tested
- Minimal reproduction steps and a small proof-of-concept input where practical
- Expected security impact (such as out-of-bounds access, integer overflow, path traversal or unintended code execution)

## Trust boundaries

- Binary pack and rig readers (`engine::assets`, `engine::animation`) validate headers, counts, hierarchy, transforms and buffer bounds before use and throw on malformed inputs, though they target offline-compiled assets rather than untrusted files.
- The browser model viewer (`examples/model-viewer`) unpacks local `.glb` files up to 32 MiB on the client with no server upload.
- The development server (`examples/model-viewer/serve.mjs`) is intended strictly for loopback (`127.0.0.1`) use and not for untrusted networks.
- Passing a Basis Universal transcoder directory to `engine/assets/textures.mjs` executes `basis_transcoder.js` from that directory, so supply only trusted local files. Enabling `ENGINE_ENABLE_STREAMLINE=ON` on Windows is opt-in and off by default, excludes proprietary DLLs and requires trusted local binaries with signature checks enabled.
