"""终末地 VFS 内层 Bundle 解析。

外层 .blc/.chk 是 VFS 容器,容器里装的 .ab 是"定制 UnityFS":
头部签名/字段被 scramble,blocksInfo 与数据块被 VFSAES 加密,
数据块压缩用 LZ4Inv(自定义 token 位序 + 大端 match offset)。

算法来源: EIHRTeam/EndfieldStudio AnimeStudio/Crypto/VFSUtils.cs
          AnimeStudio/LZ4/LZ4{,Inv}.cs   (GameType.ArknightsEndfield 分支)

用法:
  python tools/bundle.py info    <container.ab>
  python tools/bundle.py unpack  <container.ab> --out DIR [--node CAB-xxx]
  python tools/bundle.py rebuild <container.ab> --out FILE   # 还原成标准 UnityFS
"""

from __future__ import annotations

import argparse
import io
import os
import struct
import sys
from dataclasses import dataclass, field

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from vfs_aes_const import IV, KEY, SBOX  # noqa: E402

XOR_KEY = 0xF19AB7752CDD0196

M32 = 0xFFFFFFFF
M64 = 0xFFFFFFFFFFFFFFFF


def rotr(v: int, n: int, bits: int) -> int:
    v &= (1 << bits) - 1
    return ((v >> n) | (v << (bits - n))) & ((1 << bits) - 1)


def rotl(v: int, n: int, bits: int) -> int:
    v &= (1 << bits) - 1
    return ((v << n) | (v >> (bits - n))) & ((1 << bits) - 1)


def bc8(a: int, b: int) -> int:
    return ((a & 0xFF) << 8) | (b & 0xFF)


def bc16(a: int, b: int) -> int:
    return ((a & 0xFFFF) << 16) | (b & 0xFFFF)


def bc32(a: int, b: int) -> int:
    return ((a & M32) << 32) | (b & M32)


# ---------------------------------------------------------------- VFSAES

RCON = bytes([0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80, 0x1B, 0x36, 0x6C,
              0xD8, 0xAB, 0x4D, 0x9A, 0x2F, 0x5E, 0xBC, 0x63, 0xC6, 0x97, 0x35,
              0x6A, 0xD4, 0xB3, 0x7D, 0xFA, 0xEF, 0xC5, 0x91, 0x39])


def _xtime(a: int) -> int:
    return ((a << 1) ^ 0x1B) & 0xFF if a & 0x80 else (a << 1) & 0xFF


def _mix_column(a: list[int]) -> None:
    t = a[0] ^ a[1] ^ a[2] ^ a[3]
    u = a[0]
    a[0] ^= t ^ _xtime(a[0] ^ a[1])
    a[1] ^= t ^ _xtime(a[1] ^ a[2])
    a[2] ^= t ^ _xtime(a[2] ^ a[3])
    a[3] ^= t ^ _xtime(a[3] ^ u)


def _expand_key() -> list[list[int]]:
    """返回 11 组轮密钥,每组 4 行 × 4 字节(m[c][r] = keyCols[4x+c][r])。"""
    cols = [list(KEY[i:i + 4]) for i in range(0, len(KEY), 4)]
    ri = 0
    while len(cols) < 44:
        word = list(cols[-1])
        if len(cols) % 4 == 0:
            word = word[1:] + word[:1]
            word = [SBOX[b] for b in word]
            word[0] ^= RCON[ri]
            ri += 1
        prev = cols[len(cols) - 4]
        cols.append([word[k] ^ prev[k] for k in range(4)])
    return [cols[x * 4:x * 4 + 4] for x in range(11)]


ROUND_KEYS = _expand_key()


def _encrypt_block(pt: bytes) -> bytes:
    s = [list(pt[i:i + 4]) for i in range(0, 16, 4)]
    k0 = ROUND_KEYS[0]
    for i in range(4):
        for j in range(4):
            s[i][j] ^= k0[i][j]

    for r in range(1, 10):
        s = [[SBOX[b] for b in row] for row in s]
        for col in (1, 2, 3):
            s[0][col], s[1][col], s[2][col], s[3][col] = (
                s[col][col], s[(col + 1) % 4][col],
                s[(col + 2) % 4][col], s[(col + 3) % 4][col])
        for row in s:
            _mix_column(row)
        kr = ROUND_KEYS[r]
        for i in range(4):
            for j in range(4):
                s[i][j] ^= kr[i][j]

    s = [[SBOX[b] for b in row] for row in s]
    for col in (1, 2, 3):
        s[0][col], s[1][col], s[2][col], s[3][col] = (
            s[col][col], s[(col + 1) % 4][col],
            s[(col + 2) % 4][col], s[(col + 3) % 4][col])
    kf = ROUND_KEYS[10]
    for i in range(4):
        for j in range(4):
            s[i][j] ^= kf[i][j]
    return bytes(b for row in s for b in row)


