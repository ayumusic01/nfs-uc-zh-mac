#!/usr/bin/env python3
"""Unpack an Xbox 360 GOD/SVOD (XContent) container into a plain file tree.

The container is a directory holding one header file and a sibling
``<header>.data/DataNNNN`` split archive::

    NFSUC/
    ├── 1039415210661CBBC9E4          # header (content metadata)
    └── 1039415210661CBBC9E4.data/
        ├── Data0000 … Data0031       # 5.1 GB of game payload for 45410876

File metadata is stored as a binary search tree of directory entries whose
nodes live inside the same block stream as the file data; every block is
addressed through a hash-block aware mapping (block -> byte offset inside one
of the DataNNNN fragments).  The implementation follows Xenia's
``StfsContainerDevice`` and supports the three magic placements (XSF, EGDF,
SingleFile); NFS Undercover uses the XSF layout (magic at 0x12000).

Usage::

    python3 tools/god_extract.py /path/to/NFSUC game
    python3 tools/god_extract.py /path/to/NFSUC game --list
"""

import argparse
import os
import struct
import sys
from pathlib import Path

BLOCK_SIZE = 0x800
HASH_BLOCK_SIZE = 0x1000
BLOCKS_PER_L0_HASH = 0x198
HASHES_PER_L1_HASH = 0xA1C4
BLOCKS_PER_FILE = 0x14388
MAX_FILE_SIZE = 0xA290000
MEDIA_MAGIC = b"MICROSOFT*XBOX*MEDIA"


def u24le(b, o=0):
    return b[o] | (b[o + 1] << 8) | (b[o + 2] << 16)


