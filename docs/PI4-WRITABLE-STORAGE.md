# Pi 4 writable storage plan

## Directory growth and recovery — UTM

`make check-redsea-growth-transaction` exercises an isolated host prototype
that relocates root and nested directories using an already-owned undo journal.
It tests rollback after failures and torn sector writes during relocation,
rejects cross-links and cycles, and exercises a prototype for preserving the
EFI commit record while borrowing the shared journal. A read-only UTM admission
prototype checks recognized layouts and rejects pending upgrade state. The
host-only `make check-redsea-growth-images` uses disposable 128 MiB and 1 GiB
image copies and samples interruptions during writes and recovery; the 1 GiB
fixture contains the user's preserved Hello.TXT and a prior EFI commit.
The UTM guest now uses these mechanisms for automatic directory growth. The
installed system recovers a pending transaction before enabling disk writes,
and the installer recovers it before using the shared EFI journal. Admission
checks reject ambiguous ownership or an incompatible pending upgrade. Tests
use disposable QEMU disk copies, including abrupt guest termination during a
journal write and subsequent file preservation. New raw Pi images and explicit
in-guest Pi installs reserve a separate, checksummed journal before the source
banks. Marked volumes run journal recovery before Pi enables data writers, and
full-directory `FileWrite` calls now use the Pi private journal and shared
RedSea relocation transaction. Recovery failure leaves the backend
unavailable. Existing images without the marker retain their original
geometry and do not grow directories. The new Pi growth path has host
transaction coverage and a successful desktop build, but has not yet passed a
booted Pi guest test, power-cut recovery test, or physical SD interruption
test. Pi growth therefore remains an unaccepted implementation until those
tests show existing and new files survive.

The layout and recovery adapter are checked by `make check-block-device`
(native installer, reboot rediscovery, invalid-marker rejection, and rollback
before writes), `make check-redsea-growth-transaction` (113 Pi-private-journal
relocation failure points with torn writes), and a synthetic image-builder
exercise (raw RedSea, marker, clean journal, and source-bank verification). A
full 1 GiB Pi image also built and passed image verification. These checks do
not test the guest's full-directory call path, power-cut recovery, or physical
SD behavior; those remain the next acceptance gates.

## Automatic startup candidate — 2026-11-17

The prepared microSD image now attempts to open its unique ZealOS data partition
at startup, before desktop and source initialization. It checks card readiness,
write protection, partition bounds, the source-bank headers, and the RedSea
root before enabling the respective writers. If opening fails, the desktop
continues with writers disabled; `psdopen` remains available for diagnosis or
retry. The live USB installer does not automatically open its SD target.
On 2026-11-17, the user confirmed on a physical Pi 4B that a file saved on
the new image remained after a cold reboot without running `psdopen`.
See the [automatic SD persistence acceptance](acceptance/pi4-auto-sd-persistence-2026-11-17.json).
The 2026-11-15 physical pass below used explicit `psdopen`. Older notes below
refer to that previous opt-in build where they conflict with this result.

## Earlier implementation snapshot

The following section records the earlier opt-in storage milestone. Statements
about startup binding and `psdopen` here are superseded by the automatic-startup
result above; later physical and release evidence is linked there.

- The Pi desktop build boots from the firmware-provided FAT boot volume and
  bundles the ZealOS source tree in `boot/sources.tar`.
- The Pi desktop has a manual `psdread` diagnostic and `psdopen` retry command.
  `psdread` initializes the eMMC2 SDHCI controller, identifies the card, reads
  sector 0, and scans the primary partition table without writes. Current
  desktop startup also validates and binds the unique ZealOS data partition
  automatically; `psdopen` never formats storage. The PIO sector write and
  flush path has host simulation coverage and passed physical Pi 4B persistence
  checks.
- SDHCI clock, command, paired-register, R2 response, and CSD-capacity helpers
  have host tests. The driver derives the identification-clock divider from
  the advertised SDHCI base clock. These tests validate calculations, not the
  electrical/controller behavior on a Pi.
- The `phdmi` diagnostic now also asks Pi firmware for the measured eMMC2
  clock rate. This is diagnostic groundwork only; it does not touch the
  controller or card.
