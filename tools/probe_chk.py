#!/usr/bin/env python3
"""Endfield VFS 容器探针。

只读。扫 .chk / .blc,给出魔数分布、熵、已知容器魔数命中位置,
用来判断高熵数据是压缩还是加密,以及模型资产到底在哪种块里。

用法:
    python tools/probe_chk.py "D:/Hypergryph Launcher/games/Endfield Game/Endfield_Data/StreamingAssets/VFS"
    python tools/probe_chk.py <VFS 目录> --deep 12
"""
from __future__ import annotations

import argparse
import collections
import math
import os
import sys

# 已知容器/压缩魔数。命中即说明该块里嵌了这种数据。
MAGICS = {
    b"UnityFS\x00": "Unity AssetBundle (UnityFS)",
    b"UnityWeb": "Unity AssetBundle (UnityWeb)",
    b"UnityRaw": "Unity AssetBundle (UnityRaw)",
    b"CAB-": "Unity SerializedFile",
    b"@UTF": "CRI ACB/AWB 表",
    b"CRID": "未知 CRID 头",
    b"AHX\x00": "CRI ADX",
    b"HCA\x00": "CRI HCA 音频",
    b"OggS": "Ogg",
    b"RIFF": "RIFF/WAV",
    b"\x89PNG": "PNG",
    b"DDS ": "DDS 纹理",
    b"KTX ": "KTX 纹理",
    b"\x28\xb5\x2f\xfd": "zstd 帧",
    b"\x04\x22\x4d\x18": "LZ4 帧",
    b"\x78\x9c": "zlib(低压缩)",
    b"\x78\xda": "zlib(高压缩)",
    b"\x5d\x00\x00": "lzma",
    b"PK\x03\x04": "zip",
    b"FSB5": "FMOD FSB5",
    b"\x00\x00\x00\x00\x00\x00\x00\x00": "全零",
}


def entropy(buf: bytes) -> float:
    if not buf:
        return 0.0
    counts = collections.Counter(buf)
    n = len(buf)
    return -sum((c / n) * math.log2(c / n) for c in counts.values())


def scan_magics(buf: bytes, limit: int = 6) -> list[tuple[int, str]]:
    hits: list[tuple[int, str]] = []
    for magic, name in MAGICS.items():
        start = 0
        found = 0
        while found < limit:
            idx = buf.find(magic, start)
            if idx < 0:
                break
            hits.append((idx, name))
            found += 1
            start = idx + 1
    hits.sort()
    return hits


def head_hex(path: str, n: int = 32) -> str:
    with open(path, "rb") as f:
        data = f.read(n)
    return " ".join(f"{b:02x}" for b in data)


def iter_files(root: str, ext: str):
    for dirpath, _dirnames, filenames in os.walk(root):
        for name in filenames:
            if name.lower().endswith(ext):
                yield os.path.join(dirpath, name)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("vfs")
    ap.add_argument("--deep", type=int, default=8, help="全文件深扫的样本数")
    ap.add_argument("--mid-bytes", type=int, default=4096, help="头尾各读多少字节")
    args = ap.parse_args()

    vfs = args.vfs
    if not os.path.isdir(vfs):
        print(f"目录不存在: {vfs}", file=sys.stderr)
        return 2

    chks = sorted(iter_files(vfs, ".chk"))
    blcs = sorted(iter_files(vfs, ".blc"))
    print(f"# chk={len(chks)} blc={len(blcs)}")
    print(f"# 总字节 chk={sum(os.path.getsize(p) for p in chks):,}")

    # 1) 头 4 字节分布
    hist: collections.Counter[bytes] = collections.Counter()
    sizes = {}
    for p in chks:
        with open(p, "rb") as f:
            head = f.read(8)
        hist[head[:4]] += 1
        sizes[p] = os.path.getsize(p)
    print("\n## 头 4 字节分布 (top 12)")
    for k, v in hist.most_common(12):
        ascii_ = "".join(chr(b) if 32 <= b < 127 else "." for b in k)
        hint = MAGICS.get(k, "")
        print(f"  {k.hex()}  '{ascii_}'  x{v:<5} {hint}")

    # 2) 头尾熵与魔数
    print(f"\n## 采样:头尾各 {args.mid_bytes}B 的熵与魔数")
    step = max(1, len(chks) // 24)
    for p in chks[::step][:24]:
        with open(p, "rb") as f:
            head = f.read(args.mid_bytes)
            size = sizes[p]
            tail = b""
            if size > args.mid_bytes * 2:
                f.seek(-args.mid_bytes, os.SEEK_END)
                tail = f.read()
        hits = scan_magics(head, 3)
        print(
            f"  {os.path.basename(p)} {size:>13,}B "
            f"H={entropy(head):.2f} T={entropy(tail):.2f} "
            f"{head_hex(p, 12)}  {[(h, n) for h, n in hits][:3]}"
        )

    # 3) 深扫
    if args.deep:
        print(f"\n## 深扫 {args.deep} 个文件(整个文件找魔数)")
        picks = [chks[i] for i in range(0, len(chks), max(1, len(chks) // args.deep))][: args.deep]
        for p in picks:
            with open(p, "rb") as f:
                data = f.read()
            hits = scan_magics(data, 4)
            kinds = collections.Counter(n for _o, n in hits)
            print(f"  {os.path.basename(p)} {len(data):>13,}B 熵={entropy(data):.2f} {dict(kinds)}")
            for off, name in hits[:8]:
                print(f"      @{off:#x} {name}")

    # 4) blc 头
    print("\n## .blc 头 32 字节")
    for p in blcs[:6]:
        size = os.path.getsize(p)
        with open(p, "rb") as f:
            n = int.from_bytes(f.read(4), "little")
        print(f"  {os.path.basename(p)} {size:>13,}B 头部 u32={n}  {head_hex(p, 32)}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
