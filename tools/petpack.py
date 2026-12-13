"""从解包后的 UnityFS 资产导出 .petpack v1 文件。

用法:
  python tools/petpack.py --assets work/assets/jsspsi --out work/jsspsi.petpack [--max-tex 1024]
"""
from __future__ import annotations

import argparse
import json
import math
import os
import struct
import subprocess
import sys
import tempfile
from typing import Any

import numpy as np
import UnityPy
from PIL import Image
from UnityPy.helpers import MeshHelper

TAG = lambda s: s.encode('ascii')

# 9 个带漫反射贴图的核心 LOD0 网格 -> 材质名
DEFAULT_MESH_MATS = {
    'S_actor_jsspsi_body_01_lod0': 'M_actor_jsspsi_body_01',
    'S_actor_jsspsi_face_01_lod0': 'M_actor_jsspsi_face_01',
    'S_actor_jsspsi_brow_01_lod0': 'M_actor_jsspsi_brow_01',
    'S_actor_jsspsi_iris_01_lod0': 'M_actor_jsspsi_iris_01',
    'S_actor_jsspsi_hair_01_lod0': 'M_actor_jsspsi_hair_01',
    'S_actor_jsspsi_cloth_01_lod0': 'M_actor_jsspsi_cloth_01',
    'S_actor_jsspsi_cloth_02_lod0': 'M_actor_jsspsi_cloth_02',
    'S_actor_jsspsi_cloth_03_lod0': 'M_actor_jsspsi_cloth_03',
    'S_actor_jsspsi_cloth_07_lod0': 'M_actor_jsspsi_cloth_04',
}

# Alpha-blended / cutout materials (alpha_mode=1) vs opaque (alpha_mode=0)
ALPHA_MATS = {
    'M_actor_jsspsi_brow_01',
    'M_actor_jsspsi_hair_01',
    'M_actor_jsspsi_hairt_01',
    'M_actor_jsspsi_cloth_02',
}

DEFAULT_ACL_CLIPS = [
    ('idle',      'A_actor_jsspsi_ui_relax_loop'),
    ('show',      'A_actor_jsspsi_ui_relax_sp_01'),
    ('happy',     'A_actor_jsspsi_ui_relax_sp_02'),
    ('react',     'A_actor_jsspsi_ui_relax_react'),
    ('team_idle', 'A_actor_jsspsi_uiteam_idle_01'),
    ('equip',     'A_actor_jsspsi_ui_overview_to_equip_01'),
    ('skill',     'A_actor_jsspsi_ui_overview_to_skill_01'),
    ('weapon',    'A_actor_jsspsi_ui_overview_to_weapon_01'),
]

# 坐标转换: 网格空间 (Z-up, -Y-front) -> 运行时空间 (Y-up, +Z-front)
# x' = x, y' = z, z' = -y (绕 X 轴 +90 度, det = +1, 保持三角形绕序)
R_ZUP_TO_YUP = np.array([
    [1.0,  0.0, 0.0],
    [0.0,  0.0, 1.0],
    [0.0, -1.0, 0.0],
], dtype=np.float64)

R4_ZUP_TO_YUP = np.eye(4, dtype=np.float64)
R4_ZUP_TO_YUP[:3, :3] = R_ZUP_TO_YUP


def pad4(b: bytes) -> bytes:
    return b + b'\0' * ((4 - len(b) % 4) % 4)


def make_chunk(tag: str, payload: bytes) -> bytes:
    return TAG(tag) + struct.pack('<I', len(payload)) + pad4(payload)


def bind_to_mat(b: Any) -> np.ndarray:
    return np.array([
        [b.e00, b.e01, b.e02, b.e03],
        [b.e10, b.e11, b.e12, b.e13],
        [b.e20, b.e21, b.e22, b.e23],
        [b.e30, b.e31, b.e32, b.e33],
    ], dtype=np.float64)


def quat_to_mat3(q: np.ndarray) -> np.ndarray:
    x, y, z, w = q
    xx, yy, zz = x * x, y * y, z * z
    xy, xz, yz = x * y, x * z, y * z
    wx, wy, wz = w * x, w * y, w * z
    return np.array([
        [1 - 2 * (yy + zz), 2 * (xy - wz),     2 * (xz + wy)],
        [2 * (xy + wz),     1 - 2 * (xx + zz), 2 * (yz - wx)],
        [2 * (xz - wy),     2 * (yz + wx),     1 - 2 * (xx + yy)],
    ], dtype=np.float64)