- Earlier Pi desktop builds left the SD backend unbound until `psdopen`; the
  current build attempts the same validated binding during startup.
- A platform-neutral block backend now owns RedSea geometry, absolute-sector
  I/O, source-bank ranges, and flush behavior. UTM binds its PCI VirtIO disk to
  that interface. Raw-disk read/write checks and a source-store cold-boot
  persistence check pass against disposable cloned UTM disks.
- A host-testable, bounds-checked MBR/GPT primary-partition scanner now
  validates partition extents, rejects overlaps and extended MBR layouts, and
  verifies GPT header and entry-table CRCs. Its fixture test is included in
  `make check-pi4-platform`. The manual `psdread` diagnostic now passes
  sector reads to this scanner; the result still needs validation on the
  physical Pi.
- The block backend can now discover the unique ZealOS data partition (MBR
  type `0xDA` or the ZealOS GPT type GUID) and expose it as a partition-relative
  disk. The planned layout reserves two 32 MiB append-only source banks at its
  end and maps the preceding sectors as the RedSea region. All generic block
  reads and writes are translated through the partition start and kept within
  its length. UTM continues to expose its existing whole-disk layout and now
  enables stock RedSea file writes only when its writable VirtIO disk has a
  validated stock root and flush support. The Pi kernel attempts to bind its SD
  backend during startup, with `psdopen` available to retry.
  A host test now exercises RedSea/source-bank reads and writes through the
  translated backend, rejects out-of-range writes, and verifies the MBR and
  FAT boot partition remain unchanged. This checks the memory-mapped block
  layer, not physical SD card behavior.
- The 128-sector bootstrap formatter and eight-entry root writer remain for
  bring-up diagnostics; neither startup binding nor `psdopen` uses them for the
  stock-format data volume. Once bound, the Pi backend supports RedSea
  `FileWrite` create/replace, regular-file `FileDel`, `DirMake`, empty-directory
  deletion, and recursive `DelTree` within existing directory capacity. Pi
  automatic directory growth is not implemented. File moves use copy then
  delete and have not been verified on physical Pi hardware. File and
  directory deletion tombstone their entry and flush before freeing bitmap
  sectors. A nonempty directory
  cannot be deleted directly; `DelTree` removes its contents first. If freeing
  fails, sectors leak rather than risking a live entry pointing at free space.
  This is useful writable storage, but not yet complete stock filesystem
  parity.
- The bounded SDHCI backend uses conservative single-sector CMD17/CMD24 PIO
  operations with capacity checks and CMD13/DAT-busy flush confirmation.
  Multi-sector backend requests are split into single-sector commands. These
  paths have a fake-controller read/write/flush test but have not yet been
  validated against a physical Pi SD controller. Startup and `psdopen` both
  bind only the validated MBR type `0xDA` or ZealOS GPT data partition.
- The current UTM ISO passes a disposable-VirtIO stock RedSea test for
  `FileWrite`, `FileDel`, `DirMake`, refusing a direct nonempty-directory
  delete, empty-directory deletion, recursive `DelTree`, slot/allocation
  reuse, and persistence across a cold QEMU reboot ([acceptance record](acceptance/pi-raw-image-redsea-deltree-candidate-2026-11-12.json)).
This validates the filesystem operations over the generic block layer; it
does not validate the Pi SDHCI controller or replace physical-card testing.
  A separate current-image probe covers the mounted RedSea `DiskCheck` path and
  `TOSMisc` dispatcher on a disposable VirtIO fixture
  ([acceptance record](acceptance/tosmisc-redsea-current-c161534e-qemu-2026-11-12.json)).
- The inspected `ZEALPI` card uses an MBR with a single FAT32 partition
  spanning the card. There is no data partition or free tail to adopt as-is.

## Target layout and install flow

Latest prepared 8 GiB raw-image candidate:
`build/zealos-pi4b-current-prepared-2026-11-12.img`, SHA-256
`d9a8d21b872de57e725be6fe0f8132efc1f52a887f14e888cb721cbbb31bc93b`. It was
built from the current Pi desktop staging output; image structure, payload
read-back, partition-bounded block I/O, and fake SDHCI write/flush/read-back
checks passed. It has not been flashed to or booted from a physical card. See
the [current prepared-image acceptance record](acceptance/pi-raw-image-current-prepared-2026-11-12.json).

