"""按虚拟路径正则批量抽取资产,并重封装成标准 UnityFS 给 UnityPy / petpack.py 用。

流程: .blc 索引 -> .chk 取密文 -> ChaCha20 -> 内层 VFS Bundle 解密 -> 标准 UnityFS

用法:
  python tools/fetch_assets.py --match jsspsi --out work/assets
  python tools/fetch_assets.py --path "Data/Bundles/Windows/main/xxx.ab" --out work/assets
  python tools/fetch_assets.py --listfile work/jsspsi_paths.txt --out work/assets
"""

from __future__ import annotations

import argparse
import json
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import bundle as B  # noqa: E402
import vfs  # noqa: E402

VFS = vfs.DEFAULT_VFS


def resolve_via_index(index_path: str, pat: re.Pattern[str]) -> dict[str, list[str]]:
    """从 bundle_index.jsonl 反查命中资产路径对应的 bundle 虚拟路径 -> [资产路径]。"""
    hits: dict[str, list[str]] = {}
    if not index_path or not os.path.isfile(index_path):
        return hits
    with open(index_path, encoding='utf-8') as f:
        for line in f:
            line = line.strip()
            if not line:
                continue
            row = json.loads(line)
            b = row.get('b')
            if not b:
                continue
            matched = [p for p in row.get('p', ()) if pat.search(p)]
            if matched:
                hits.setdefault(b, []).extend(matched)
    return hits


def collect(pat: re.Pattern[str], bundle_hits: dict[str, list[str]]) -> list[tuple[str, str, object, list[str]]]:
    """返回 [(虚拟路径, .blc 路径, (chunk, rec), 命中资产路径列表)]。"""
    out = []
    seen: set[str] = set()
    for root, _, names in os.walk(VFS):
        for n in names:
            if not n.lower().endswith('.blc'):
                continue
            blc = os.path.join(root, n)
            try:
                idx = vfs.parse_index(blc)
            except Exception as exc:          # noqa: BLE001
                print(f'! {n}: {exc}', file=sys.stderr)
                continue
            for ch in idx.chunks:
                for rec in ch.files:
                    if rec.name in seen:
                        continue
                    assets = bundle_hits.get(rec.name)
                    if assets is not None or pat.search(rec.name):
                        seen.add(rec.name)
                        out.append((rec.name, blc, (ch, rec), assets or []))
    return out


def safe_name(vpath: str) -> str:
    return re.sub(r'[^0-9A-Za-z._/@-]', '_', vpath.lstrip('/'))


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description='抽取资产并重封装为标准 UnityFS')
    ap.add_argument('--match', help='虚拟路径正则')
    ap.add_argument('--path', help='单个虚拟路径(精确)')
    ap.add_argument('--listfile', help='每行一个虚拟路径')
    ap.add_argument('--out', default='work/assets')
    ap.add_argument('--manifest', default=None, help='清单 json 路径,默认 <out>/manifest.json')
    ap.add_argument('--keep-raw', action='store_true', help='不是 VFS Bundle 的按原样落地')
    ap.add_argument('--index', default='work/bundle_index.jsonl', help='bundle_index.jsonl 路径(存在则按内部资产路径反查)')
    ap.add_argument('--no-index', action='store_true', help='禁用 bundle_index 反查,仅匹配 VFS 记录名')
    a = ap.parse_args(argv)

    if a.path:
        pat = re.compile('^' + re.escape(a.path) + '$')
    elif a.listfile:
        want = {l.strip() for l in open(a.listfile, encoding='utf-8') if l.strip()}
        pat = re.compile('^(?:' + '|'.join(re.escape(w) for w in want) + ')$')
    elif a.match:
        pat = re.compile(a.match)
    else:
        ap.error('需要 --match / --path / --listfile 之一')

    bundle_hits = {} if a.no_index else resolve_via_index(a.index, pat)
    items = collect(pat, bundle_hits)
    print(f'匹配 {len(items)} 个文件 (索引反查命中 {len(bundle_hits)} 个 bundle)')
    os.makedirs(a.out, exist_ok=True)

    manifest = []
    ok = raw = fail = 0
    for vpath, blc, (ch, rec), assets in items:
        dst = os.path.join(a.out, safe_name(vpath))
        rel = os.path.relpath(dst, a.out).replace('\\', '/')
        entry = {'path': vpath, 'ab': os.path.basename(blc), 'out': rel}
        if assets:
            entry['assets'] = assets
        try:
            data = vfs.read_file_record(VFS, blc, ch, rec)
        except Exception as exc:              # noqa: BLE001
            print(f'! {vpath}: {exc}', file=sys.stderr)
            entry['error'] = str(exc)
            manifest.append(entry)
            fail += 1
            continue
        os.makedirs(os.path.dirname(dst) or '.', exist_ok=True)
        if B.check_signature(data):
            bundle = B.load_bytes(data)
            blob = B.build_unityfs(bundle)
            entry.update(kind='unityfs', size=len(blob),
                         nodes=[n.path for n in bundle.nodes],
                         unity_version=bundle.header.unity_version)
            dst += '.unityfs'
            entry['out'] = rel + '.unityfs'
            open(dst, 'wb').write(blob)
            ok += 1
        else:
            entry.update(kind='raw', size=len(data))
            if a.keep_raw:
                open(dst, 'wb').write(data)
            raw += 1
        manifest.append(entry)

    mpath = a.manifest or os.path.join(a.out, 'manifest.json')
    json.dump(manifest, open(mpath, 'w', encoding='utf-8'), ensure_ascii=False, indent=1)
    print(f'UnityFS {ok}  非 Bundle {raw}  失败 {fail}  -> {mpath}')
    return 0 if fail == 0 else 1


if __name__ == '__main__':
    raise SystemExit(main())
