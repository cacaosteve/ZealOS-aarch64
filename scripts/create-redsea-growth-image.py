#!/usr/bin/env python3
"""Create a disposable expanded-layout image for RedSea growth tests.

The input must be the current 128 MiB ARM64 installer disk image. The output
is a sparse 1 GiB disk with the same EFI contents/source banks, an expanded
ZealOS data partition, and a small Home/Hello.TXT RedSea fixture.
"""
import argparse
import pathlib
import shutil
import struct
import zlib

SECTOR = 512
LEGACY_SECTORS = 262144
TARGET_SECTORS = 2097152
RS_BASE = 130911
SRC_A = 131039
SRC_B = 196575
SRC_SECTORS = 65536
DATA_GUID = bytes((0x6C, 0x61, 0x65, 0x7A, 0x73, 0x6F, 0x52, 0x41,
                   0x6D, 0x36, 0x34, 0, 0, 0, 0, 1))


def crc(data: bytes | bytearray) -> int:
    return zlib.crc32(data) & 0xFFFFFFFF


def put(buf: bytearray, offset: int, value: int, width: int = 8) -> None:
    struct.pack_into('<Q' if width == 8 else '<I', buf, offset, value)


def entry(attr: int, name: bytes, cluster: int, size: int) -> bytes:
    result = bytearray(64)
    struct.pack_into('<H', result, 0, attr)
    result[2:2 + len(name)] = name
    struct.pack_into('<QQ', result, 40, cluster, size)
    return result


def make_image(template: pathlib.Path, output: pathlib.Path) -> None:
    if template.resolve() == output.resolve():
        raise ValueError('output must be a separate disposable file')
    if not template.is_file() or template.stat().st_size != LEGACY_SECTORS * SECTOR:
        raise ValueError('template must be a regular 128 MiB installer disk image')
    output.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(template, output)
    bank_b = TARGET_SECTORS - 33 - SRC_SECTORS
    bank_a = bank_b - SRC_SECTORS
    redsea_sectors = bank_a - RS_BASE
    bitmap_cluster = (redsea_sectors + 4095) // 4096
    root_cluster = bitmap_cluster + 1
    home_cluster = root_cluster + 1
    tmp_cluster = home_cluster + 8
    file_cluster = tmp_cluster + 1

    with output.open('r+b') as disk:
        disk.truncate(TARGET_SECTORS * SECTOR)

        def read(lba: int) -> bytearray:
            disk.seek(lba * SECTOR)
            result = disk.read(SECTOR)
            if len(result) != SECTOR:
                raise OSError(f'short read at LBA {lba}')
            return bytearray(result)

        def write(lba: int, data: bytes | bytearray) -> None:
            if len(data) != SECTOR:
                raise ValueError('all fixture writes must be exactly one sector')
            disk.seek(lba * SECTOR)
            disk.write(data)

        # Preserve the EFI partition entry and replace the two legacy source
        # entries with the expanded ZealOS data partition, matching
        # src/install_layout.h.
        primary = read(1)
        entries = bytearray(128 * 128)
        entries[:128] = read(2)[:128]
        data = bytearray(128)
        data[:16] = DATA_GUID
        data[16:32] = primary[56:72]
        data[31] ^= 0x80
        put(data, 32, RS_BASE)
        put(data, 40, TARGET_SECTORS - 34)
        for i, char in enumerate(b'ZealOS data'):
            data[56 + i * 2] = char
        entries[128:256] = data
        for index in range(32):
            block = entries[index * SECTOR:(index + 1) * SECTOR]
            write(2 + index, block)
            write(TARGET_SECTORS - 33 + index, block)

        put(primary, 32, TARGET_SECTORS - 1)
        put(primary, 48, TARGET_SECTORS - 34)
        put(primary, 88, crc(entries))
        put(primary, 16, 0, 4)
        put(primary, 16, crc(primary[:92]), 4)
        write(1, primary)
        backup = bytearray(primary)
        put(backup, 24, TARGET_SECTORS - 1)
        put(backup, 32, 1)
        put(backup, 72, TARGET_SECTORS - 33)
        put(backup, 16, 0, 4)
        put(backup, 16, crc(backup[:92]), 4)
        write(TARGET_SECTORS - 1, backup)

        mbr = read(0)
        put(mbr, 458, min(TARGET_SECTORS - 1, 0xFFFFFFFF), 4)
        write(0, mbr)

        # Relocate both seeded source banks to the positions used by the
        # expanded installer layout. Copy only nonzero sectors to keep the
        # generated file sparse.
        for offset in range(SRC_SECTORS):
            for source, destination in ((SRC_A + offset, bank_a + offset),
                                        (SRC_B + offset, bank_b + offset)):
                block = read(source)
                if any(block):
                    write(destination, block)

        boot = bytearray(SECTOR)
        boot[3] = 0x88
        put(boot, 16, redsea_sectors)
        put(boot, 24, root_cluster)
        put(boot, 32, bitmap_cluster)
        put(boot, 40, struct.unpack_from('<Q', primary, 56)[0] | 1)
        boot[510:512] = b'\x55\xaa'
        write(RS_BASE, boot)
        bitmap = bytearray(SECTOR)
        struct.pack_into('<H', bitmap, 0, (1 << (file_cluster - bitmap_cluster + 1)) - 1)
        write(RS_BASE + 1, bitmap)

        root = bytearray(SECTOR)
        root[:64] = entry(0x410, b'.', root_cluster, SECTOR)
        root[64:128] = entry(0x410, b'..', root_cluster, 0)
        root[128:192] = entry(0x410, b'Home', home_cluster, 4096)
        root[192:256] = entry(0x410, b'Tmp', home_cluster + 8, SECTOR)
        write(RS_BASE + root_cluster, root)
        home = bytearray(SECTOR)
        home[:64] = entry(0x410, b'.', home_cluster, 4096)
        home[64:128] = entry(0x410, b'..', root_cluster, 0)
        home[128:192] = entry(0x400, b'Hello.TXT', file_cluster, 15)
        write(RS_BASE + home_cluster, home)
        tmp = bytearray(SECTOR)
        tmp[:64] = entry(0x410, b'.', tmp_cluster, SECTOR)
        tmp[64:128] = entry(0x410, b'..', root_cluster, 0)
        write(RS_BASE + tmp_cluster, tmp)
        payload = b'alskdjflasdkjf\x05'.ljust(SECTOR, b'\0')
        write(RS_BASE + file_cluster, payload)

    print(f'PASS disposable expanded RedSea fixture: {output} '
          f'({TARGET_SECTORS * SECTOR} bytes; Hello.TXT preserved)')


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('template', type=pathlib.Path)
    parser.add_argument('output', type=pathlib.Path)
    args = parser.parse_args()
    make_image(args.template, args.output)


if __name__ == '__main__':
    main()