The current bring-up setup is an image-flash workflow, not the UTM ISO
installer. `scripts/build-pi-image.py` builds a Pi-specific whole-card raw
image on the host from a copied pftf boot-volume directory plus
`build/pi-desktop-esp`. Raspberry Pi Imager then writes that image to the
microSD. The builder does not touch a physical card.

The image has two MBR partitions:

1. A 512 MiB FAT32 partition (type `0x0C`) containing Pi firmware/UEFI boot
   files and the ZealOS boot payload.
2. A ZealOS data partition (type `0xDA`) occupying the rest of the image. Its
   first region is reserved for RedSea, followed by the reserved Pi growth
   journal and its layout marker; two 32 MiB append-only source banks remain at
   the end. The builder initializes a full-size RedSea volume with `/Home` and
   `/Tmp` plus the source-bank headers. These are regions inside one data
   partition, not additional partitions. The journal is connected to startup
   recovery and the marked-layout growth path, which still needs Pi runtime
   acceptance. The current builder emits MBR, although the runtime scanner
   also recognizes the ZealOS GPT type GUID.

For this development image, startup attempts to initialize the SD controller
and bind the unique ZealOS data partition. Check the boot output for partition
and writer status; `psdopen` can retry binding if startup failed. Generic
disk/source commands reach the card only after successful binding. The image
builder formats the RedSea area as a stock-format volume with `/Home` and
`/Tmp`. Do not run `rspersist` on it: `rspersist` is only for the 128-sector
bring-up format. Ordinary `FileWrite` create/replace, regular-file `FileDel`,
`DirMake`, empty-directory deletion, and recursive `DelTree` can modify RedSea
entries; `.ZC` source saves and deletes continue to use the separate source
banks. Direct deletion refuses nonempty directories. Rename and automatic
growth of a full directory are not enabled. Deletion tombstones and flushes
the directory entry before returning allocated sectors to the bitmap, so later
files remain discoverable and a failure during reclamation leaks space safely.
The graphical editor save and cold-reopen test passed on physical Pi 4B
on 2026-11-15. The user reopened `disk:/test.txt` after a cold reboot and
confirmed that it still contained `hello pi`.
[Image and test record](acceptance/pi4-sd-editor-persistence-2026-11-15.json).
The FAT boot partition is outside the block-device write range.

### Physical-card acceptance

Use a freshly imaged development card. Startup should report a valid ZealOS
data partition, initialized source banks, and enabled RedSea `FileWrite`.
`psdread` can inspect the partition table without writes, and `psdopen` can
retry a failed binding. Neither command formats or repartitions the card.

At the ZealOS prompt, verify an ordinary file in RedSea with:

```text
zc I64 w=FileWrite("disk:/PIWRITE.TXT","persist",7),n=-1; U8 *p=FileRead("disk:/PIWRITE.TXT",&n); Print("PI_REDSEA_WRITE=%d\n",w>=0 && p!=NULL && n==7 && !StrCompare(p,"persist")); Free(p);
```

The output must include `PI_REDSEA_WRITE=1`. Verify the separate source-bank
path as well:

```text
zput Tests/PiSDPersist.ZC I64 PiSDPersist(){return 40+2;}
zload disk:Tests/PiSDPersist.ZC
zcall PiSDPersist
```

The function must return `0x2a`. Power down the Pi, boot the same card again,
and repeat the RedSea read check and the final two source commands. Startup
should bind the data partition automatically; use `psdopen` only if startup
reports a binding failure. Both the saved file and the function must still be
present. Successful file writes flush before return; power the Pi down before
physically removing the card. `zput` exercises the source banks, so it does not
replace the separate RedSea file check above.

The builder requires `mkfs.fat`, `mcopy`, and `mmd` (Homebrew `dosfstools` and
`mtools` on macOS). Example, after copying the current FAT boot volume to a
directory and staging the Pi payload:

```sh
make pi-image PI_FIRMWARE_ROOT=/path/to/copied-pftf-boot PI_IMAGE_SIZE_MIB=8192
```