class SVOD:
    def __init__(self, god_dir):
        god_dir = Path(god_dir)
        headers = [p for p in sorted(god_dir.iterdir()) if p.is_file() and p.stat().st_size >= 0xB000]
        if len(headers) != 1:
            raise SystemExit(f"expected exactly one GOD header file in {god_dir}, found {headers}")
        header = headers[0]
        data_dir = Path(str(header) + ".data")

        h = header.read_bytes()[:0xB000]
        self.header_size = struct.unpack_from(">I", h, 0x340)[0]
        self.content_type = struct.unpack_from(">I", h, 0x344)[0]
        self.metadata_version = struct.unpack_from(">I", h, 0x348)[0]
        self.content_size = struct.unpack_from(">Q", h, 0x34C)[0]
        self.title_id = struct.unpack_from(">I", h, 0x360)[0]
        self.features = h[0x391]
        self.num_data_blocks = u24le(h, 0x392)
        self.start_data_block = u24le(h, 0x395)
        self.data_file_count = struct.unpack_from(">I", h, 0x39D)[0]
        self.data_file_size = struct.unpack_from(">Q", h, 0x3A1)[0]
        self.volume_type = struct.unpack_from(">I", h, 0x3A9)[0]

        self.files = []
        for i in range(self.data_file_count):
            path = data_dir / f"Data{i:04d}"
            self.files.append(path.open("rb"))

        f0 = self.files[0]
        f0.seek(0x2000)
        if f0.read(20) == MEDIA_MAGIC and (self.features & 0x40):
            self.svod_layout = "EGDF"
            self.svod_base_offset = 0x0000
            self.magic_offset = 0x2000
        else:
            f0.seek(0x12000)
            if f0.read(20) == MEDIA_MAGIC:
                self.svod_layout = "XSF"
                self.svod_base_offset = 0x10000
                self.magic_offset = 0x12000
            else:
                f0.seek(0xD000)
                if f0.read(20) == MEDIA_MAGIC:
                    self.svod_layout = "SingleFile"
                    self.svod_base_offset = 0xB000
                    self.magic_offset = 0xD000
                else:
                    raise RuntimeError("could not locate SVOD magic block")
        f0.seek(self.magic_offset + 0x14)
        root = struct.unpack("<IIII", f0.read(0x10))
        self.root_block, self.root_size = root[0], root[1]
        self.root_timestamp = root[2], root[3]
        self.entries = []
        self.read_entry(self.root_block, 0)

    def block_to_offset(self, block):
        true_block = block - (self.start_data_block * 2)
        if self.svod_layout == "EGDF":
            true_block += 2
        file_block = true_block % BLOCKS_PER_FILE
        file_index = true_block // BLOCKS_PER_FILE
        offset = 0
        level0_table_count = (file_block // BLOCKS_PER_L0_HASH) + 1
        offset += level0_table_count * HASH_BLOCK_SIZE
        level1_table_count = (level0_table_count // HASHES_PER_L1_HASH) + 1
        offset += level1_table_count * HASH_BLOCK_SIZE
        if self.svod_layout == "SingleFile":
            offset += self.svod_base_offset
        block_address = (file_block * BLOCK_SIZE) + offset
        if block_address >= MAX_FILE_SIZE:
            file_index += 1
            block_address = (block_address % MAX_FILE_SIZE) + 0x2000
        return block_address, file_index

    def read_at(self, address, file_index, length):
        f = self.files[file_index]
        f.seek(address)
        return f.read(length)

    def read_entry(self, block, ordinal, parent_path=""):
        ordinal_offset = ordinal * 4
        block_offset = ordinal_offset // 0x800
        true_ordinal_offset = ordinal_offset % 0x800
        entry_address, entry_file = self.block_to_offset(block + block_offset)
        entry_address += true_ordinal_offset
        d = self.read_at(entry_address, entry_file, 0x0E)
        node_l, node_r, data_block, length, attributes, name_len = struct.unpack("<HHIIBB", d)
        name = self.read_at(entry_address + 0x0E, entry_file, name_len).decode("utf-8", errors="replace")
        path = (parent_path.rstrip("/") + "/" + name).lstrip("/")
        if node_l:
            self.read_entry(block, node_l, parent_path)
        is_dir = bool(attributes & 0x10)
        size = 0 if is_dir else length
        info = {"path": path, "dir": is_dir, "size": size, "block": data_block, "attributes": attributes}
        self.entries.append(info)
        if is_dir:
            if length:
                self.read_entry(data_block, 0, path)
        else:
            records = []
            last = None
            remaining = ((length + BLOCK_SIZE - 1) // BLOCK_SIZE) * BLOCK_SIZE
            cur = data_block
            while remaining:
                off, fi = self.block_to_offset(cur)
                cur += 1
                remaining -= BLOCK_SIZE
                if last and last[1] == fi and last[0] + last[2] == off:
                    last = (last[0], last[1], last[2] + BLOCK_SIZE)
                    records[-1] = last
                else:
                    last = (off, fi, BLOCK_SIZE)
                    records.append(last)
            info["records"] = records
        if node_r:
            self.read_entry(block, node_r, parent_path)

    def extract(self, path, out_path):
        ent = next(e for e in self.entries if e["path"] == path and not e["dir"])
        os.makedirs(os.path.dirname(out_path), exist_ok=True)
        remaining = ent["size"]
        with open(out_path, "wb") as out:
            for off, fi, length in ent["records"]:
                chunk = self.read_at(off, fi, min(length, remaining))
                out.write(chunk)
                remaining -= len(chunk)
                if remaining <= 0:
                    break
        return ent["size"]


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("god_dir", type=Path)
    ap.add_argument("out_dir", type=Path, nargs="?")
    ap.add_argument("--list", action="store_true", help="print the container tree and exit")
    args = ap.parse_args()

    s = SVOD(args.god_dir)
    print(
        f"title={s.title_id:08X} content_type={s.content_type:08X} vol_type={s.volume_type} "
        f"layout={s.svod_layout} data_files={s.data_file_count} "
        f"start_block={s.start_data_block} num_data_blocks={s.num_data_blocks} "
        f"root_block={s.root_block} features=0x{s.features:02X}"
    )
    files = [e for e in s.entries if not e["dir"]]
    print(f"entries={len(s.entries)} files={len(files)} bytes={sum(e['size'] for e in files)}")

    if args.list or args.out_dir is None:
        for e in s.entries:
            print(f"  {'D' if e['dir'] else 'F'} {e['size']:>12} {e['path']}")
        return 0 if args.list else 2

    total = 0
    for i, e in enumerate(files, 1):
        dst = args.out_dir / e["path"]
        n = s.extract(e["path"], dst)
        total += n
        if i % 10 == 0 or i == len(files):
            print(f"  [{i}/{len(files)}] {n:>12} {e['path']}", flush=True)
    print(f"extracted {len(files)} files, {total} bytes -> {args.out_dir}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
