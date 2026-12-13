#!/usr/bin/env python3
"""终末地 VFS 外层: .blc 索引解密与 .chk 文件抽取。只读,不改游戏目录。

算法(逆向来源见 docs/recon.md):
  key      = base64("6VsxesT4KFadI6hr8nHctT6Eb6dckk1nHbqOOPTKUuE=")
             逐字节减去 "Assets/Beyond/DynamicAssets/" 循环
  .blc     = [u32 protocol=3][u64 seed] + ChaCha20(key, nonce=前12字节, counter=1)
             载荷末尾 4 字节是前段内容的 CRC32
  文件记录 = .chk 区间; encrypted 时 nonce=[u32 3][u64 ivSeed], counter=1

用法:
  python tools/vfs.py index
  python tools/vfs.py list  --grep <正则>
  python tools/vfs.py extract --path "Data/Bundles/..." --out DIR
  python tools/vfs.py selftest
"""

from __future__ import annotations

import argparse
import base64
import hashlib
import json
import os
import re
import struct
import sys
import zlib
from dataclasses import dataclass, field, asdict

import numpy as np

DEFAULT_VFS = (r"D:/Hypergryph Launcher/games/Endfield Game"
               r"/Endfield_Data/StreamingAssets/VFS")

KEY_B64 = "Ks6k3zhrV5gCnBfZVqAgLqzl3BC/08Dagi4BZzU9xUY="   # 减之前的密文
UNLOCK = b"Assets/Beyond/DynamicAssets/"
KEY_EXPECTED = "E95B317AC4F828569D23A86BF271DCB53E846FA75C924D671DBA8E38F4CA52E1"

SIGMA = np.array([0x61707865, 0x3320646E, 0x79622D32, 0x6B206574], dtype=np.uint32)
CHACHA_CHUNK_BLOCKS = 4096  # 每批生成的 64B 块数,控制内存


# ---------------------------------------------------------------- ChaCha20

def _rotl(x: np.ndarray, n: int) -> np.ndarray:
    return ((x << np.uint32(n)) | (x >> np.uint32(32 - n))).astype(np.uint32)


def _quarter_round(x: np.ndarray, a: int, b: int, c: int, d: int) -> None:
    x[:, a] += x[:, b]; x[:, d] = _rotl(x[:, d] ^ x[:, a], 16)
    x[:, c] += x[:, d]; x[:, b] = _rotl(x[:, b] ^ x[:, c], 12)
    x[:, a] += x[:, b]; x[:, d] = _rotl(x[:, d] ^ x[:, a], 8)
    x[:, c] += x[:, d]; x[:, b] = _rotl(x[:, b] ^ x[:, c], 7)


def chacha20_keystream(key: bytes, nonce: bytes, counter: int, nbytes: int) -> bytes:
    """RFC 7539 布局: state[12]=counter, state[13:16]=12 字节 nonce。"""
    assert len(key) == 32 and len(nonce) == 12, (len(key), len(nonce))
    nblocks = (nbytes + 63) // 64
    k = np.frombuffer(key, dtype="<u4")
    n = np.frombuffer(nonce, dtype="<u4")

    out = np.empty((nblocks, 16), dtype=np.uint32)
    for start in range(0, nblocks, CHACHA_CHUNK_BLOCKS):
        stop = min(start + CHACHA_CHUNK_BLOCKS, nblocks)
        cnt = len(range(start, stop))
        st = np.empty((cnt, 16), dtype=np.uint32)
        st[:, 0:4] = SIGMA
        st[:, 4:12] = k
        st[:, 12] = (np.arange(start, stop, dtype=np.uint64) + counter).astype(np.uint32)
        st[:, 13:16] = n

        x = st.copy()
        for _ in range(10):
            _quarter_round(x, 0, 4, 8, 12)
            _quarter_round(x, 1, 5, 9, 13)
            _quarter_round(x, 2, 6, 10, 14)
            _quarter_round(x, 3, 7, 11, 15)
            _quarter_round(x, 0, 5, 10, 15)
            _quarter_round(x, 1, 6, 11, 12)
            _quarter_round(x, 2, 7, 8, 13)
            _quarter_round(x, 3, 4, 9, 14)
        out[start:stop] = x + st
    return out.tobytes()[:nbytes]


