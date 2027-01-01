# Builds the small Pad-Hub controller pictures for the main menu from Pad-Hub's assets.
import sys, math
import numpy as np
from PIL import Image, ImageDraw, ImageFilter
src, out = sys.argv[1], sys.argv[2]
W = 144  # texture width; drawn 24 N64 pixels wide like menu_gamepad.png (96x64)
SS = 4   # supersampling for the drawn overlays

def crop_box(a):
    m = a > 128
    rows = np.where(m.sum(1) > 25)[0]; cols = np.where(m.sum(0) > 25)[0]
    return cols[0], rows[0], cols[-1] + 1, rows[-1] + 1

def save(img, name):
    img.save(f"{out}/{name}.png"); print(name, img.size)

def mask_img(draw_fn, size, box, scale):
    # draw_fn draws in source picture coordinates onto a big RGBA canvas:
    # white is lit (takes the tint), dark stays dark whatever the tint.
    big = Image.new("RGBA", (size[0] * SS, size[1] * SS), (0, 0, 0, 0))
    d = ImageDraw.Draw(big)
    def P(x, y): return ((x - box[0]) * scale * SS, (y - box[1]) * scale * SS)
    draw_fn(d, P, scale * SS)
    return big.resize(size, Image.LANCZOS)

for t in ["xbox360", "xboxone", "ps4", "ps5"]:
    im = Image.open(f"{src}/{t}.png").convert("RGBA")
    a = np.asarray(im)
    box = crop_box(a[:, :, 3])
    # strip specks outside the pad
    im = im.crop(box)
    scale = W / (box[2] - box[0])
    H = round((box[3] - box[1]) * scale)
    size = (W, H)
    base = im.resize(size, Image.LANCZOS)
    arr = np.asarray(im).astype(np.float32)
    rgb = arr[:, :, :3]; alpha = arr[:, :, 3] / 255
    luma = rgb @ np.array([0.299, 0.587, 0.114])
    sat = rgb.max(2) - rgb.min(2)
    # The white plastic: bright, grey-free pixels. Soft edge from luma 150 to 185.
    body = np.clip((luma - 150) / 35, 0, 1) * np.clip((40 - sat) / 20, 0, 1) * alpha
    # Keep the shading: the body layer's colour is the picture's brightness stretched so
    # pure white stays white and the shaded parts stay a little darker.
    shade = np.clip((luma - 120) / 115, 0, 1) ** 1.2 * 255
    bl = np.dstack([shade, shade, shade, body * 255]).astype(np.uint8)
    bodyimg = Image.fromarray(bl, "RGBA").resize(size, Image.LANCZOS)
    save(base, f"padhub_{t}")
    save(bodyimg, f"padhub_{t}_body")
    if t == "ps4":
        def f(d, P, s):
            x0, y0 = P(456, 151); x1, y1 = P(694, 167)
            d.rounded_rectangle([x0 - 14 * s, y0 - 12 * s, x1 + 14 * s, y1 + 12 * s], radius=20 * s, fill=(25, 25, 30, 255))
            d.rounded_rectangle([x0 - 4 * s, y0 - 2 * s, x1 + 4 * s, y1 + 2 * s], radius=10 * s, fill=(255, 255, 255, 255))
        save(mask_img(f, size, box, scale), "padhub_ps4_led")
    if t == "ps5":
        def f(d, P, s):
            for q in ([(340,124),(392,124),(416,328),(364,328)], [(760,124),(812,124),(788,328),(736,328)]):
                d.polygon([P(*p) for p in q], fill=(25, 25, 30, 255))
            for q in ([(356,136),(378,136),(400,316),(378,316)], [(774,136),(796,136),(774,316),(752,316)]):
                d.polygon([P(*p) for p in q], fill=(255, 255, 255, 255))
        save(mask_img(f, size, box, scale), "padhub_ps5_led")
    if t == "xbox360":
        # Ring of light around the guide button: quadrant 1 top-left, 2 top-right,
        # 3 bottom-left, 4 bottom-right. Drawn a bit bigger than the real ring so it reads at menu size.
        cx, cy, r0, r1 = 573, 277, 44, 92
        starts = [180, 270, 90, 0]
        for q in range(4):
            def f(d, P, s, q=q):
                a0, a1 = starts[q] + 8, starts[q] + 82
                X, Y = P(cx, cy)
                d.pieslice([X - r1 * s, Y - r1 * s, X + r1 * s, Y + r1 * s], a0, a1, fill=(255, 255, 255, 255))
                d.ellipse([X - r0 * s, Y - r0 * s, X + r0 * s, Y + r0 * s], fill=(0, 0, 0, 0))
            save(mask_img(f, size, box, scale), f"padhub_xbox360_q{q + 1}")