def mat3_to_quat(m: np.ndarray) -> np.ndarray:
    tr = m[0, 0] + m[1, 1] + m[2, 2]
    if tr > 0.0:
        s = math.sqrt(tr + 1.0) * 2.0
        w = 0.25 * s
        x = (m[2, 1] - m[1, 2]) / s
        y = (m[0, 2] - m[2, 0]) / s
        z = (m[1, 0] - m[0, 1]) / s
    elif m[0, 0] > m[1, 1] and m[0, 0] > m[2, 2]:
        s = math.sqrt(1.0 + m[0, 0] - m[1, 1] - m[2, 2]) * 2.0
        w = (m[2, 1] - m[1, 2]) / s
        x = 0.25 * s
        y = (m[0, 1] + m[1, 0]) / s
        z = (m[0, 2] + m[2, 0]) / s
    elif m[1, 1] > m[2, 2]:
        s = math.sqrt(1.0 + m[1, 1] - m[0, 0] - m[2, 2]) * 2.0
        w = (m[0, 2] - m[2, 0]) / s
        x = (m[0, 1] + m[1, 0]) / s
        y = 0.25 * s
        z = (m[1, 2] + m[2, 1]) / s
    else:
        s = math.sqrt(1.0 + m[2, 2] - m[0, 0] - m[1, 1]) * 2.0
        w = (m[1, 0] - m[0, 1]) / s
        x = (m[0, 2] + m[2, 0]) / s
        y = (m[1, 2] + m[2, 1]) / s
        z = 0.25 * s
    q = np.array([x, y, z, w], dtype=np.float64)
    n = np.linalg.norm(q)
    return q / n if n > 1e-12 else np.array([0.0, 0.0, 0.0, 1.0], dtype=np.float64)


def quat_mul(a: np.ndarray, b: np.ndarray) -> np.ndarray:
    ax, ay, az, aw = a
    bx, by, bz, bw = b
    q = np.array([
        aw * bx + ax * bw + ay * bz - az * by,
        aw * by - ax * bz + ay * bw + az * bx,
        aw * bz + ax * by - ay * bx + az * bw,
        aw * bw - ax * bx - ay * by - az * bz,
    ], dtype=np.float64)
    n = np.linalg.norm(q)
    return q / n if n > 1e-12 else np.array([0.0, 0.0, 0.0, 1.0], dtype=np.float64)


def axis_angle_quat(axis: tuple[float, float, float], deg: float) -> np.ndarray:
    ax = np.array(axis, dtype=np.float64)
    n = np.linalg.norm(ax)
    if n < 1e-12:
        return np.array([0.0, 0.0, 0.0, 1.0], dtype=np.float64)
    ax /= n
    half = math.radians(deg) * 0.5
    s = math.sin(half)
    return np.array([ax[0] * s, ax[1] * s, ax[2] * s, math.cos(half)], dtype=np.float64)


def compute_smooth_normals(verts: np.ndarray, indices: np.ndarray) -> np.ndarray:
    tris = indices.reshape(-1, 3)
    v0 = verts[tris[:, 0]]
    v1 = verts[tris[:, 1]]
    v2 = verts[tris[:, 2]]
    fn = np.cross(v1 - v0, v2 - v0)
    nrm = np.zeros_like(verts, dtype=np.float64)
    np.add.at(nrm, tris[:, 0], fn)
    np.add.at(nrm, tris[:, 1], fn)
    np.add.at(nrm, tris[:, 2], fn)
    lens = np.linalg.norm(nrm, axis=1, keepdims=True)
    good = lens[:, 0] > 1e-10
    nrm[good] /= lens[good]
    nrm[~good] = np.array([0.0, 0.0, 1.0])
    return nrm.astype(np.float32)


def load_textures_and_materials(assets_dir: str) -> tuple[dict[str, Image.Image], dict[str, str]]:
    manifest_path = os.path.join(assets_dir, 'manifest.json')
    manifest = json.load(open(manifest_path, encoding='utf-8'))

    tex_by_cab: dict[tuple[str, int], str] = {}
    tex_by_name: dict[str, Image.Image] = {}
    mat_to_tex_name: dict[str, str] = {}

    # Pass 1: collect Texture2D
    for row in manifest:
        if row.get('kind') != 'unityfs':
            continue
        fp = os.path.join(assets_dir, row['out'])
        if not os.path.isfile(fp):
            continue
        env = UnityPy.load(fp)
        for o in env.objects:
            if o.type.name == 'Texture2D':
                t = o.read()
                if not t.m_Name.endswith('_D'):
                    continue
                key = (o.assets_file.name.lower(), o.path_id)
                tex_by_cab[key] = t.m_Name
                tex_by_name[t.m_Name] = t.image.convert('RGBA')

    # Pass 2: resolve Material -> _BaseMap
    for row in manifest:
        if row.get('kind') != 'unityfs':
            continue
        fp = os.path.join(assets_dir, row['out'])
        if not os.path.isfile(fp):
            continue
        env = UnityPy.load(fp)
        for o in env.objects:
            if o.type.name == 'Material':
                mat = o.read()
                envs = dict(mat.m_SavedProperties.m_TexEnvs)
                bm = envs.get('_BaseMap') or envs.get('_MainTex')
                if bm and bm.m_Texture.file_id > 0:
                    ext = o.assets_file.externals[bm.m_Texture.file_id - 1].path
                    cab = ext.split('/')[-1].lower()
                    hit = tex_by_cab.get((cab, bm.m_Texture.path_id))
                    if hit:
                        mat_to_tex_name[mat.m_Name] = hit

    return tex_by_name, mat_to_tex_name


