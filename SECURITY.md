# Security policy

[Report a vulnerability privately through GitHub](https://github.com/georgevibing/raysynapse-renderer/security/advisories/new). Keep suspected vulnerabilities, proof-of-concept files and sensitive logs out of public issues, discussions and pull requests.

## What to include

- The affected component and release tag, commit hash or page URL.
- The smallest steps needed to reproduce the problem, with a synthetic input if practical.
- The impact you observed and any conditions needed to trigger it.

Remove credentials, personal information and proprietary assets. If the form is unavailable, see [GitHub's private reporting guide](https://docs.github.com/en/code-security/how-tos/report-and-fix-vulnerabilities/report-privately). You can ask for a private contact in a public issue without describing the vulnerability.

## Supported versions

RaySynapse is in alpha. Reports about [published releases](https://github.com/georgevibing/raysynapse-renderer/releases) and `main` are welcome. Fixes are best effort, with no guaranteed response time or backports.

## Trust boundaries

- Use trusted inputs for the [pack](engine/assets/README.md) and [rig](engine/animation/README.md) readers. Treat offline compilation and validation as part of your asset pipeline.
- The [browser viewer](examples/model-viewer/README.md#local-glb-import-and-limits) processes self-contained `.glb` files up to 32 MiB locally without uploading them. Keep private models out of issue attachments.
- Keep the [development server](examples/model-viewer/serve.mjs) on loopback (`127.0.0.1`) and serve only the viewer directory.
- The [texture compiler](engine/assets/textures.mjs) runs `basis_transcoder.js` from the directory you supply. Choose a trusted installation. For [optional Streamline reconstruction](engine/device/d3d12/upscale/README.md), use trusted local binaries and keep signature checks enabled.