def chacha20_xor(key: bytes, nonce: bytes, counter: int, data: bytes) -> bytes:
    ks = chacha20_keystream(key, nonce, counter, len(data))
    return (np.frombuffer(data, dtype=np.uint8) ^ np.frombuffer(ks, dtype=np.uint8)).tobytes()


def derive_key() -> bytes:
    raw = base64.b64decode(KEY_B64)
    key = bytes((b - UNLOCK[i % len(UNLOCK)]) & 0xFF for i, b in enumerate(raw))
    if key.hex().upper() != KEY_EXPECTED:
        raise AssertionError(f"key derivation drifted: {key.hex().upper()}")
    return key


KEY = derive_key()


# ---------------------------------------------------------------- 索引解析

BLOCK_TYPES = {0: "C", 1: "Bundle", 2: "Streaming", 3: "Terrain", 4: "JsonData",
               5: "InitBundle", 6: "BundleManifest"}


@dataclass
class FileRec:
    name: str
    name_hash: int
    chunk_md5: str
    data_md5: str
    offset: int
    length: int
    block_type: int
    encrypted: bool
    iv_seed: int
    tag: int


@dataclass
class Chunk:
    md5_name: str
    content_md5: str
    length: int
    block_type: int
    main_tag: int
    files: list[FileRec] = field(default_factory=list)


@dataclass
class Index:
    blc: str
    group: str
    code_version: int
    version: int
    declared_files: int
    chunks: list[Chunk] = field(default_factory=list)


class Cursor:
    __slots__ = ("buf", "p")

    def __init__(self, buf: bytes):
        self.buf, self.p = buf, 0

    def u8(self) -> int:
        v = self.buf[self.p]; self.p += 1; return v

    def u16(self) -> int:
        v = struct.unpack_from("<H", self.buf, self.p)[0]; self.p += 2; return v

    def i32(self) -> int:
        v = struct.unpack_from("<i", self.buf, self.p)[0]; self.p += 4; return v

    def i64(self) -> int:
        v = struct.unpack_from("<q", self.buf, self.p)[0]; self.p += 8; return v

    def u128(self) -> str:
        v = self.buf[self.p:self.p + 16]; self.p += 16; return v.hex().upper()

    def raw(self, n: int) -> str:
        v = self.buf[self.p:self.p + n]; self.p += n
        return v.decode("utf-8", "replace")


def _read_tag(c: Cursor, code_version: int) -> int:
    if code_version <= 3:
        return 0
    if code_version >= 5:
        return 1 if c.i64() == 1 else 0
    return c.i32()


def decrypt_index(blob: bytes) -> bytes:
    assert len(blob) >= 16, "blc too short"
    nonce = blob[:12]
    body = chacha20_xor(KEY, nonce, 1, blob[12:])
    want = struct.unpack_from("<I", body, len(body) - 4)[0]
    got = zlib.crc32(body[:-4]) & 0xFFFFFFFF
    if want != got:
        raise ValueError(f"CRC mismatch: stored 0x{want:08X} computed 0x{got:08X}")
    return body


def parse_index(blc_path: str) -> Index:
    with open(blc_path, "rb") as f:
        blob = f.read()
    body = decrypt_index(blob)
    c = Cursor(body)

    raw_version = c.i32()
    if raw_version < 11:
        code_version, version = raw_version, c.i32()
    else:
        code_version, version = 3, raw_version

    group = c.raw(c.u16())
    c.i64()                              # groupCfgHashName
    declared = c.i32()
    c.i64()                              # groupChunksLength
    c.u8()                               # 顶层 blockType
    chunk_count = c.i32()

    idx = Index(os.path.basename(blc_path), group, code_version, version, declared)
    for _ in range(chunk_count):
        md5_name = c.u128()
        content_md5 = c.u128()
        chunk_len = c.i64()
        chunk_bt = c.u8()
        main_tag = _read_tag(c, code_version)
        file_count = c.i32()
        chunk = Chunk(md5_name, content_md5, chunk_len, chunk_bt, main_tag)
        for _ in range(file_count):
            name = c.raw(c.u16())
            name_hash = c.i64()
            chunk_md5 = c.u128()
            data_md5 = c.u128()
            offset = c.i64()
            length = c.i64()
            bt = c.u8()
            encrypted = c.u8() != 0
            iv_seed = c.i64() if encrypted else 0
            tag = _read_tag(c, code_version)
            chunk.files.append(FileRec(name, name_hash, chunk_md5, data_md5,
                                       offset, length, bt, encrypted, iv_seed, tag))
        idx.chunks.append(chunk)
    return idx


