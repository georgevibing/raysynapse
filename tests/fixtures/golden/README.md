# Golden compiled asset fixtures

Small immutable files captured from historical RaySynapse revisions to verify backward compatibility in `make portable` and CI. Do not edit these bytes after check-in; add new fixtures for later format versions instead.

| File | Bytes | Format | Produced by | SHA-256 |
| --- | ---: | --- | --- | --- |
| `alpha3-studio.pack` | 785 | `SCENE001` (v1) | `v0.1.0-alpha.3` (`83105991f729`) `engine/assets/studio.mjs` | `79d096738a5cc4c215777db69bcc9b248424999e97faa5b3c00c6ea625c71f52` |
| `alpha3-ribbon.rig` | 1,573 | `SKIN0001` + `SCENE001` (v1) | `v0.1.0-alpha.3` (`83105991f729`) `engine/animation/ribbon.mjs` | `5596ab01657fb984f1cc59112610b3c69bff441ef3b6c36e7dd49973a05898cd` |
| `alpha3-materials.json` | 462 | `engine.materials.v1` | `v0.1.0-alpha.3` schema (inherited library with `Paper`, `Pigment0`, `Pigment1`) | `36a2a0a7ee85299c707f9ab99b51564b8b13fbdcb4464e0561d95b1b944f63f8` |
| `alpha3-snapshot.json` | 1,365 | `engine.material-snapshot.v1` | `v0.1.0-alpha.3` schema (2 draws, 1 split instance `Trim`) | `85bfaaa46dc9cfbe43f245cc9fc0372f277aafa66941343ecf335ac076bc1a52` |
| `baseline-studio.pack` | 785 | `SCENE001` (v1) | `stock-baseline` (`f9f233f88a02`) `engine/assets/studio.mjs` | `79d096738a5cc4c215777db69bcc9b248424999e97faa5b3c00c6ea625c71f52` |
| `baseline-ribbon.rig` | 1,573 | `SKIN0001` + `SCENE001` (v1) | `stock-baseline` (`f9f233f88a02`) `engine/animation/ribbon.mjs` | `5596ab01657fb984f1cc59112610b3c69bff441ef3b6c36e7dd49973a05898cd` |
| `baseline-uastc.pack` | 651 | `SCENE001` (v1 + T1 UASTC `Format` 9/10) | `stock-baseline` (`f9f233f88a02`) `engine/assets/pack.mjs` + `textures.mjs` (`compressMipsToUastc`, 4×4 sRGB8 + linear normal) | `0205a8ad9c7aa01dc59d73b52067ba16e76cd4f48d9747c3ca859a5aa7ae290d` |

## Reproduction

```sh
# v0.1.0-alpha.3 fixtures
git show v0.1.0-alpha.3:engine/assets/studio.mjs > ...
node engine/assets/studio.mjs tests/fixtures/golden/alpha3-studio.pack
node engine/animation/ribbon.mjs tests/fixtures/golden/alpha3-ribbon.rig

# stock-baseline (f9f233f) fixtures
node engine/assets/studio.mjs tests/fixtures/golden/baseline-studio.pack
node engine/animation/ribbon.mjs tests/fixtures/golden/baseline-ribbon.rig
```

`baseline-uastc.pack` encodes one 4×4 sRGB colour map (`(220, 80, 40, 255)`) and one 4×4 flat normal map (`(128, 128, 255, 255)`) through `compressMipsToUastc` from revision `f9f233f88a02` (`Format::uastcsrgb = 10` and `Format::uastc = 9`, 3 mips each, 48 bytes per texture).

The `RSE1` (v1) baked environment compatibility fixture is constructed byte-for-byte in the portable C++ test (`16`-byte `0x31455352` header, `128×96`, CRC-32, uniform `1.0` half-float tiles) to avoid committing a 96 KiB constant file.
