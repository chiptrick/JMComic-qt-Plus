#!/usr/bin/env python
# -*- coding: utf-8 -*-
"""Generate deterministic test fixtures + manifest for JMComic-qt reader/desktop tests.

E-10 夹具契约（P2-36）：
  * pages_standard 固定 STANDARD_PAGES = 26 页；页数由本文件常量导出并写入 manifest.json，
    消费方（tests/desktop、归档 Run-Plan.ps1 等）只读 manifest，不再硬编码 26；
  * --real-pages 存在时按文件名排序取前 STANDARD_PAGES 页（多于 26 截断、不足 26 报错退出，
    不再"全部复制"造成页数漂移）；否则生成固定种子的确定性合成页；
  * 生成完在 --out 根目录写 manifest.json：页数、尺寸、逐目录字节数/摘要、逐文件 sha256；
  * --contract-only PATH 只输出确定性契约快照（不含校验和/本机路径），仓库内提交的
    tools/e2e/testdata_manifest.json 即由该选项生成。

用法：
  python tools/e2e/gen_testdata.py --out tools/e2e/testdata
  python tools/e2e/gen_testdata.py --out <dir> --real-pages <dir>
  python tools/e2e/gen_testdata.py --contract-only tools/e2e/testdata_manifest.json
"""
import argparse
import hashlib
import json
import os
import shutil
import sys

CONTRACT_VERSION = 1
STANDARD_PAGES = 26          # 夹具契约：pages_standard 固定 26 页（原与 Run-Plan pages=26 脱节）
HUGE_PAGES = 3
STRIP_PAGES = 2
LONG_PAGES = 600
STANDARD_SIZE = (1080, 1600)
HUGE_SIZE = (8000, 12000)
STRIP_SIZE = (1200, 16000)
SYNTHETIC_SEED_BASE = 100
HUGE_SEED_BASE = 900
STRIP_SEED_BASE = 700
SR_INPUTS = (
    ("sr_input_1024.png", 1024, 1024, 1),
    ("sr_input_2000x3000.png", 2000, 3000, 2),
    ("sr_input_3000x4000.png", 3000, 4000, 3),
)
DIRS = ("pages_standard", "pages_huge", "pages_strip", "pages_long")


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


def contract_manifest(count_huge, count_long):
    """确定性契约快照：只依赖常量与参数，不含校验和/绝对路径/时间戳。"""
    return {
        "contract_version": CONTRACT_VERSION,
        "generator": "tools/e2e/gen_testdata.py",
        "pages_standard": STANDARD_PAGES,
        "pages_huge": count_huge,
        "pages_strip": STRIP_PAGES,
        "pages_long": count_long,
        "standard_size": list(STANDARD_SIZE),
        "huge_size": list(HUGE_SIZE),
        "strip_size": list(STRIP_SIZE),
        "synthetic_seed_base": SYNTHETIC_SEED_BASE,
        "sr_inputs": [
            {"name": name, "width": w, "height": h, "seed": seed}
            for (name, w, h, seed) in SR_INPUTS
        ],
    }


