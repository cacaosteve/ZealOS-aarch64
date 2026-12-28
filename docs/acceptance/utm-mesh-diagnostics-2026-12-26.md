# Mesh diagnostic overhead acceptance — 2026-12-26

## Change

The ARM64 sprite mesh screen callback previously updated debug counters and
copied target/window state for each accepted pixel in normal use. These
per-pixel diagnostics are now opt-in. The compatibility probes enable them
explicitly before the interactive GrModels and Elephant checks. Mesh pixels,
depth testing, lighting, and presentation are not gated by the diagnostics
flag.

`Sprite3DServiceChecks` also verifies the default-off path by drawing a packed
triangle with the flag unset and requiring the per-pixel attempt/write counters
to remain zero. The graphical application probe confirms the enabled path by
observing nonzero mesh pixel attempts and writes for GrModels Man and Ball.

## Verification

Commands:

```sh
python3 scripts/check-upstream.py
python3 scripts/check-arm64-source.py
make esp
FW_VARS_IN=build/edk2-vars.fd python3 scripts/check-compat.py --pci --probe-3d-apps
git diff --check
```

The 3D probe exited successfully. It compiled and ran the mesh, interpolation,
and 3D service fixtures; generated visible GrModels Man and Ball sprites;
observed live mesh raster diagnostics with the flag enabled; rendered and
exercised KeepAway; exercised Titanium input, Escape, and terminal recovery;
and completed the source/compiler, system-server, graphical-keyboard, and
window-demo checks included by this probe. The full transcript is
`build/check-3d-apps-pci.log`.

## Fingerprints

- Pinned upstream ZealOS: `eee210f4379ba3d00b47507f336a158eefb2c993`.
- ARM64 Git base: `0e734dd9630b9a96ff1ececfb3a633a52b1b4af0`; worktree dirty.
- Built source archive SHA-256: `ebfa3c16f28b5e8d1f10fe3df97aec7ddc3edb0cb9eac9bd76b8402aa4535a02`.
- Kernel SHA-256: `bbf042b4245306fd5836c319514176817f31a5cce9431875c9014dc2ff177e18`.
- Probe transcript SHA-256: `450e6436b9a275baba6e8f72383fdf1855bad95ddebd9e69f73e90b451246f6b`.

This is disposable PCI QEMU acceptance evidence. It does not measure a
performance percentage, certify a release ISO, or replace physical Pi 4B
acceptance.