def _next_iv(block: bytes) -> bytes:
    out = bytearray(16)
    count = 0
    for i in range(16):
        shift_src = (XOR_KEY >> (count & 0x38)) & 0xFF
        count += 8
        tmp = (block[i] ^ (31 * i) ^ shift_src) & 0xFF
        tmp = ((tmp >> 5) | (8 * tmp)) & 0xFF
        out[i] = SBOX[tmp]
    return bytes(out)


def aes_decrypt(ct: bytes) -> bytes:
    """funky decrypt: keystream = AES-ENCRYPT(上一块 IV),IV 由 keystream 派生。"""
    prev = bytes(IV)
    out = bytearray()
    for pos in range(0, len(ct), 16):
        chunk = ct[pos:pos + 16]
        ks = _encrypt_block(prev)
        out += bytes(c ^ ks[i] for i, c in enumerate(chunk))
        prev = _next_iv(ks)
    return bytes(out)


# ------------------------------------------------- C 快速路径(ctypes)
# tools/native/lz4inv.c 编成 work/bin/lz4inv.dll。找不到 DLL 就退回纯 Python,
# 结果逐字节等价,只是慢 30-50 倍(全量扫描 27 万包时不可接受)。
import ctypes as _ct

_NATIVE = None


def _init_native() -> None:
    global _NATIVE
    dll = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                        '..', 'work', 'bin', 'lz4inv.dll'))
    try:
        lib = _ct.CDLL(dll)
    except OSError:
        return
    lib.pet_vfs_decrypt_block.argtypes = [_ct.c_void_p, _ct.c_int]
    lib.pet_vfs_decrypt_block.restype = None
    lib.pet_lz4_decompress.argtypes = [_ct.c_char_p, _ct.c_int, _ct.c_void_p,
                                       _ct.c_int, _ct.c_int]
    lib.pet_lz4_decompress.restype = _ct.c_int
    _NATIVE = lib


_init_native()


def _decrypt_block_inplace_py(buf: bytearray) -> None:
    """VFSUtils.DecryptBlock: <=256 字节整体解密,否则只取每块首部做稀疏置换。"""
    n = len(buf)
    if n <= 256:
        buf[:] = aes_decrypt(bytes(buf))
        return
    nb = n // 16
    step = 256 // nb if nb <= 256 else 1
    count = min(nb, 256)
    scratch = bytearray(256)
    for i in range(count):
        scratch[i * step:(i + 1) * step] = buf[i * 16:i * 16 + step]
    scratch[:] = aes_decrypt(bytes(scratch))
    for i in range(count):
        buf[i * 16:i * 16 + step] = scratch[i * step:(i + 1) * step]


def decrypt_block_inplace(buf: bytearray) -> None:
    """VFSUtils.DecryptBlock。有 C 快速路径就走 C。"""
    if _NATIVE is not None and buf:
        _NATIVE.pet_vfs_decrypt_block((_ct.c_ubyte * len(buf)).from_buffer(buf), len(buf))
        return
    _decrypt_block_inplace_py(buf)


# ------------------------------------------------------------------- LZ4