def load_all(vfs: str) -> list[Index]:
    out = []
    for root, _, names in os.walk(vfs):
        for n in names:
            if n.lower().endswith(".blc"):
                try:
                    out.append(parse_index(os.path.join(root, n)))
                except Exception as exc:      # noqa: BLE001 - 逐文件报告,不中断
                    print(f"! {n}: {exc}", file=sys.stderr)
    return out


# ---------------------------------------------------------------- 文件抽取

def read_file_record(vfs: str, blc_path: str, chunk: Chunk, rec: FileRec) -> bytes:
    chk = os.path.join(os.path.dirname(blc_path), chunk.md5_name + ".chk")
    with open(chk, "rb") as f:
        f.seek(rec.offset)
        data = f.read(rec.length)
    if len(data) != rec.length:
        raise ValueError(f"short read {len(data)}/{rec.length} in {chk}")
    if rec.encrypted:
        nonce = struct.pack("<I", 3) + struct.pack("<Q", rec.iv_seed & 0xFFFFFFFFFFFFFFFF)
        data = chacha20_xor(KEY, nonce, 1, data)
    md5 = hashlib.md5(data).hexdigest().upper()
    if md5 != rec.data_md5:
        raise ValueError(f"md5 mismatch {md5} != {rec.data_md5} for {rec.name}")
    return data


def iter_records(vfs: str):
    for root, _, names in os.walk(vfs):
        for n in names:
            if not n.lower().endswith(".blc"):
                continue
            p = os.path.join(root, n)
            try:
                idx = parse_index(p)
            except Exception:                 # noqa: BLE001
                continue
            for ch in idx.chunks:
                for rec in ch.files:
                    yield idx, ch, rec, p


# ---------------------------------------------------------------- 子命令

def cmd_index(args) -> int:
    groups = {}
    total_files = total_bytes = 0
    rows = []
    for idx in load_all(args.vfs):
        nfiles = sum(len(c.files) for c in idx.chunks)
        groups[idx.group] = groups.get(idx.group, 0) + nfiles
        total_files += nfiles
        for ch in idx.chunks:
            for rec in ch.files:
                total_bytes += rec.length
                rows.append({"blc": idx.blc, "group": idx.group, "chunk": ch.md5_name,
                             "path": rec.name, "size": rec.length, "enc": rec.encrypted,
                             "bt": rec.block_type})
        print(f"{idx.blc:<18} {idx.group:<16} cv={idx.code_version} v={idx.version} "
              f"chunks={len(idx.chunks)} files={nfiles}")
    print(f"\n合计 {total_files:,} 文件 / {total_bytes:,} 字节")
    for g, n in sorted(groups.items(), key=lambda kv: -kv[1]):
        print(f"  {g:<18} {n:>9,}")
    if args.json:
        with open(args.json, "w", encoding="utf-8") as f:
            json.dump(rows, f, ensure_ascii=False)
        print(f"清单写入 {args.json}")
    return 0


def cmd_list(args) -> int:
    pat = re.compile(args.grep, re.I) if args.grep else None
    hits = 0
    for _idx, ch, rec, blc in iter_records(args.vfs):
        if pat and not pat.search(rec.name):
            continue
        hits += 1
        if hits <= args.limit:
            print(f"{rec.name}\n    {rec.length:>12,}B  enc={int(rec.encrypted)}  "
                  f"{os.path.basename(blc)}/{ch.md5_name}")
    print(f"\n命中 {hits:,}" + (f"(只显示前 {args.limit} 条)" if hits > args.limit else ""))
    return 0


