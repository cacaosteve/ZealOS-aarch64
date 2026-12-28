# Pi journaled RedSea growth implementation check — 2026-12-26

## Implemented

- New raw Pi images and explicit in-guest Pi installs reserve a 650-record
  journal plus a checksummed layout marker before the two source banks.
- Existing unmarked data partitions retain their previous RedSea geometry and
  do not use the journal.
- Discovery rejects a volume whose geometry claims the new layout but whose
  marker is missing or invalid.
- Pi startup runs journal recovery before enabling data writers. A recovery
  failure leaves the block backend unavailable.
- Full-directory `FileWrite` on a marked layout is connected to the private
  journal and the shared RedSea relocation transaction.

## Host evidence

- `make check-block-device` passed. It covers installer reservation, marker
  rediscovery, invalid-marker rejection, one journaled RedSea write rolled
  back before writers are re-enabled, and source-bank/FAT isolation.
- `make check-redsea-growth-transaction` passed. Root, nested, UTM-relative,
  and Pi-private-journal relocation cases exercised 113, 116, 113, and 113
  failure points, including torn-write variants. The test also covers
  interrupted commit and rejects cross-links and cycles.
- `make check-redsea-growth-images` passed its 128 MiB and 1 GiB disposable
  UTM prototype checks. Those tests are not Pi guest tests.
- `make check-pi4-platform` passed.
- `make pi-image PI_FIRMWARE_ROOT=build/pftf-rpi4-v1.53
  PI_IMAGE=build/zealos-pi4b-pi-growth-candidate.img PI_IMAGE_SIZE_MIB=1024`
  built and verified a fresh 1 GiB image.

Artifact SHA-256:

```text
9e60d4f1a8c44f3cc8ab1e3406fcdd95b546247ed0c0131db7e93a35316bbe4f  build/zealos-pi4b-pi-growth-candidate.img
```

The image is a host build artifact. No physical card was opened or written.
The Pi-specific `FileWrite` growth path has not yet been exercised in a booted
Pi guest or against power interruption on a real SD card. Do not treat this as
Pi runtime acceptance until files survive those tests.