def _lz4_decompress_py(cmp: bytes, dec_size: int, inv: bool) -> bytes:
    dec = bytearray(dec_size)
    cmp_pos = 0
    dec_pos = 0
    n = len(cmp)
    dlen = dec_size

    while True:
        val = cmp[cmp_pos]
        cmp_pos += 1
        if inv:
            lit = val & 0x33
            enc = (val & 0xCC) >> 2
            enc_count = (enc & 0x03) | (enc >> 2)
            lit_count = (lit & 0x03) | (lit >> 2)
        else:
            enc_count = val & 0x0F
            lit_count = (val >> 4) & 0x0F

        if lit_count == 0x0F:
            while True:
                s = cmp[cmp_pos]
                cmp_pos += 1
                lit_count += s
                if s != 0xFF:
                    break

        dec[dec_pos:dec_pos + lit_count] = cmp[cmp_pos:cmp_pos + lit_count]
        cmp_pos += lit_count
        dec_pos += lit_count

        if cmp_pos >= n:
            break

        if inv:
            back = (cmp[cmp_pos] << 8) | cmp[cmp_pos + 1]
        else:
            back = cmp[cmp_pos] | (cmp[cmp_pos + 1] << 8)
        cmp_pos += 2

        if enc_count == 0x0F:
            while True:
                s = cmp[cmp_pos]
                cmp_pos += 1
                enc_count += s
                if s != 0xFF:
                    break
        enc_count += 4

        enc_pos = dec_pos - back
        if enc_count <= back:
            dec[dec_pos:dec_pos + enc_count] = dec[enc_pos:enc_pos + enc_count]
            dec_pos += enc_count
        else:
            for _ in range(enc_count):
                dec[dec_pos] = dec[enc_pos]
                dec_pos += 1
                enc_pos += 1

        if not (cmp_pos < n and dec_pos < dlen):
            break

    return bytes(dec[:dec_pos])


def lz4_decompress(cmp: bytes, dec_size: int, inv: bool) -> bytes:
    """inv=True 用 LZ4Inv(token 位交错 + 大端 offset),否则标准 LZ4。"""
    if _NATIVE is not None and dec_size > 0:
        out = _ct.create_string_buffer(dec_size)
        r = _NATIVE.pet_lz4_decompress(cmp, len(cmp), out, dec_size, 1 if inv else 0)
        if r < 0:
            raise ValueError(f'lz4 越界或数据无效: dec_size={dec_size} inv={inv}')
        return out.raw[:r]
    return _lz4_decompress_py(cmp, dec_size, inv)


# ---------------------------------------------------------------- header

FLAG_BLOCKS_AND_DIR_COMBINED = 0x40
FLAG_BLOCKS_INFO_AT_END = 0x80
FLAG_BLOCK_INFO_NEED_PADDING_AT_START = 0x200


@dataclass
class Header:
    version: int = 6
    unity_version: str = "5.x.x"
    unity_revision: str = "2021.3.3f5"
    compressed_blocks_info_size: int = 0
    uncompressed_blocks_info_size: int = 0
    size: int = 0
    flags: int = 0
    enc_flags: int = 0


@dataclass
class Block:
    flags: int
    uncompressed_size: int
    compressed_size: int
    extra: int = 0


@dataclass
class Node:
    path: str
    flags: int
    offset: int
    size: int


def check_signature(data: bytes) -> bool:
    a, b = struct.unpack_from('>II', data, 0)
    v = a ^ 0x4A92F0CD
    c1 = (4 * v) & 0xFFFF0000
    c2 = rotr(v, 14, 32)
    return b == (c1 ^ c2 ^ 0xD8B1E637)


def parse_header(data: bytes, pos: int = 8) -> tuple[Header, int]:
    (cb2, f2, enc, s2, f1, ub1, _unk, ub2, s1, cb1, _z) = struct.unpack_from(
        '>HIII I H I H I H B'.replace(' ', ''), data, pos)
    h = Header()
    h.compressed_blocks_info_size = rotr(bc16(cb1 ^ cb2 ^ 0xA121, cb2), 18, 32) ^ 0xF74324EE
    h.uncompressed_blocks_info_size = rotr(bc16(ub1 ^ ub2 ^ 0xA121, ub2), 18, 32) ^ 0xF74324EE
    h.size = rotr(bc32(s1 ^ s2 ^ 0xDAD76848, s2), 18, 64) ^ 0xA4F1A11747816520
    h.enc_flags = enc ^ f2
    h.flags = f1 ^ f2 ^ 0xA7F49310
    return h, pos + 33


