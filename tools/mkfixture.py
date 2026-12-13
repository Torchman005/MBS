"""生成 .petpack v1 测试夹具(2 骨、1 网格、1 clip、1 贴图)。

格式见 docs/plan.md 第 2 节。夹具只用来验证运行时加载/采样/蒙皮,
和游戏资产无关;真实资产由 tools/petpack.py 从 UnityPy 产物写同样的块。

用法: python tools/mkfixture.py [out.petpack]
"""
import struct
import sys

TAG = lambda s: s.encode('ascii')


def pad4(b: bytes) -> bytes:
    return b + b'\0' * ((4 - len(b) % 4) % 4)


def chunk(tag: str, payload: bytes) -> bytes:
    return TAG(tag) + struct.pack('<I', len(payload)) + pad4(payload)


def build() -> bytes:
    # ---- 网格: 一块 1x2 的竖条,上半绑 root,下半绑 spine
    pos = [(0.0, 0.0, 0.0), (1.0, 0.0, 0.0), (0.0, 2.0, 0.0), (1.0, 2.0, 0.0)]
    nrm = [(0.0, 0.0, 1.0)] * 4
    uv = [(0.0, 1.0), (1.0, 1.0), (0.0, 0.0), (1.0, 0.0)]
    joints = [(0, 0, 0, 0), (0, 0, 0, 0), (1, 0, 0, 0), (1, 0, 0, 0)]
    weights = [(1.0, 0.0, 0.0, 0.0), (1.0, 0.0, 0.0, 0.0),
               (1.0, 0.0, 0.0, 0.0), (1.0, 0.0, 0.0, 0.0)]
    idx = [0, 1, 2, 2, 1, 3]

    m = bytearray()
    m += struct.pack('<IIIII', len(pos), len(idx), 7, 0, 0)
    for v in pos:
        m += struct.pack('<3f', *v)
    for v in nrm:
        m += struct.pack('<3f', *v)
    for v in uv:
        m += struct.pack('<2f', *v)
    for v in joints:
        m += struct.pack('<4H', *v)
    for v in weights:
        m += struct.pack('<4f', *v)
    for i in idx:
        m += struct.pack('<I', i)

    # ---- 骨骼: 0=root(父 -1), 1=spine(父 0)
    I4 = (1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0)
    strings = b'root\0spine\0idle\0'
    k = bytearray()
    k += struct.pack('<I', 2)
    k += struct.pack('<Ii', 0, -1) + struct.pack('<16f', *I4)
    k += struct.pack('<Ii', 5, 0) + struct.pack('<16f', *I4)

    # ---- 动画: 1 个 clip,root 平移 + 两骨旋转,1 秒循环
    half = 0.5 ** 0.5
    a = bytearray()
    a += struct.pack('<I', 1)
    a += struct.pack('<IfI', 11, 1.0, 3)                  # name_off, duration, channels
    # root 平移: y 0 -> 0.25 -> 0
    a += struct.pack('<4I', 0, 0, 0, 3) + struct.pack('<3f', 0.0, 0.5, 1.0)
    a += struct.pack('<9f', 0.0, 0.0, 0.0, 0.0, 0.25, 0.0, 0.0, 0.0, 0.0)
    # root 旋转: 单位 -> 绕 z 45° -> 单位
    a += struct.pack('<4I', 0, 1, 0, 3) + struct.pack('<3f', 0.0, 0.5, 1.0)
    a += struct.pack('<12f', 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, half, half, 0.0, 0.0, 0.0, 1.0)
    # spine 旋转: 反向摆动
    a += struct.pack('<4I', 1, 1, 0, 3) + struct.pack('<3f', 0.0, 0.5, 1.0)
    a += struct.pack('<12f', 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, -half, half, 0.0, 0.0, 0.0, 1.0)

    # ---- 贴图: 8x8 RGBA 渐变
    t = bytearray(struct.pack('<IIII', 1, 8, 8, 0))
    for y in range(8):
        for x in range(8):
            t += bytes((x * 32, y * 32, 128, 255))

    # ---- 材质
    l = bytearray(struct.pack('<I', 1))
    l += struct.pack('<i', 0) + struct.pack('<4f', 1.0, 1.0, 1.0, 1.0) + bytes((1, 0, 0, 0))

    body = (chunk('MESH', bytes(m)) + chunk('SKEL', bytes(k)) + chunk('ANIM', bytes(a)) +
            chunk('TEXT', bytes(t)) + chunk('MATL', bytes(l)) + chunk('STRS', strings) +
            chunk('META', struct.pack('<Iff', struct.unpack('<I', struct.pack('<f', 1.0))[0], 1.8, 0.0)))

    head = TAG('PTPK') + struct.pack('<HHI', 1, 0, 7)
    return head + body


if __name__ == '__main__':
    out = sys.argv[1] if len(sys.argv) > 1 else 'work/fixture.petpack'
    data = build()
    with open(out, 'wb') as f:
        f.write(data)
    print(f'{out} {len(data)}B')
