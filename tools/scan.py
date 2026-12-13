"""扫描 Bundle 组全部 .ab,建「资产路径 -> bundle」索引。

成因:bundle 文件名是纯哈希,读不出内容;但每个 bundle 内嵌的 AssetBundle 对象带
m_Name 与 m_Container(原始资产路径,全小写)。扫一遍就能把两层名字对上。

产物 work/bundle_index.jsonl,每行:
  {"b": <VFS 虚拟路径>, "n": <AssetBundle 名>, "p": [<资产路径>, ...]}
失败行:{"b": ..., "e": "<异常类型>: <信息>"}

可续跑:启动时读已有 jsonl 里出现过的虚拟路径,本轮跳过。
磁盘局部性:任务按 (blc 文件, chunk, offset) 顺序切块,worker 之间不交叉。

用法:
  python tools/scan.py --workers 8                 # 全量
  python tools/scan.py --workers 8 --limit 2000    # 只扫前 2000 个(测速)
"""
from __future__ import annotations

import argparse
import json
import os
import sys
import time
from multiprocessing import Pool

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import vfs                                                    # noqa: E402
import bundle as B                                            # noqa: E402

VFS = vfs.DEFAULT_VFS
INDEX = {}          # 虚拟路径 -> (blc_path, chunk, FileRec)
T0 = 0.0


def _init(bundle_paths: frozenset) -> None:
    global INDEX, T0
    import UnityPy                                            # noqa: F401
    T0 = time.time()
    INDEX = {}
    for _idx, ch, rec, p in vfs.iter_records(VFS):
        if rec.name in bundle_paths:
            INDEX[rec.name] = (p, ch, rec)


def _scan(paths: list[str]) -> list[dict]:
    import UnityPy
    out = []
    for name in paths:
        try:
            blc, ch, rec = INDEX[name]
            raw = vfs.read_file_record(VFS, blc, ch, rec)
            b = B.load_bytes(raw)
            names, conts = [], []
            for node in b.nodes:
                if node.path.endswith('.resS') or node.size < 64:
                    continue
                try:
                    env = UnityPy.load(b.node_bytes(node))
                except Exception:                             # noqa: BLE001
                    continue
                for obj in env.objects:
                    if obj.type.name != 'AssetBundle':
                        continue
                    d = obj.read()
                    names.append(getattr(d, 'm_Name', '') or '')
                    c = d.m_Container
                    items = c.items() if isinstance(c, dict) else c
                    for k, _v in items:
                        if k not in conts:
                            conts.append(k)
            out.append({'b': name, 'n': names, 'p': conts})
        except Exception as e:                                # noqa: BLE001
            out.append({'b': name, 'e': f'{type(e).__name__}: {e}'})
    return out


def _ordered_bundle_paths(limit: int) -> list[str]:
    inv = json.load(open('work/inventory.json', encoding='utf-8'))
    recs = inv['records'] if isinstance(inv, dict) else inv
    want = {r['path'] for r in recs if r.get('group') == 'Bundle'}
    del recs, inv
    seq = []
    for _idx, _ch, rec, _p in vfs.iter_records(VFS):           # 已经是磁盘顺序
        if rec.name in want:
            seq.append(rec.name)
            if limit and len(seq) >= limit:
                break
    return seq


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument('--workers', type=int, default=8)
    ap.add_argument('--limit', type=int, default=0, help='只扫前 N 个(0=全量)')
    ap.add_argument('--chunk', type=int, default=128)
    ap.add_argument('--out', default='work/bundle_index.jsonl')
    a = ap.parse_args()

    seq = _ordered_bundle_paths(a.limit)
    done = set()
    if os.path.exists(a.out):
        with open(a.out, encoding='utf-8') as f:
            for line in f:
                try:
                    done.add(json.loads(line)['b'])
                except Exception:                             # noqa: BLE001
                    pass
    seq = [s for s in seq if s not in done]
    print(f'[scan] 待扫 {len(seq)} 个,已完成 {len(done)} 个,workers={a.workers}', flush=True)
    if not seq:
        return 0

    chunks = [seq[i:i + a.chunk] for i in range(0, len(seq), a.chunk)]
    ok = err = 0
    t0 = time.time()
    with open(a.out, 'a', encoding='utf-8') as f, \
            Pool(a.workers, initializer=_init, initargs=(frozenset(seq),)) as pool:
        for k, res in enumerate(pool.imap_unordered(_scan, chunks, chunksize=1), 1):
            for r in res:
                f.write(json.dumps(r, ensure_ascii=False) + '\n')
                if 'e' in r:
                    err += 1
                else:
                    ok += 1
            if k % 20 == 0 or k == len(chunks):
                f.flush()
                el = time.time() - t0
                rate = (ok + err) / el if el else 0
                eta = (len(seq) - ok - err) / rate / 60 if rate else 0
                print(f'[scan] {ok + err}/{len(seq)}  ok={ok} err={err} '
                      f'{rate:.1f}/s  {el / 60:.1f}min  剩余~{eta:.1f}min', flush=True)
    print(f'[scan] 完成 ok={ok} err={err} 用时 {(time.time() - t0) / 60:.1f}min', flush=True)
    return 0


if __name__ == '__main__':
    sys.exit(main())