def write_json(path, obj):
    parent = os.path.dirname(os.path.abspath(path))
    if parent:
        os.makedirs(parent, exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        json.dump(obj, f, ensure_ascii=False, indent=2, sort_keys=True)
        f.write("\n")


def main():
    ap = argparse.ArgumentParser(
        description="Generate deterministic JMComic test fixtures + manifest (E-10).")
    ap.add_argument('--out', default='')
    ap.add_argument('--real-pages', default='')
    ap.add_argument('--count-huge', type=int, default=HUGE_PAGES)
    ap.add_argument('--count-long', type=int, default=LONG_PAGES)
    ap.add_argument('--contract-only', default='',
                    help='只写出确定性契约快照到该路径并退出（不生成图片）')
    args = ap.parse_args()

    if args.contract_only:
        write_json(args.contract_only, contract_manifest(args.count_huge, args.count_long))
        print('contract manifest: %s (pages_standard=%d)' % (args.contract_only, STANDARD_PAGES))
        return 0
    if not args.out:
        ap.error('--out is required unless --contract-only is given')
    if args.count_huge < 0 or args.count_long < 0:
        ap.error('--count-huge / --count-long must be >= 0')

    import numpy as np
    from PIL import Image, ImageDraw

    out = os.path.abspath(args.out)
    os.makedirs(out, exist_ok=True)

    def mk(d):
        p = os.path.join(out, d)
        # 重生成前清空该目录，避免上次遗留的多余页破坏 manifest 契约
        if os.path.isdir(p):
            shutil.rmtree(p)
        os.makedirs(p)
        return p

    real = []
    if args.real_pages:
        if not os.path.isdir(args.real_pages):
            print('ERROR: --real-pages 不是目录: %s' % args.real_pages, file=sys.stderr)
            return 2
        all_real = sorted([f for f in os.listdir(args.real_pages)
                           if f.lower().endswith(('.jpg', '.jpeg', '.png', '.webp'))])
        if len(all_real) < STANDARD_PAGES:
            print('ERROR: --real-pages 只有 %d 页，夹具契约要求 %d 页' %
                  (len(all_real), STANDARD_PAGES), file=sys.stderr)
            return 2
        if len(all_real) > STANDARD_PAGES:
            print('pages_standard: real dir has %d pages, truncated to contract %d' %
                  (len(all_real), STANDARD_PAGES))
        real = all_real[:STANDARD_PAGES]

    def page(w, h, seed):
        rng = np.random.default_rng(seed)
        base = np.zeros((h, w, 3), dtype=np.uint8)
        yy = np.linspace(0, 255, h, dtype=np.float32)[:, None]
        xx = np.linspace(0, 255, w, dtype=np.float32)[None, :]
        base[:, :, 0] = (xx * 0.6 + yy * 0.2).astype(np.uint8)
        base[:, :, 1] = (yy * 0.5 + 30).astype(np.uint8)
        base[:, :, 2] = ((xx + yy) * 0.3).astype(np.uint8)
        img = Image.fromarray(base, 'RGB')
        d = ImageDraw.Draw(img)
        for i in range(24):
            x0 = int(rng.integers(0, max(1, w - 40)))
            y0 = int(rng.integers(0, max(1, h - 40)))
            d.rectangle([x0, y0, x0 + int(w * 0.15), y0 + int(h * 0.02)],
                        fill=(int(rng.integers(0, 256)), int(rng.integers(0, 256)),
                              int(rng.integers(0, 256))))
        return img

    std = mk('pages_standard')
    if real:
        for i, f in enumerate(real):
            ext = os.path.splitext(f)[1].lower()
            dst = os.path.join(std, '%05d%s' % (i + 1, ext))
            shutil.copyfile(os.path.join(args.real_pages, f), dst)
        print('pages_standard: copied %d real pages (contract %d)' % (len(real), STANDARD_PAGES))
    else:
        for i in range(STANDARD_PAGES):
            page(STANDARD_SIZE[0], STANDARD_SIZE[1], SYNTHETIC_SEED_BASE + i).save(
                os.path.join(std, '%05d.jpg' % (i + 1)), quality=85)
        print('pages_standard: generated %d synthetic pages (contract %d)' %
              (STANDARD_PAGES, STANDARD_PAGES))

    huge = mk('pages_huge')
    for i in range(args.count_huge):
        page(HUGE_SIZE[0], HUGE_SIZE[1], HUGE_SEED_BASE + i).save(
            os.path.join(huge, '%05d.jpg' % (i + 1)), quality=80)
    print('pages_huge: %d pages %dx%d' % (args.count_huge, HUGE_SIZE[0], HUGE_SIZE[1]))

    strip = mk('pages_strip')
    for i in range(STRIP_PAGES):
        page(STRIP_SIZE[0], STRIP_SIZE[1], STRIP_SEED_BASE + i).save(
            os.path.join(strip, '%05d.jpg' % (i + 1)), quality=80)
    print('pages_strip: %d pages %dx%d' % (STRIP_PAGES, STRIP_SIZE[0], STRIP_SIZE[1]))

    longp = mk('pages_long')
    src_files = sorted(os.listdir(std))
    if not src_files:
        print('ERROR: pages_standard is empty; cannot build pages_long', file=sys.stderr)
        return 2
    for i in range(args.count_long):
        s = src_files[i % len(src_files)]
        ext = os.path.splitext(s)[1]
        shutil.copyfile(os.path.join(std, s), os.path.join(longp, '%05d%s' % (i + 1, ext)))
    print('pages_long: %d pages' % args.count_long)

    for name, w, h, seed in SR_INPUTS:
        page(w, h, seed).save(os.path.join(out, name))
    print('sr inputs: ' + ', '.join('%s(%dx%d)' % (n, w, h) for n, w, h, _ in SR_INPUTS))

    # ---- manifest.json：契约字段 + 实际产物校验和 ----
    manifest = contract_manifest(args.count_huge, args.count_long)
    manifest['source'] = 'real-pages' if real else 'synthetic'
    counts = {
        'pages_standard': STANDARD_PAGES,
        'pages_huge': args.count_huge,
        'pages_strip': STRIP_PAGES,
        'pages_long': args.count_long,
    }
    manifest['dirs'] = {}
    manifest['files'] = {}
    for d in DIRS:
        dp = os.path.join(out, d)
        names = sorted(f for f in os.listdir(dp) if os.path.isfile(os.path.join(dp, f)))
        if len(names) != counts[d]:
            print('ERROR: %s has %d pages, contract expects %d' %
                  (d, len(names), counts[d]), file=sys.stderr)
            return 2
        total_bytes = 0
        digest = hashlib.sha256()
        for n in names:
            fp = os.path.join(dp, n)
            size = os.path.getsize(fp)
            sha = sha256_file(fp)
            total_bytes += size
            digest.update(('%s\t%d\t%s\n' % (n, size, sha)).encode('utf-8'))
            manifest['files'][d + '/' + n] = {'bytes': size, 'sha256': sha}
        manifest['dirs'][d] = {
            'pages': len(names),
            'bytes': total_bytes,
            'sha256': digest.hexdigest(),
        }
    for name, _w, _h, _seed in SR_INPUTS:
        fp = os.path.join(out, name)
        manifest['files'][name] = {'bytes': os.path.getsize(fp), 'sha256': sha256_file(fp)}
    write_json(os.path.join(out, 'manifest.json'), manifest)
    print('manifest: %s (pages_standard=%d)' % (os.path.join(out, 'manifest.json'), STANDARD_PAGES))
    return 0


if __name__ == '__main__':
    sys.exit(main())