It writes `build/zealos-pi4b.img`; it never writes to a card. Raspberry Pi
Imager can flash the resulting `.img` to a card at least as large as the image.
Flashing replaces the card's partition table and contents, so this is a fresh
install operation rather than an in-place upgrade. Keep a backup before
flashing a card with files you need.

## Using one microSD card

For an SD-only setup, flash the complete `pi-image` output to one microSD
with Raspberry Pi Imager. Insert that card in the Pi's built-in slot and
boot directly to the desktop. The current candidate attempts to enable
persistent writes automatically. This first-time flash replaces the card's
partition table and files.

For the optional USB workflow, use a separate USB flash drive for the live
image and leave the same microSD in the Pi's built-in slot. The USB installer
can then refresh the prepared card's data partition while preserving its FAT
boot partition. Remove the USB drive after installation to boot from SD.
Both workflows use just one microSD card.

## Pi 4B live USB installer

Build the FAT-only USB image from a pftf/RPi4 firmware directory and the
current Pi desktop payload.

```sh
make pi-usb-image PI_FIRMWARE_ROOT=/path/to/copied-pftf-boot
```

Flash `build/zealos-pi4b-usb.img` to a USB stick with Raspberry Pi Imager's
**Use custom** option. The Pi EEPROM boot order must try USB mass storage
before SD when both are present. Connect a supported USB keyboard and pointer.
The default Limine entry starts the live desktop. Select the USB entry in
UEFI if it presents both devices.

The SD card must already have the Pi ZealOS firmware and desktop boot files
on FAT and one dedicated ZealOS data partition, marked MBR type `0xDA` or
the ZealOS GPT data type. A card made with `make pi-image` from this
checkout has that layout and the desktop kernel that can load an installed
archive. A FAT-only card needs a prepared target before this procedure.
The data partition needs room for the source archive, RedSea metadata, and
two 32 MiB source banks.

In the live graphical terminal run `zinstall` to check the target and
display its start LBA and sector count. Then run `zinstall ERASE SD` to
replace the filesystem and source banks in that partition. The installer
writes the live source archive to RedSea, initializes both source banks,
reads back each written sector, and flushes before reporting success.
All writes pass through the partition-relative backend. The operation
preserves the partition table and the existing FAT firmware, bootloader,
kernel, and bundled source archive.

After `zinstall: SD data verified`, power off and remove the stick. The
desktop kernel built from this checkout will use the installed archive on
the next SD boot and enable the persistent data and source writers. Look
for `Pi SD: using installed source archive` in the serial boot log. An
older SD kernel will continue to use the source archive on FAT, so stage a
compatible SD boot payload before the test if the existing kernel predates
this feature. The installation itself only updates the data partition.

Check `zput Tests/PiSDPersist.ZC I64 PiSDPersist(){return 40+2;}` in the
desktop terminal, cold boot again and run `zload disk:Tests/PiSDPersist.ZC`
followed by `zcall PiSDPersist`. Expect `0x2a`. For hardware acceptance,
compare a before/after hash of the card's boot partition and partition table.
The image build and partition-isolation tests run on the host. USB boot,
native SD I/O and cold-boot persistence require a physical Pi 4B check.

## Remaining storage verification

The bounded block-device interface, partition scanner, startup binding,
ordinary file writes, source-bank persistence, raw image builder, and Pi
journaled growth implementation are present. Host tests cover partition
bounds, journal recovery, torn relocation writes, source-bank behavior, and
the image layout. The full-directory Pi `FileWrite` path has not yet been run
on a booted Pi image. The next storage acceptance is to run an image-backed
host harness through the Pi-specific grow and recovery entry points, fill and
grow root and nested directories, interrupt a journaled write, reboot the
fixture, and verify every pre-existing and newly written file. Then boot the
resulting image on a spare Pi card and repeat the write and cold-boot checks,
checking that the firmware FAT partition remains unchanged. Rename and
writable USB storage are still outside the implemented feature set.

## Acceptance boundary

Writable storage is complete only when Pi ZealOS can discover the intended
data partition, use its RedSea/source files through the regular APIs, survive
a cold reboot with saved data intact, and leave the firmware FAT partition
unchanged. A successful SDHCI register probe or a host-built image alone does
not meet that bar.
