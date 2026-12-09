#!/usr/bin/env python
"""Generate deterministic test data for JMComic-qt desktop E2E tests.

Usage: python gen_testdata.py --out tools/e2e/testdata --real-pages <dir>
Creates:
  pages_standard/  26 real manga pages copied from --real-pages (or synthetic fallback)
  pages_huge/      3 pages 8000x12000 (96 MP) JPEG
  pages_strip/     2 pages 1200x16000 long-strip JPEG
  pages_long/      600 pages (cycles pages_standard)
  sr_input_1024.png, sr_input_2000x3000.png, sr_input_3000x4000.png
"""
import argparse, os, shutil, sys

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--out', required=True)
    ap.add_argument('--real-pages', default='')
    ap.add_argument('--count-huge', type=int, default=3)
    ap.add_argument('--count-long', type=int, default=600)
    args = ap.parse_args()

    import numpy as np
    from PIL import Image, ImageDraw

    out = args.out
    def mk(d):
        p = os.path.join(out, d)
        os.makedirs(p, exist_ok=True)
        return p

    std = mk('pages_standard')
    real = []
    if args.real_pages and os.path.isdir(args.real_pages):
        real = sorted([f for f in os.listdir(args.real_pages)
                       if f.lower().endswith(('.jpg', '.jpeg', '.png', '.webp'))])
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

    if real:
        for i, f in enumerate(real):
            ext = os.path.splitext(f)[1].lower()
            dst = os.path.join(std, '%05d%s' % (i + 1, ext))
            shutil.copyfile(os.path.join(args.real_pages, f), dst)
        print('pages_standard: copied %d real pages' % len(real))
    else:
        for i in range(12):
            page(1080, 1600, 100 + i).save(os.path.join(std, '%05d.jpg' % (i + 1)), quality=85)
        print('pages_standard: generated 12 synthetic pages')

    huge = mk('pages_huge')
    for i in range(args.count_huge):
        img = page(8000, 12000, 900 + i)
        img.save(os.path.join(huge, '%05d.jpg' % (i + 1)), quality=80)
    print('pages_huge: %d pages 8000x12000' % args.count_huge)

    strip = mk('pages_strip')
    for i in range(2):
        page(1200, 16000, 700 + i).save(os.path.join(strip, '%05d.jpg' % (i + 1)), quality=80)
    print('pages_strip: 2 pages 1200x16000')

    longp = mk('pages_long')
    src_files = sorted(os.listdir(std))
    for i in range(args.count_long):
        s = src_files[i % len(src_files)]
        ext = os.path.splitext(s)[1]
        shutil.copyfile(os.path.join(std, s), os.path.join(longp, '%05d%s' % (i + 1, ext)))
    print('pages_long: %d pages' % args.count_long)

    page(1024, 1024, 1).save(os.path.join(out, 'sr_input_1024.png'))
    page(2000, 3000, 2).save(os.path.join(out, 'sr_input_2000x3000.png'))
    page(3000, 4000, 3).save(os.path.join(out, 'sr_input_3000x4000.png'))
    print('sr inputs: 1024x1024, 2000x3000, 3000x4000')

if __name__ == '__main__':
    main()
