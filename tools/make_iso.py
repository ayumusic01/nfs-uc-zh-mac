#!/usr/bin/env python3
"""Pack an unpacked Xbox 360 game tree into an XSF disc image readable by ReXGlue.

The layout matches the XSF ISO that NFS: The Run used:
  sector 0   : XSF header
  sector 32  : MICROSOFT*XBOX*MEDIA descriptor + root sector/length
  sector 36+ : directory tables and 2048-byte aligned file data
"""
import argparse
import hashlib
import os
import struct
from pathlib import Path

SECTOR = 2048
DESCRIPTOR_SECTOR = 32
ROOT_SECTOR = 36
MAGIC = b"MICROSOFT*XBOX*MEDIA"
ENTRY = struct.Struct("<HHIIBB")


class Builder:
    def __init__(self, root: Path):
        self.root = root
        self.sectors = [bytearray(SECTOR) for _ in range(ROOT_SECTOR)]
        # XSF header in sector 0
        self.sectors[0][0:8] = b"XSF\x1a\x00\x04\x00\x00"
        # Descriptor in sector 32
        d = self.sectors[DESCRIPTOR_SECTOR]
        d[0:len(MAGIC)] = MAGIC
        self.files = []

    def alloc(self, data: bytes) -> int:
        sector = len(self.sectors)
        padded = data + b"\x00" * ((-len(data)) % SECTOR)
        for off in range(0, len(padded), SECTOR):
            self.sectors.append(bytearray(padded[off:off + SECTOR]))
        return sector

    def build_dir_table(self, items: list[tuple[str, int, int, bool]]) -> tuple[int, int]:
        """items: (name, sector, length, is_dir); returns (sector, byte_length)."""
        items = sorted(items, key=lambda x: x[0].lower())
        blob = bytearray()

        def emit(index: int, entry: tuple[str, int, int, bool]) -> int:
            pos = len(blob)
            name = entry[0].encode("latin-1")
            flags = 0x90 if entry[3] else 0x80
            blob.extend(ENTRY.pack(0, 0, entry[1], entry[2], flags, len(name)))
            blob.extend(name)
            while len(blob) % 4:
                blob.append(0)
            mid = pos // 4
            count = len(items)
            left = emit(index * 2 + 1, items[index * 2 + 1]) if index * 2 + 1 < count else 0
            right = emit(index * 2 + 2, items[index * 2 + 2]) if index * 2 + 2 < count else 0
            ENTRY.pack_into(blob, pos, left, right, entry[1], entry[2], flags, len(name))
            return mid

        if items:
            emit(0, items[0])
        # Sentinel for end of sector
        while len(blob) % SECTOR:
            blob.extend(b"\xff")
        blob.extend(b"\xff" * SECTOR)
        return self.alloc(bytes(blob)), len(blob)

    def walk(self, rel: Path) -> tuple[str, int, int, bool]:
        full = self.root / rel
        entries = []
        for child in sorted(full.iterdir()):
            if child.name.startswith(".") or child.name == "$SystemUpdate":
                continue
            child_rel = rel / child.name
            name = child.name
            if child.is_dir():
                _, child_sector, child_len, _ = self.walk(child_rel)
                entries.append((name, child_sector, child_len, True))
            else:
                data = child.read_bytes()
                sector = self.alloc(data)
                self.files.append((str(child_rel), sector, len(data), hashlib.sha256(data).hexdigest()))
                entries.append((name, sector, len(data), False))
        sector, length = self.build_dir_table(entries)
        return str(rel), sector, length, True

    def finish(self, out: Path) -> None:
        _, root_sector, root_length, _ = self.walk(Path("."))
        struct.pack_into("<II", self.sectors[DESCRIPTOR_SECTOR], 20, root_sector, root_length)
        out.parent.mkdir(parents=True, exist_ok=True)
        with out.open("wb") as f:
            for s in self.sectors:
                f.write(s)
        print(f"wrote {out} ({len(self.sectors) * SECTOR} bytes, {len(self.files)} files, root={root_sector})")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("source", type=Path)
    ap.add_argument("output", type=Path)
    args = ap.parse_args()
    Builder(args.source).finish(args.output)


if __name__ == "__main__":
    main()
