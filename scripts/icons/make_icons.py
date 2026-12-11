# make_icons.py —— 生成 LumenPDF 的应用图标与 PDF 文档图标（液态玻璃，macOS 26 图标规范）。
#   icon.html 是 WebGL2 着色器渲染器：分层玻璃（透光、磨砂、折射、RGB 色散、镜面边光、彩色投影）。
#   本脚本用无头 Chromium 渲染 1024 px 原图（大图 + 小尺寸简化版），再缩放组装成 ICO。
# 依赖：pip install playwright pillow && python -m playwright install chromium
# 用法：python scripts/icons/make_icons.py [--pal 3] [--out app]
#   pal：0 默认蓝 / 1 浅色 / 2 珊瑚红 / 3 深色（当前采用）
# 输出：app/app.ico、app/pdf_file.ico（16 20 24 32 40 48 64 96 128 256；≤40 用简化帧）、app/logo.png（256）
import argparse, asyncio, io, pathlib, struct
from PIL import Image, ImageFilter
from playwright.async_api import async_playwright

HERE = pathlib.Path(__file__).resolve().parent
SIZES = [16, 20, 24, 32, 40, 48, 64, 96, 128, 256]

async def render(queries):
    out = {}
    async with async_playwright() as p:
        b = await p.chromium.launch()
        for key, q in queries.items():
            pg = await b.new_page(viewport={'width': 1024, 'height': 1024})
            await pg.goto(HERE.joinpath('icon.html').as_uri() + '?' + q)
            await pg.wait_for_function("document.title==='done'", timeout=300000)
            el = await pg.query_selector('canvas')
            out[key] = Image.open(io.BytesIO(await el.screenshot(omit_background=True))).convert('RGBA')
            await pg.close()
        await b.close()
    return out

def frames(full, simple, box_full, box_small):
    F, S = full.crop(box_full), simple.crop(box_small)
    res = {}
    for s in SIZES:
        im = (S if s <= 40 else F).resize((s, s), Image.LANCZOS)
        if s <= 48: im = im.filter(ImageFilter.UnsharpMask(radius=0.6, percent=60, threshold=0))
        res[s] = im
    return res

def write_ico(path, fr):
    blobs = []
    for s in SIZES:
        b = io.BytesIO(); fr[s].save(b, 'PNG', optimize=True); blobs.append(b.getvalue())
    head = struct.pack('<HHH', 0, 1, len(SIZES)); off = 6 + 16 * len(SIZES); ent = b''
    for s, bl in zip(SIZES, blobs):
        ent += struct.pack('<BBBBHHII', s % 256, s % 256, 0, 0, 1, 32, len(bl), off); off += len(bl)
    pathlib.Path(path).write_bytes(head + ent + b''.join(blobs))

def main():
    ap = argparse.ArgumentParser(); ap.add_argument('--pal', type=int, default=3)
    ap.add_argument('--out', default=str(HERE.parent.parent / 'app')); a = ap.parse_args()
    q = lambda mode, simple: f'mode={mode}&pal={a.pal}&size=1024&ss={2 if simple else 3}' + ('&simple=1' if simple else '')
    img = asyncio.run(render({'af': q('app', 0), 'as': q('app', 1), 'ff': q('file', 0), 'fs': q('file', 1)}))
    out = pathlib.Path(a.out)
    write_ico(out / 'app.ico', frames(img['af'], img['as'], (60, 60, 964, 964), (84, 84, 940, 940)))
    write_ico(out / 'pdf_file.ico', frames(img['ff'], img['fs'], (40, 40, 984, 984), (56, 56, 968, 968)))
    img['af'].crop((60, 60, 964, 964)).resize((256, 256), Image.LANCZOS).save(out / 'logo.png', optimize=True)
    print('written to', out)

if __name__ == '__main__':
    main()