def parse_blocks_info(buf: bytes) -> tuple[list[Block], list[Node]]:
    o = 0

    def u32() -> int:
        nonlocal o
        v = struct.unpack_from('>I', buf, o)[0]
        o += 4
        return v

    def u16() -> int:
        nonlocal o
        v = struct.unpack_from('>H', buf, o)[0]
        o += 2
        return v

    # 计数域: 存储值与 EndfieldStudio 差一次字节序,等价于把掩码常量按字节序翻转
    enc_count = u32() ^ 0x23F77B8A        # bs4(0x8A7BF723)
    low, high = enc_count & 0xFFFF, enc_count >> 16
    blocks_count = rotr(bc16(low ^ high, low), 18, 32) ^ 0x91CE0A4F

    blocks = []
    for _ in range(blocks_count):
        a, b, c = u16(), u16(), u16()
        enc_flags = u16() ^ 0x9CD6
        d = u16()
        a0, a1 = enc_flags & 0xFF, enc_flags >> 8
        flags = bc8(a0 ^ a1, a0)               # BitConcat(byte,byte) 是 16 位
        flags = (c ^ rotl(flags, 14, 16) ^ 0x523F) & 0xFFFF
        usize = rotr(bc16(a ^ c ^ 0xA121, c), 18, 32) ^ 0xF74324EE
        csize = rotr(bc16(b ^ d ^ 0xA121, d), 18, 32) ^ 0xF74324EE
        extra = u32() if flags & 0x80 else 0
        blocks.append(Block(flags, usize, csize, extra))

    enc_count = u32() ^ 0x6B0AE55D        # bs4(0x5DE50A6B)
    low, high = enc_count & 0xFFFF, enc_count >> 16
    nodes_count = rotr(bc16(low ^ high, low), 18, 32) ^ 0xE4C1D9F2

    nodes = []
    for _ in range(nodes_count):
        a = u32() ^ 0x8E06A9F8
        b = u32()
        c = u32()
        d = u32()
        raw = bytearray()
        while o < len(buf) and len(raw) < 64:
            bt = buf[o]
            o += 1
            if bt == 0:
                break
            raw.append(bt)
        name = bytes(bt ^ ((j ^ 0x97) & 0xFF) for j, bt in enumerate(raw)).decode('ascii')
        e = u32()
        a0, a1 = a & 0xFFFF, a >> 16
        flags = bc16(a1 ^ a0, a0)
        flags = rotr(flags, 18, 32) ^ 0xF13927C4 ^ b
        offset = rotl(bc32(d ^ c ^ 0xDAD76848, c), 14, 64) ^ 0xA4F1A11747816520
        size = rotl(bc32(b ^ e ^ 0xDAD76848, e), 14, 64) ^ 0xA4F1A11747816520
        nodes.append(Node(name, flags & 0xFFFF, offset, size))

    return blocks, nodes


# ---------------------------------------------------------------- bundle

@dataclass
class Bundle:
    header: Header
    blocks: list[Block]
    nodes: list[Node]
    data: bytes = b""

    def find(self, name: str) -> Node | None:
        for n in self.nodes:
            if n.path == name or n.path.endswith(name):
                return n
        return None

    def node_bytes(self, node: Node) -> bytes:
        return self.data[node.offset:node.offset + node.size]


def load(path: str) -> Bundle:
    return load_bytes(open(path, 'rb').read())


def load_bytes(raw: bytes) -> Bundle:
    if not check_signature(raw):
        raise ValueError('not a VFS bundle (signature mismatch)')
    h, pos = parse_header(raw)
    if h.flags & FLAG_BLOCKS_INFO_AT_END:
        info_off = h.size - h.compressed_blocks_info_size
    else:
        info_off = 48 if h.enc_flags >= 7 else 40

    if h.compressed_blocks_info_size > 64 << 20 or h.uncompressed_blocks_info_size > 64 << 20:
        raise ValueError(f'blocksInfo size insane: {h.compressed_blocks_info_size}/{h.uncompressed_blocks_info_size}')

    info = bytearray(raw[info_off:info_off + h.compressed_blocks_info_size])
    if len(info) != h.compressed_blocks_info_size:
        raise ValueError('truncated blocksInfo')
    if h.flags & 0x3F:
        decrypt_block_inplace(info)
        info = bytearray(lz4_decompress(bytes(info), h.uncompressed_blocks_info_size, inv=False))

    blocks, nodes = parse_blocks_info(bytes(info))

    data_off = 48 if h.enc_flags >= 7 else 40
    if not h.flags & FLAG_BLOCKS_INFO_AT_END:
        pad = h.compressed_blocks_info_size
        if h.flags & FLAG_BLOCK_INFO_NEED_PADDING_AT_START:
            pad = (pad + 15) & 0xFFFFFFF0
        data_off += pad

    out = bytearray()
    p = data_off
    for blk in blocks:
        if blk.flags & 0x80:                       # 受保护块:零填充,跨过密文
            out += bytes(blk.uncompressed_size)
            p += blk.compressed_size
            continue
        if blk.flags == 0:
            out += raw[p:p + blk.uncompressed_size]
            p += blk.compressed_size
        elif blk.flags == 5:
            cbuf = bytearray(raw[p:p + blk.compressed_size])
            p += blk.compressed_size
            decrypt_block_inplace(cbuf)
            out += lz4_decompress(bytes(cbuf), blk.uncompressed_size, inv=True)
        else:
            raise ValueError(f'unsupported block compression {blk.flags}')

    for n in nodes:
        if n.offset + n.size > len(out):
            raise ValueError(f'node {n.path} out of range: {n.offset}+{n.size} > {len(out)}')
    return Bundle(h, blocks, nodes, bytes(out))