def cmd_extract(args) -> int:
    want = args.path
    for _idx, ch, rec, blc in iter_records(args.vfs):
        if rec.name != want:
            continue
        data = read_file_record(args.vfs, blc, ch, rec)
        dst = os.path.join(args.out, want.replace("\\", "/").replace(":", "_"))
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        with open(dst, "wb") as f:
            f.write(data)
        print(f"{want}\n  {len(data):,}B -> {dst}\n  头 16B: {data[:16].hex(' ')}")
        return 0
    print(f"未找到 {want}", file=sys.stderr)
    return 1

def cmd_dump(args) -> int:
    """按组或路径前缀批量落地,保持虚拟路径为目录结构。"""
    groups = set(args.group.split(",")) if args.group else None
    done = skipped = failed = 0
    nbytes = 0
    for idx, ch, rec, blc in iter_records(args.vfs):
        if groups and idx.group not in groups:
            continue
        if args.prefix and not rec.name.startswith(args.prefix):
            continue
        dst = os.path.join(args.out, rec.name)
        if os.path.exists(dst) and os.path.getsize(dst) == rec.length:
            skipped += 1
            continue
        try:
            data = read_file_record(args.vfs, blc, ch, rec)
        except Exception as exc:              # noqa: BLE001
            print(f"! {rec.name}: {exc}", file=sys.stderr)
            failed += 1
            continue
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        with open(dst, "wb") as f:
            f.write(data)
        done += 1
        nbytes += len(data)
        if done % 500 == 0:
            print(f"  {done:,} 文件 / {nbytes/1e6:.1f} MB", flush=True)
    print(f"落地 {done:,} 个 ({nbytes/1e6:.1f} MB),跳过 {skipped:,},失败 {failed:,}")
    return 0 if failed == 0 else 1


def cmd_selftest(args) -> int:
    """对照 PyCryptodome 校验 ChaCha20 实现,再走一遍索引 CRC。"""
    from Crypto.Cipher import ChaCha20
    key = derive_key()
    nonce = bytes(range(12))
    ref = ChaCha20.new(key=key, nonce=nonce)
    ref.seek(64)                                  # counter=1
    expect = ref.encrypt(bytes(256))
    got = chacha20_keystream(key, nonce, 1, 256)
    assert got == expect, "ChaCha20 keystream mismatch vs PyCryptodome"
    print(f"ChaCha20 OK (key={key.hex().upper()})")
    ok = bad = 0
    for idx in load_all(args.vfs):
        ok += 1
    for root, _, names in os.walk(args.vfs):
        for n in names:
            if n.lower().endswith(".blc"):
                try:
                    parse_index(os.path.join(root, n))
                    bad += 0
                except Exception:             # noqa: BLE001
                    bad += 1
    print(f"索引 {ok} 个通过, {bad} 个失败")
    return 0 if bad == 0 else 1


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--vfs", default=DEFAULT_VFS)
    sub = ap.add_subparsers(dest="cmd", required=True)

    p = sub.add_parser("index", help="解密全部 .blc 并列出组/文件数")
    p.add_argument("--json", help="把完整文件清单写成 JSON")

    p = sub.add_parser("list", help="按正则筛虚拟路径")
    p.add_argument("--grep")
    p.add_argument("--limit", type=int, default=40)

    p = sub.add_parser("extract", help="按虚拟路径抽出一个文件")
    p.add_argument("--path", required=True)
    p.add_argument("--out", default="work/raw")

    p = sub.add_parser("dump", help="按组批量落地文件")
    p.add_argument("--group", help="组名,逗号分隔;省略为全部")
    p.add_argument("--prefix", help="虚拟路径前缀")
    p.add_argument("--out", default="work/raw")

    sub.add_parser("selftest", help="校验 ChaCha20 与全部索引 CRC")

    args = ap.parse_args()
    return {"index": cmd_index, "list": cmd_list, "extract": cmd_extract,
            "dump": cmd_dump, "selftest": cmd_selftest}[args.cmd](args)


if __name__ == "__main__":
    raise SystemExit(main())