def find_fbx_bundle(assets_dir: str) -> str:
    manifest = json.load(open(os.path.join(assets_dir, 'manifest.json'), encoding='utf-8'))
    for row in manifest:
        if row.get('kind') != 'unityfs':
            continue
        for a in row.get('assets', ()):
            if a.endswith('sk_actor_jsspsi_01.fbx'):
                return os.path.join(assets_dir, row['out'])
    raise FileNotFoundError('sk_actor_jsspsi_01.fbx bundle not found in manifest.json')


def build_petpack(assets_dir: str, out_path: str, max_tex: int = 1024) -> dict[str, Any]:
    tex_by_name, mat_to_tex_name = load_textures_and_materials(assets_dir)
    fbx_path = find_fbx_bundle(assets_dir)
    env = UnityPy.load(fbx_path)

    avatar = None
    meshes_by_name: dict[str, Any] = {}
    for o in env.objects:
        if o.type.name == 'Avatar':
            avatar = o.read()
        elif o.type.name == 'Mesh':
            m = o.read()
            if m.m_Name in DEFAULT_MESH_MATS:
                meshes_by_name[m.m_Name] = m

    if avatar is None:
        raise RuntimeError('Avatar not found in FBX bundle')

    skel = avatar.m_Avatar.m_AvatarSkeleton.data
    tos = dict(avatar.m_TOS)
    id_to_av_idx = {skel.m_ID[i]: i for i in range(len(skel.m_ID))}

    # Collect bindPoses across selected meshes (all meshes share identical bindPoses for shared bone hashes)
    bindpose_by_hash: dict[int, np.ndarray] = {}
    used_hashes: set[int] = set()
    mesh_records: list[dict[str, Any]] = []

    for mname, mat_name in DEFAULT_MESH_MATS.items():
        m = meshes_by_name.get(mname)
        if m is None:
            print(f'[petpack] WARN: missing mesh {mname}', file=sys.stderr)
            continue
        mh = MeshHelper.MeshHandler(m)
        mh.process()

        verts_raw = np.asarray(mh.m_Vertices, dtype=np.float64)
        if verts_raw.ndim != 2 or verts_raw.shape[1] != 3 or len(verts_raw) == 0:
            continue
        tris_sub = mh.get_triangles()
        idx_list = [i for sub in tris_sub for tri in sub for i in tri]
        if not idx_list:
            continue
        indices = np.asarray(idx_list, dtype=np.uint32)

        # Transform positions from Z-up/-Y-front to Y-up/+Z-front
        pos = (verts_raw @ R_ZUP_TO_YUP.T).astype(np.float32)
        nrm = compute_smooth_normals(pos, indices)

        # UVs: flip V from Unity bottom-left to D3D11 top-left
        if mh.m_UV0 is not None and len(mh.m_UV0) == len(pos):
            uv = np.asarray(mh.m_UV0, dtype=np.float32).copy()
            uv[:, 1] = 1.0 - uv[:, 1]
        else:
            uv = np.zeros((len(pos), 2), dtype=np.float32)

        # Bone hashes & bindPoses
        hashes = list(m.m_BoneNameHashes)
        bps = list(m.m_BindPose)
        for h, bp in zip(hashes, bps):
            if h not in bindpose_by_hash:
                bindpose_by_hash[h] = bind_to_mat(bp)

        # Weights & local bone indices
        nverts = len(pos)
        bi_raw = mh.m_BoneIndices
        bw_raw = mh.m_BoneWeights
        local_joints = np.zeros((nverts, 4), dtype=np.int32)
        weights = np.zeros((nverts, 4), dtype=np.float32)
        if bi_raw is not None and len(bi_raw) == nverts:
            bi_arr = np.asarray(bi_raw, dtype=np.int32)
            cols = min(4, bi_arr.shape[1])
            local_joints[:, :cols] = bi_arr[:, :cols]
            if bw_raw is not None and len(bw_raw) == nverts:
                bw_arr = np.asarray(bw_raw, dtype=np.float64)
                wcols = min(4, bw_arr.shape[1])
                w_tmp = np.zeros((nverts, 4), dtype=np.float64)
                w_tmp[:, :wcols] = np.maximum(bw_arr[:, :wcols], 0.0)
                wsum = w_tmp.sum(axis=1, keepdims=True)
                zero_mask = wsum[:, 0] <= 1e-12
                w_tmp[~zero_mask] /= wsum[~zero_mask]
                w_tmp[zero_mask, 0] = 1.0
                weights = w_tmp.astype(np.float32)
            else:
                # Rigidly bound to single bone (e.g. iris_01)
                weights[:, 0] = 1.0
        else:
            weights[:, 0] = 1.0

        # Record which bone hashes are actually referenced
        for jcol in range(4):
            mask = weights[:, jcol] > 1e-6
            if np.any(mask):
                for li in np.unique(local_joints[mask, jcol]):
                    if 0 <= li < len(hashes):
                        used_hashes.add(hashes[int(li)])

        mesh_records.append({
            'name': mname,
            'mat_name': mat_name,
            'pos': pos,
            'nrm': nrm,
            'uv': uv,
            'local_joints': local_joints,
            'weights': weights,
            'hashes': hashes,
            'indices': indices,
        })

    # Build closed skeleton subset from Avatar hierarchy
    closure_av: set[int] = set()
    for h in used_hashes:
        av_idx = id_to_av_idx.get(h)
        while av_idx is not None and av_idx >= 0 and av_idx not in closure_av:
            closure_av.add(av_idx)
            av_idx = skel.m_Node[av_idx].m_ParentId

    # Order topologically (Avatar indices are already parent < child)
    ordered_av = sorted(closure_av)
    av_to_bone: dict[int, int] = {av_i: bi for bi, av_i in enumerate(ordered_av)}
    hash_to_bone: dict[int, int] = {skel.m_ID[av_i]: bi for bi, av_i in enumerate(ordered_av)}

    # Compute Avatar world pose (Y-up) for ancestor bones that have no mesh bindPose (e.g. Root, Bip001).
    av_pose_x = avatar.m_Avatar.m_AvatarSkeletonPose.data.m_X
    av_world_pose: list[np.ndarray] = [np.eye(4, dtype=np.float64) for _ in range(len(skel.m_ID))]
    for av_i in range(len(skel.m_ID)):
        px = av_pose_x[av_i]
        q = np.array([px.q.x, px.q.y, px.q.z, px.q.w], dtype=np.float64)
        qn = float(np.linalg.norm(q))
        if qn > 1e-8:
            q /= qn
        else:
            q = np.array([0.0, 0.0, 0.0, 1.0], dtype=np.float64)
        x, y, z, w = q
        R = np.array([
            [1.0 - 2.0*(y*y + z*z), 2.0*(x*y - z*w),       2.0*(x*z + y*w)],
            [2.0*(x*y + z*w),       1.0 - 2.0*(x*x + z*z), 2.0*(y*z - x*w)],
            [2.0*(x*z - y*w),       2.0*(y*z + x*w),       1.0 - 2.0*(x*x + y*y)],
        ], dtype=np.float64)
        L = np.eye(4, dtype=np.float64)
        L[:3, :3] = R @ np.diag([px.s.x, px.s.y, px.s.z])
        L[:3, 3] = [px.t.x, px.t.y, px.t.z]
        p_av = skel.m_Node[av_i].m_ParentId
        av_world_pose[av_i] = (av_world_pose[p_av] @ L) if p_av >= 0 else L

    # Compute inv_bind in Y-up runtime space for every bone in closure:
    # For bones with mesh bindPose: inv_bind_yup = bindPose @ R4.T
    # For ancestor bones without bindPose (e.g. Root, Bip001): inv(av_world_pose)
    bone_names: list[str] = []
    bone_parents: list[int] = []
    bone_inv_binds: list[np.ndarray] = []
    bone_world_rest: list[np.ndarray] = []
    bone_local_rest: list[np.ndarray] = []

    for bi, av_i in enumerate(ordered_av):
        h = skel.m_ID[av_i]
        full_name = tos.get(h, f'bone_{bi}')
        leaf = full_name.rsplit('/', 1)[-1] if full_name else f'bone_{bi}'
        p_av = skel.m_Node[av_i].m_ParentId
        p_bi = av_to_bone.get(p_av, -1)
        if h in bindpose_by_hash:
            inv_b = bindpose_by_hash[h] @ R4_ZUP_TO_YUP.T
        else:
            inv_b = np.linalg.inv(av_world_pose[av_i])
        w_rest = np.linalg.inv(inv_b)
        local_rest = w_rest if p_bi < 0 else (bone_inv_binds[p_bi] @ w_rest)
        bone_names.append(leaf)
        bone_parents.append(p_bi)
        bone_inv_binds.append(inv_b)
        bone_world_rest.append(w_rest)
        bone_local_rest.append(local_rest)

    # String table builder
    strs = bytearray()
    str_cache: dict[str, int] = {}

    def add_str(s: str) -> int:
        if s not in str_cache:
            str_cache[s] = len(strs)
            strs.extend(s.encode('utf-8') + b'\0')
        return str_cache[s]

    # Build TEXT and MATL tables
    used_mat_names = list(dict.fromkeys(r['mat_name'] for r in mesh_records))
    tex_name_to_idx: dict[tuple[str, int], int] = {}
    mat_list: list[tuple[int, tuple[float, float, float, float], int]] = []
    mat_name_to_idx: dict[str, int] = {}

    for mname in used_mat_names:
        tname = mat_to_tex_name.get(mname)
        tidx = -1
        alpha_mode = int(mname in ALPHA_MATS)
        if tname and tname in tex_by_name:
            key = (tname, alpha_mode)
            tidx = tex_name_to_idx.setdefault(key, len(tex_name_to_idx))
        mat_name_to_idx[mname] = len(mat_list)
        mat_list.append((tidx, (1.0, 1.0, 1.0, 1.0), alpha_mode))

    # Build MESH chunks
    mesh_chunks: list[bytes] = []
    min_y = 1e9
    max_y = -1e9
    total_verts = 0
    total_tris = 0
    for rec in mesh_records:
        pos = rec['pos']
        nrm = rec['nrm']
        uv = rec['uv']
        indices = rec['indices']
        hashes = rec['hashes']
        local_joints = rec['local_joints']
        weights = rec['weights']

        min_y = min(min_y, float(pos[:, 1].min()))
        max_y = max(max_y, float(pos[:, 1].max()))
        total_verts += len(pos)
        total_tris += len(indices) // 3

        # Remap local joint indices -> global skeleton bone indices
        lut = np.zeros(max(1, len(hashes)), dtype=np.uint16)
        for li, h in enumerate(hashes):
            lut[li] = hash_to_bone.get(h, 0)
        clamped = np.clip(local_joints, 0, len(lut) - 1)
        joints = lut[clamped].astype('<u2')

        mat_idx = mat_name_to_idx[rec['mat_name']]
        buf = bytearray()
        buf += struct.pack('<IIIII', len(pos), len(indices), 7, mat_idx, 0)
        buf += pos.astype('<f4').tobytes()
        buf += nrm.astype('<f4').tobytes()
        buf += uv.astype('<f4').tobytes()
        buf += joints.tobytes()
        buf += weights.astype('<f4').tobytes()
        buf += indices.astype('<u4').tobytes()
        mesh_chunks.append(make_chunk('MESH', bytes(buf)))

    # Build SKEL chunk (column-major Mat4: m[col*4 + row] == Fortran order of row-major matrix)
    skel_buf = bytearray(struct.pack('<I', len(bone_names)))
    for bi, (name, parent, inv_b) in enumerate(zip(bone_names, bone_parents, bone_inv_binds)):
        off = add_str(name)
        col_major = np.asfortranarray(inv_b, dtype='<f4').ravel(order='F')
        skel_buf += struct.pack('<Ii', off, parent) + col_major.tobytes()

    # Build procedural ANIM clips using world-space delta rotations mapped into each bone's local frame.
    # Note: Endfield AnimationClip bundles use ACL v2.1+ (magic 0xac11ac11) compressed buffers;
    # until a native ACL decoder is linked, we synthesize expressive desktop-pet clips directly
    # on the real 382-bone skeleton.
    name_to_bi = {nm: i for i, nm in enumerate(bone_names)}

    def _orthonormal_rot(M: np.ndarray) -> np.ndarray:
        R = M[:3, :3]
        return np.column_stack([
            R[:, 0] / max(float(np.linalg.norm(R[:, 0])), 1e-8),
            R[:, 1] / max(float(np.linalg.norm(R[:, 1])), 1e-8),
            R[:, 2] / max(float(np.linalg.norm(R[:, 2])), 1e-8),
        ])

    def _axis_angle_mat3(axis: tuple[float, float, float], deg: float) -> np.ndarray:
        ax = np.asarray(axis, dtype=np.float64)
        n = float(np.linalg.norm(ax))
        if n < 1e-12 or abs(deg) < 1e-9:
            return np.eye(3, dtype=np.float64)
        ux, uy, uz = ax / n
        rad = math.radians(deg)
        c, s = math.cos(rad), math.sin(rad)
        t = 1.0 - c
        return np.array([
            [t*ux*ux + c,    t*ux*uy - s*uz, t*ux*uz + s*uy],
            [t*ux*uy + s*uz, t*uy*uy + c,    t*uy*uz - s*ux],
            [t*ux*uz - s*uy, t*uy*uz + s*ux, t*uz*uz + c   ],
        ], dtype=np.float64)

    def make_world_rot_channel(
        bi: int,
        times: list[float],
        world_deltas: list[tuple[tuple[float, float, float], float]],
    ) -> bytes:
        """Rotate bone `bi` by world-space axis-angle deltas while preserving rest pose."""
        R_local0 = _orthonormal_rot(bone_local_rest[bi])
        R_world0 = _orthonormal_rot(bone_world_rest[bi])
        ch = bytearray()
        ch += struct.pack('<4I', bi, 1, 0, len(times))  # path=1 (rotation), interp=0 (linear)
        ch += struct.pack(f'<{len(times)}f', *times)
        for axis, deg in world_deltas:
            Rw_delta = _axis_angle_mat3(axis, deg)
            # Local delta = R_world0^T @ Rw_delta @ R_world0; new local = R_local0 @ R_local_delta
            R_local = R_local0 @ (R_world0.T @ Rw_delta @ R_world0)
            q = mat3_to_quat(R_local)
            ch += struct.pack('<4f', float(q[0]), float(q[1]), float(q[2]), float(q[3]))
        return bytes(ch)

    def build_clip(
        cname: str,
        dur: float,
        times: list[float],
        tracks: list[tuple[str, tuple[float, float, float], list[float]]],
    ) -> tuple[str, float, list[bytes]]:
        chs: list[bytes] = []
        for bname, axis, degs in tracks:
            bi = name_to_bi.get(bname)
            if bi is not None:
                chs.append(make_world_rot_channel(bi, times, [(axis, d) for d in degs]))
        return (cname, dur, chs)

    clips_data: list[tuple[str, float, list[bytes]]] = [
        # 1. idle: 4.0s gentle breathing & subtle upper-body sway
        build_clip('idle', 4.0, [0.0, 1.0, 2.0, 3.0, 4.0], [
            ('Bip001_Spine',      (1.0, 0.0, 0.0), [0.0,  1.2, 0.0, -1.0, 0.0]),
            ('Bip001_Spine1',     (1.0, 0.0, 0.0), [0.0,  1.4, 0.0, -1.2, 0.0]),
            ('Bip001_Spine2',     (0.0, 0.0, 1.0), [0.0,  1.2, 0.0, -1.2, 0.0]),
            ('Bip001_Neck',       (0.0, 0.0, 1.0), [0.0, -1.0, 0.0,  1.0, 0.0]),
            ('Bip001_Head',       (1.0, 0.0, 0.0), [0.0, -1.5, 0.0,  1.2, 0.0]),
            ('Bip001_L_UpperArm', (0.0, 0.0, 1.0), [0.0,  1.8, 0.0, -1.2, 0.0]),
            ('Bip001_R_UpperArm', (0.0, 0.0, 1.0), [0.0, -1.8, 0.0,  1.2, 0.0]),
        ]),
        # 2. nod: 1.2s greeting nod (pitch around world +X)
        build_clip('nod', 1.2, [0.0, 0.35, 0.75, 1.2], [
            ('Bip001_Neck', (1.0, 0.0, 0.0), [0.0,  7.0, -2.0, 0.0]),
            ('Bip001_Head', (1.0, 0.0, 0.0), [0.0, 12.0, -3.0, 0.0]),
        ]),
        # 3. shake: 1.4s gentle head shake (yaw around world +Y)
        build_clip('shake', 1.4, [0.0, 0.35, 0.7, 1.05, 1.4], [
            ('Bip001_Neck', (0.0, 1.0, 0.0), [0.0,  6.0, -6.0,  4.0, 0.0]),
            ('Bip001_Head', (0.0, 1.0, 0.0), [0.0, 14.0, -14.0, 9.0, 0.0]),
        ]),
        # 4. wave: 2.0s right-hand greeting wave
        build_clip('wave', 2.0, [0.0, 0.4, 0.75, 1.1, 1.45, 2.0], [
            ('Bip001_Spine2',     (0.0, 0.0, 1.0), [0.0,  3.0,  2.0,  3.0,  2.0, 0.0]),
            ('Bip001_Head',       (0.0, 0.0, 1.0), [0.0, -5.0, -3.0, -5.0, -3.0, 0.0]),
            ('Bip001_R_Clavicle', (0.0, 0.0, 1.0), [0.0, 10.0, 10.0, 10.0, 10.0, 0.0]),
            ('Bip001_R_UpperArm', (0.0, 0.0, 1.0), [0.0, 62.0, 65.0, 60.0, 65.0, 0.0]),
            ('Bip001_R_Forearm',  (0.0, 0.0, 1.0), [0.0, 48.0, 26.0, 52.0, 26.0, 0.0]),
            ('Bip001_R_Hand',     (0.0, 0.0, 1.0), [0.0, 14.0, -14.0, 14.0, -10.0, 0.0]),
        ]),
        # 5. happy: 1.6s cheerful bounce & head tilt
        build_clip('happy', 1.6, [0.0, 0.4, 0.8, 1.2, 1.6], [
            ('Bip001_Spine1',     (1.0, 0.0, 0.0), [0.0, -4.0, 2.0, -4.0, 0.0]),
            ('Bip001_Head',       (0.0, 0.0, 1.0), [0.0,  8.0, -8.0,  6.0, 0.0]),
            ('Bip001_L_UpperArm', (0.0, 0.0, 1.0), [0.0, -10.0, 4.0, -10.0, 0.0]),
            ('Bip001_R_UpperArm', (0.0, 0.0, 1.0), [0.0,  10.0, -4.0, 10.0, 0.0]),
        ]),
    ]
    # Decode real Arknights: Endfield full-body ACL v2.1.0 clips when work/acl_decode.exe is present
    acl_exe = os.path.join('work', 'acl_decode.exe')
    if os.path.isfile(acl_exe):
        wanted_names = {aname for _, aname in DEFAULT_ACL_CLIPS}
        acl_clips_raw: dict[str, tuple[bytes, list[int]]] = {}
        for root, _, files in os.walk(assets_dir):
            for fn in files:
                if not fn.endswith('.unityfs'):
                    continue
                cenv = UnityPy.load(os.path.join(root, fn))
                for obj in cenv.objects:
                    if [invalid URL] == 'AnimationClip':
                        d = [invalid URL]_typetree()
                        aname = d.get('m_Name', '')
                        if aname in wanted_names and aname not in acl_clips_raw:
                            tbuf = bytes(d.get('m_AclCompressedBuffer', {}).get('TransformBufferData', b''))
                            gb = d.get('m_ClipBindingConstant', {}).get('genericBindings', [])
                            t_hashes: list[int] = []
                            seen_h: set[int] = set()
                            for b in gb:
                                if b.get('typeID') == 4:
                                    ph = int(b['path'])
                                    if ph not in seen_h:
                                        seen_h.add(ph)
                                        t_hashes.append(ph)
                            if len(tbuf) >= 28 and t_hashes:
                                acl_clips_raw[aname] = (tbuf, t_hashes)

        if acl_clips_raw:
            rest_q = [mat3_to_quat(_orthonormal_rot(M)) for M in bone_local_rest]
            rest_t = [M[:3, 3].copy() for M in bone_local_rest]
            proc_clips = list(clips_data)
            acl_baked: list[tuple[str, float, list[bytes]]] = []
            baked_names: set[str] = set()

            with tempfile.TemporaryDirectory(prefix='petpack_acl_') as tmpd:
                for cname, aname in DEFAULT_ACL_CLIPS:
                    entry = acl_clips_raw.get(aname)
                    if not entry:
                        continue
                    tbuf, t_hashes = entry
                    in_bin = os.path.join(tmpd, f'{cname}.acl')
                    out_bin = os.path.join(tmpd, f'{cname}.raw')
                    with open(in_bin, 'wb') as f:
                        f.write(tbuf)
                    [invalid URL]([acl_exe, in_bin, out_bin, '30'], check=True)
                    with open(out_bin, 'rb') as f:
                        magic, nt, ns, _rate, dur = struct.unpack('<IIIff', [invalid URL](20))
                        assert magic == 0x444C4341, f'bad acl_decode magic: {magic:#x}'
                        flags = np.frombuffer([invalid URL](nt), dtype=np.uint8)
                        times = np.frombuffer([invalid URL](ns * 4), dtype=np.float32)
                        frames = np.frombuffer([invalid URL](ns * nt * 10 * 4), dtype=np.float32).reshape(ns, nt, 10)

                    t_bytes = times.astype('<f4').tobytes()
                    t2_bytes = np.array([0.0, float(dur)], dtype='<f4').tobytes()
                    chs: list[bytes] = []
                    for ti in range(min(nt, len(t_hashes))):
                        bi = hash_to_bone.get(t_hashes[ti])
                        if bi is None or bi == 0:
                            continue
                        fl = int(flags[ti])
                        if fl & 1:
                            qs = frames[:, ti, 0:4].astype(np.float64).copy()
                            norms = np.linalg.norm(qs, axis=1, keepdims=True)
                            qs = np.divide(qs, np.where(norms > 1e-8, norms, 1.0))
                            for k in range(1, ns):
                                if float([invalid URL](qs[k], qs[k - 1])) < 0.0:
                                    qs[k] = -qs[k]
                            if float(np.min(np.abs(qs @ rest_q[bi]))) < 0.9999995:
                                ch = bytearray(struct.pack('<4I', bi, 1, 0, ns))
                                ch += t_bytes
                                ch += qs.astype('<f4').tobytes()
                                chs.append(bytes(ch))
                        elif abs(float(rest_q[bi][3])) < 0.9999995:
                            # ACL skipped identity rotation; emit constant identity so rest pose doesn't leak
                            ch = bytearray(struct.pack('<4I', bi, 1, 0, 2))
                            ch += t2_bytes
                            ch += np.array([[0, 0, 0, 1], [0, 0, 0, 1]], dtype='<f4').tobytes()
                            chs.append(bytes(ch))

                        if fl & 2:
                            ts = frames[:, ti, 4:7].astype(np.float64)
                            if float(np.max(np.abs(ts - rest_t[bi]))) > 1e-4:
                                ch = bytearray(struct.pack('<4I', bi, 0, 0, ns))
                                ch += t_bytes
                                ch += ts.astype('<f4').tobytes()
                                chs.append(bytes(ch))
                        elif float(np.max(np.abs(rest_t[bi]))) > 1e-4:
                            ch = bytearray(struct.pack('<4I', bi, 0, 0, 2))
                            ch += t2_bytes
                            ch += np.zeros((2, 3), dtype='<f4').tobytes()
                            chs.append(bytes(ch))

                        if fl & 4:
                            ss = frames[:, ti, 7:10].astype(np.float64)
                            if float(np.max(np.abs(ss - 1.0))) > 1e-3:
                                ch = bytearray(struct.pack('<4I', bi, 2, 0, ns))
                                ch += t_bytes
                                ch += ss.astype('<f4').tobytes()
                                chs.append(bytes(ch))

                    acl_baked.append((cname, float(dur), chs))
                    baked_names.add(cname)

            # Append remaining procedural clips (e.g. nod/shake/wave) not replaced by ACL
            for pc in proc_clips:
                if pc[0] not in baked_names:
                    acl_baked.append(pc)
            if acl_baked:
                clips_data = acl_baked

    anim_buf = bytearray(struct.pack('<I', len(clips_data)))
    for cname, dur, chs in clips_data:
        coff = add_str(cname)
        anim_buf += struct.pack('<IfI', coff, dur, len(chs))
        for ch in chs:
            anim_buf += ch

    # Build TEXT chunk
    text_buf = bytearray(struct.pack('<I', len(tex_name_to_idx)))
    for tname, alpha_mode in tex_name_to_idx:
        img = tex_by_name[tname]
        if alpha_mode == 0:
            # The source alpha is a shader mask. Discard it before Pillow's
            # premultiplied resize without changing any blended use of this map.
            img = img.copy()
            img.putalpha(255)
        if max_tex > 0 and max(img.size) > max_tex:
            size = (min(img.width, max_tex), min(img.height, max_tex))
            img = img.resize(size, Image.Resampling.LANCZOS)
        rgba = img.tobytes('raw', 'RGBA')
        text_buf += struct.pack('<III', img.width, img.height, 0) + rgba

    # Build MATL chunk
    matl_buf = bytearray(struct.pack('<I', len(mat_list)))
    for tidx, tint, amode in mat_list:
        matl_buf += struct.pack('<i4fBBBB', tidx, *tint, amode, 0, 0, 0)

    # Build META chunk
    height_m = max(0.1, max_y - min_y) if max_y > min_y else 1.65
    meta_buf = struct.pack('<fff', 1.0, height_m, 0.0)

    all_chunks = (
        mesh_chunks
        + [
            make_chunk('SKEL', bytes(skel_buf)),
            make_chunk('ANIM', bytes(anim_buf)),
            make_chunk('TEXT', bytes(text_buf)),
            make_chunk('MATL', bytes(matl_buf)),
            make_chunk('STRS', bytes(strs)),
            make_chunk('META', meta_buf),
        ]
    )
    header = TAG('PTPK') + struct.pack('<HHI', 1, 0, len(all_chunks))
    blob = header + b''.join(all_chunks)

    os.makedirs(os.path.dirname(os.path.abspath(out_path)), exist_ok=True)
    with open(out_path, 'wb') as f:
        f.write(blob)

    return {
        'out': out_path,
        'bytes': len(blob),
        'meshes': len(mesh_chunks),
        'verts': total_verts,
        'tris': total_tris,
        'bones': len(bone_names),
        'textures': len(tex_name_to_idx),
        'materials': len(mat_list),
        'clips': [c[0] for c in clips_data],
        'height_m': round(height_m, 3),
    }


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description='Export UnityFS character assets to .petpack v1')
    ap.add_argument('--assets', default='work/assets/jsspsi', help='fetch_assets.py 输出目录')
    ap.add_argument('--out', default='work/jsspsi.petpack', help='输出 .petpack 路径')
    ap.add_argument('--max-tex', type=int, default=1024, help='贴图最大边长 (0=不缩放)')
    args = ap.parse_args(argv)
    info = build_petpack(args.assets, args.out, args.max_tex)
    print(json.dumps(info, ensure_ascii=False))
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