# --------------------------------------------------- standard UnityFS out

def _align_string(s: str) -> bytes:
    b = s.encode('utf-8') + b'\0'
    return b + b'\0' * ((4 - len(b) % 4) % 4)


def build_unityfs(b: Bundle) -> bytes:
    """把解出的数据重封装成标准 UnityFS(未压缩块),给 UnityPy 吃。"""
    nodes = sorted(b.nodes, key=lambda n: n.offset)
    payload = b.data
    hdr_flags = FLAG_BLOCKS_AND_DIR_COMBINED

    bi = bytearray(16)
    bi += struct.pack('>I', 1)
    bi += struct.pack('>IIH', len(payload), len(payload), 0)
    bi += struct.pack('>I', len(nodes))
    for n in nodes:
        nflags = 0 if n.path.endswith(('.resS', '.resource')) else 4
        bi += struct.pack('>qqI', n.offset, n.size, nflags)
        bi += n.path.encode('utf-8') + b'\0'
    head = bytearray()
    head += b'UnityFS\0'
    head += struct.pack('>I', b.header.version)
    head += b.header.unity_version.encode() + b'\0'
    head += b.header.unity_revision.encode() + b'\0'
    size_pos = len(head)
    head += struct.pack('>q', 0)
    head += struct.pack('>III', len(bi), len(bi), hdr_flags)
    total = len(head) + len(bi) + len(payload)
    struct.pack_into('>q', head, size_pos, total)
    return bytes(head) + bytes(bi) + payload


# ------------------------------------------------------------------- CLI

def _fmt(b: Bundle) -> str:
    h = b.header
    lines = [
        f'header  version={h.version} unity={h.unity_version}/{h.unity_revision} '
        f'flags=0x{h.flags:X} encFlags={h.enc_flags} size={h.size}',
        f'        blocksInfo {h.compressed_blocks_info_size}B -> {h.uncompressed_blocks_info_size}B',
        f'blocks  {len(b.blocks)}',
    ]
    for i, blk in enumerate(b.blocks):
        lines.append(f'  [{i}] flags=0x{blk.flags:X} csize={blk.compressed_size} usize={blk.uncompressed_size}'
                     + (f' extra=0x{blk.extra:X}' if blk.extra else ''))
    lines.append(f'nodes   {len(b.nodes)}   data={len(b.data)}B')
    for n in b.nodes:
        lines.append(f'  "{n.path}" flags={n.flags} offset={n.offset} size={n.size}')
    return '\n'.join(lines)


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser(description='终末地内层 Bundle(VFS 容器)解析')
    sub = ap.add_subparsers(dest='cmd', required=True)
    for name in ('info', 'unpack', 'rebuild'):
        p = sub.add_parser(name)
        p.add_argument('file')
        p.add_argument('--out')
        p.add_argument('--node')
    a = ap.parse_args(argv)

    b = load(a.file)
    if a.cmd == 'info':
        print(_fmt(b))
        return 0
    if a.cmd == 'rebuild':
        out = a.out or (os.path.splitext(a.file)[0] + '.unityfs')
        blob = build_unityfs(b)
        open(out, 'wb').write(blob)
        print(f'{out}  {len(blob):,}B')
        return 0
    out_dir = a.out or 'work/unpacked'
    os.makedirs(out_dir, exist_ok=True)
    for n in b.nodes:
        if a.node and a.node not in n.path:
            continue
        dst = os.path.join(out_dir, n.path)
        os.makedirs(os.path.dirname(dst) or out_dir, exist_ok=True)
        open(dst, 'wb').write(b.node_bytes(n))
        print(f'{n.path}  {n.size:,}B')
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
