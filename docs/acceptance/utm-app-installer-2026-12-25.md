# UTM installer and application regressions — 2026-12-25

## Command and result

The following target sequence passed on the recovered development tree:

```sh
FW_VARS_IN=/opt/homebrew/share/qemu/edk2-aarch64-vars.fd \
make check-home-path check-iso-installer check-autocomplete \
  check-vocabulary-program check-demo-chess check-demo-tictactoe \
  check-demo-loadtest check-demo-lock
```

The `check-arm64-source.py` source-overlay verifier passed at the targets that
invoke it. The focused runtime results were:

- Home/source workflow: graphical desktop and keyboard focus, home aliases,
  relative source/include behavior, task/context isolation, save and cold
  reboot/reopen (`Home reboot 42`).
- ISO install: live boot, disposable VirtIO disk install, full image read-back,
  installed-disk boot, captured VirtIO audio, source save, and saved value
  after another cold reboot.
- Autocomplete: boot dictionary, suggestion popup and Ctrl+F1 fill-in.
- Vocabulary: answer and definition, Escape, shell recovery.
- Chess: board rendering, Escape cleanup and terminal recovery.
- TicTacToe: board drawing, two mouse turns, Escape and terminal recovery.
- MultiCore LoadTest and Lock: source app startup, key exit and terminal
  recovery. Both use the current CPU-0 fallback; these runs do not prove
  multicore execution or lock contention.

## Four-vCPU smoke check

As a separate follow-up, the MultiCore LoadTest probe passed with QEMU configured
for `-smp 4`. The guest still binds `mp_count` to 1 in `src/zc/runtime.c`, so
the pass proves that the CPU-0 fallback remains usable when the VM exposes four
vCPUs. It is not SMP scheduling evidence. Log:
`build/check-demo-loadtest-pci.log`, SHA-256
`992600a50b54698c272e6e8a334ee25aac33ee66b3a9ac8ab11d9e714ea909c7`.

The ISO installer target used `build/zealos-aarch64-hello.iso`, SHA-256
`840e1b98ca5e399e80da62853a7db3b5ee7703795250c5254d3680c92f11d980`.
The QEMU run wrote only disposable test images under `build/` and temporary
directories; no physical media was touched.

## Evidence hashes

| Artifact | SHA-256 |
| --- | --- |
| `build/check-home-path-pci.log` | `3ae7de46d0df75901fbfc3955ce21359a60459ad757d0a42f6738906f3433ca0` |
| `build/check-iso-installer-live.log` | `9a06113fdf95b035f077ac25b01f67ec8e13ca1f1c4202096aef9bf196db55cb` |
| `build/check-iso-installer-disk-boot.log` | `e677f5966d76405ad056e7117ea63e12baa250fe461e425430ddf301d7c36625` |
| `build/check-iso-installer-reboot.log` | `9b739143b136742bf76b19e0e6ef83daa9289de5e62cff3dec59168fa683cee5` |
| `build/check-iso-installer-audio.wav` | `fdc0c35a91ca43482c8ec81ad37a208a9a2370b43c0ea5fb12ed089ec19b2ed3` |
| `build/check-autocomplete-pci.log` | `589c4eac084d37edf8c3895be09e4a73f28e97341bc07cab1cb6cf8e64794ac1` |
| `build/check-vocabulary-pci.log` | `d3f7e9539e502b6696a65d869c9a365114e31bb4b9aa534d1fec1f33c88177e6` |
| `build/check-demo-chess-pci.log` | `fdc09dc97665436b2c12641dc1d06da8a7ad92c06482ae6ad3f6e5b6bcd61d59` |
| `build/check-demo-tictactoe-pci.log` | `1b1e4e6738cdc99f16245626fa70a2f85f86c8606a9488da95a4f3fa8746e30a` |
| `build/check-demo-loadtest-pci.log` | `f08e5362c821d60f2b11a996c129720870209a88271e0bdd92c8f440da1652f7` |
| `build/check-demo-lock-pci.log` | `873ec875878a677205d5cb4bf5be38e85fff5452b00c5abbb935be6e65b80b76` |

## Limits

This acceptance is automated QEMU evidence, not a fresh live UTM GUI session
or physical Pi 4B test. The tested ISO is the installer test artifact, not a
release asset. Tests ran against ARM64 Git base
`0e734dd9630b9a96ff1ececfb3a633a52b1b4af0` with uncommitted recovered changes.
