# Smooth menu arrows: an anti-aliased rounded triangle and a chevron, white
# (the game tints them) with a black outline. Drawn from a distance field.
import sys, numpy as np
from PIL import Image
out = sys.argv[1]
SS = 4  # extra supersampling on top of the distance-field edge

def seg_dist(px, py, ax, ay, bx, by):
    vx, vy = bx - ax, by - ay
    t = np.clip(((px - ax) * vx + (py - ay) * vy) / (vx * vx + vy * vy), 0, 1)
    return np.hypot(px - ax - t * vx, py - ay - t * vy)

def grid(w, h):
    ys, xs = np.mgrid[0:h * SS, 0:w * SS]
    return (xs + 0.5) / SS, (ys + 0.5) / SS

def shade(d, aa, outline, w, h, ys):
    # d: distance from the shape's centre line / edge (negative inside).
    fill = np.clip(0.5 - d / aa, 0, 1)
    edge = np.clip(0.5 - (d - outline) / aa, 0, 1)
    # a soft top-to-bottom sheen, so the tinted arrow isn't flat
    g = 1.0 - 0.22 * (ys / (h))
    rgb = np.where(fill > 0, g, 0)[..., None] * np.array([1, 1, 1])
    a = edge
    col = rgb * fill[..., None] / np.maximum(a, 1e-6)[..., None]
    img = np.dstack([col, a])
    # box-downsample the supersampling (premultiplied)
    pre = np.dstack([img[..., :3] * img[..., 3:4], img[..., 3:4]])
    pre = pre.reshape(h, SS, w, SS, 4).mean(axis=(1, 3))
    rgbf = pre[..., :3] / np.maximum(pre[..., 3:4], 1e-6)
    return Image.fromarray(np.dstack([rgbf, pre[..., 3:4]]).clip(0, 1).__mul__(255).round().astype(np.uint8), "RGBA")

def triangle(w, h, pad, outline, round_r):
    xs, ys = grid(w, h)
    # right-pointing triangle, shrunk by the rounding radius
    m = pad + outline + round_r
    A, B, C = (m, m), (w - m, h / 2), (m, h - m)
    d = np.minimum(np.minimum(seg_dist(xs, ys, *A, *B), seg_dist(xs, ys, *B, *C)), seg_dist(xs, ys, *C, *A))
    def side(p, q):
        return (q[0] - p[0]) * (ys - p[1]) - (q[1] - p[1]) * (xs - p[0])
    s1, s2, s3 = side(A, B), side(B, C), side(C, A)
    inside = ((s1 >= 0) & (s2 >= 0) & (s3 >= 0)) | ((s1 <= 0) & (s2 <= 0) & (s3 <= 0))
    sd = np.where(inside, -d, d) - round_r
    return shade(sd, 1.2, outline, w, h, ys)

def chevron(w, h, pad, outline, half_thick):
    xs, ys = grid(w, h)
    m = pad + outline + half_thick
    A, B, C = (m, m), (w - m, h / 2), (m, h - m)
    d = np.minimum(seg_dist(xs, ys, *A, *B), seg_dist(xs, ys, *B, *C)) - half_thick
    return shade(d, 1.2, outline, w, h, ys)

r = triangle(64, 96, 2, 9, 5)
r.save(f"{out}/menu_arrow_right.png"); r.transpose(Image.FLIP_LEFT_RIGHT).save(f"{out}/menu_arrow_left.png")
c = chevron(64, 96, 2, 8, 11)
c.save(f"{out}/menu_chevron_right.png"); c.transpose(Image.FLIP_LEFT_RIGHT).save(f"{out}/menu_chevron_left.png")
