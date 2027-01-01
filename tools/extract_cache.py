#!/usr/bin/env python3
"""Rebuild the Xbox 360 HD-caching cache:\\ tree from NFS/ZDIR.BIN + *.BIN.

NFS Undercover (Xbox 360) stores its installable HD cache payload split across
21 numbered archives listed in NFS/NAMES.HOO. NFS/ZDIR.BIN is a 24-byte-entry
index keyed by the EA/NFS hash of the uppercase relative path:

    u32 name_hash, i32 archive_id, u32 local_offset_blocks,
    u32 total_offset, i32 size, u32 checksum

File payload starts at local_offset_blocks << 11 inside the archive.

The human-readable path list is supplied by FileNames.list (from
Ekey/NFS.BIN.Tool), hashed with the same algorithm:

    h = 0xFFFFFFFF; for byte in uppercase_path: h = (33 * h + byte) & 0xFFFFFFFF
"""

import argparse
import os
import struct
import sys
from pathlib import Path

SCRIPT_DIR = Path(__file__).resolve().parent
DEFAULT_NAMES = SCRIPT_DIR / "nfsbin" / "FileNames.list"
RECORD_SIZE = 24
BLOCK_SHIFT = 11


def nfs_hash(path: str) -> int:
    h = 0xFFFFFFFF
    for b in path.encode("latin-1"):
        h = (33 * h + b) & 0xFFFFFFFF
    return h


def load_name_map(path: Path) -> dict[int, str]:
    result: dict[int, str] = {}
    with path.open("r", encoding="latin-1") as f:
        for line in f:
            name = line.rstrip("\r\n")
            if not name or not all(ord(c) < 128 for c in name):
                continue
            result.setdefault(nfs_hash(name.upper()), name)
    # FileNames.list omits the generated HD-cache perm-track bundle; ZDIR.BIN
    # stores it in 20PERMTR.BIN under this hash. It must NOT be substituted with
    # TRACKS\L8R_MW2.BUN: the title validates the BUN chunk chain and crashes on
    # a truncated/mismatched file.
    result.setdefault(nfs_hash("PermTracks\\L8R_MW2.bun"), "PermTracks\\L8R_MW2.bun")
    return result


def load_archives(nfs_dir: Path) -> list[Path]:
    names_hoo = nfs_dir / "NAMES.HOO"
    archives = []
    for line in names_hoo.read_text(encoding="latin-1").splitlines():
        name = line.strip()
        if name.startswith("Outfile: "):
            name = name[len("Outfile: "):]
        if name:
            archives.append(nfs_dir / name)
    return archives


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--game-root", type=Path, required=True)
    ap.add_argument("--out", type=Path, required=True)
    ap.add_argument("--names", type=Path, default=DEFAULT_NAMES)
    ap.add_argument("--unknown", action="store_true", help="also emit __Unknown/<hash> entries")
    args = ap.parse_args()

    nfs_dir = args.game_root / "NFS"
    archives = load_archives(nfs_dir)
    name_map = load_name_map(args.names)
    zdir = (nfs_dir / "ZDIR.BIN").read_bytes()
    count = len(zdir) // RECORD_SIZE

    out = args.out
    out.mkdir(parents=True, exist_ok=True)
    archive_sizes = [p.stat().st_size for p in archives]

    written = 0
    unknown = 0
    skipped = 0
    total_bytes = 0
    bad = 0

    for i in range(count):
        name_hash, archive_id, local_blocks, total_off, size, checksum = struct.unpack_from(
            "<IiIIiI", zdir, i * RECORD_SIZE
        )
        offset = local_blocks << BLOCK_SHIFT
        if size <= 0:
            skipped += 1
            continue
        if archive_id < 0 or archive_id >= len(archives):
            bad += 1
            continue
        if offset + size > archive_sizes[archive_id]:
            bad += 1
            print(f"BAD entry #{i}: archive={archive_id} off={offset} size={size}", file=sys.stderr)
            continue
        name = name_map.get(name_hash)
        if name is None:
            unknown += 1
            if not args.unknown:
                continue
            name = f"__Unknown/{name_hash:08X}"
        rel = name.replace("\\", "/")
        dst = out / rel
        dst.parent.mkdir(parents=True, exist_ok=True)
        with archives[archive_id].open("rb") as src, dst.open("wb") as df:
            src.seek(offset)
            remaining = size
            while remaining > 0:
                chunk = src.read(min(1 << 20, remaining))
                if not chunk:
                    break
                df.write(chunk)
                remaining -= len(chunk)
        written += 1
        total_bytes += size

    print(
        f"ZDIR entries={count} written={written} unknown={unknown} "
        f"skipped={skipped} bad={bad} bytes={total_bytes} ({total_bytes / (1024**3):.2f} GiB)"
    )
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
