"""Draws the doliprane logo for the Discord rich presence: assets/discord/doliprane_logo.png (1024 x 1024).

A capsule (half the menu's pink, half white) flying to the right with speed streaks behind it, on the menu's near-black. Drawn at 4x and
scaled down for smooth edges. Upload it to the Discord application as the art asset "logo".
"""
import math
import os

from PIL import Image, ImageDraw, ImageFilter

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, 'assets', 'discord', 'doliprane_logo.png')
S = 4096  # drawn at 4x
PINK = (232, 85, 143, 255)
WHITE = (244, 244, 246, 255)
DARK = (13, 13, 16, 255)
OUTLINE = (8, 8, 10, 255)


def main():
    img = Image.new('RGBA', (S, S), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    # the tile: near-black, rounded, with a soft pink glow in the middle
    d.rounded_rectangle([0, 0, S - 1, S - 1], radius=S // 5, fill=DARK)
    glow = Image.new('RGBA', (S, S), (0, 0, 0, 0))
    ImageDraw.Draw(glow).ellipse([S * 0.18, S * 0.18, S * 0.82, S * 0.82], fill=(232, 85, 143, 70))
    glow = glow.filter(ImageFilter.GaussianBlur(S // 10))
    mask = Image.new('L', (S, S), 0)
    ImageDraw.Draw(mask).rounded_rectangle([0, 0, S - 1, S - 1], radius=S // 5, fill=255)
    img = Image.composite(Image.alpha_composite(img, glow), img, mask)

    # the capsule, along an axis tilted up to the right
    ang = math.radians(-32)
    cx, cy = S * 0.56, S * 0.50
    length, thick = S * 0.56, S * 0.24
    ux, uy = math.cos(ang), math.sin(ang)
    px, py = -uy, ux

    # speed streaks behind it
    streaks = Image.new('RGBA', (S, S), (0, 0, 0, 0))
    sd = ImageDraw.Draw(streaks)
    for k, (off, ln, w, a) in enumerate([(-0.30, 0.42, 0.045, 200), (0.0, 0.55, 0.055, 230), (0.30, 0.38, 0.045, 190), (0.55, 0.22, 0.03, 140)]):
        bx = cx - ux * length * 0.5 + px * thick * off
        by = cy - uy * length * 0.5 + py * thick * off
        ex = bx - ux * S * ln
        ey = by - uy * S * ln
        steps = 40
        for i in range(steps):
            t0, t1 = i / steps, (i + 1) / steps
            col = (232, 85, 143, int(a * (1 - t0) ** 1.4))
            sd.line([bx + (ex - bx) * t0, by + (ey - by) * t0, bx + (ex - bx) * t1, by + (ey - by) * t1], fill=col, width=int(S * w))
    img = Image.composite(Image.alpha_composite(img, streaks), img, mask)

    def capsule_poly(c0, c1, r, n=48):
        # a stadium shape from centre c0 to c1 with radius r
        pts = []
        a0 = math.atan2(c1[1] - c0[1], c1[0] - c0[0])
        for i in range(n + 1):
            a = a0 + math.pi / 2 + math.pi * i / n
            pts.append((c0[0] + math.cos(a) * r, c0[1] + math.sin(a) * r))
        for i in range(n + 1):
            a = a0 - math.pi / 2 + math.pi * i / n
            pts.append((c1[0] + math.cos(a) * r, c1[1] + math.sin(a) * r))
        return pts

    r = thick / 2
    half = length / 2 - r
    a = (cx - ux * half, cy - uy * half)
    b = (cx + ux * half, cy + uy * half)
    pill = Image.new('RGBA', (S, S), (0, 0, 0, 0))
    pd = ImageDraw.Draw(pill)
    # outline, then the two halves, then the seam and a highlight
    pd.polygon(capsule_poly(a, b, r + S * 0.016), fill=OUTLINE)
    left = Image.new('RGBA', (S, S), (0, 0, 0, 0))
    ImageDraw.Draw(left).polygon(capsule_poly(a, b, r), fill=PINK)
    right = Image.new('RGBA', (S, S), (0, 0, 0, 0))
    ImageDraw.Draw(right).polygon(capsule_poly(a, b, r), fill=WHITE)
    side = Image.new('L', (S, S), 0)
    # the half-plane beyond the middle, perpendicular to the axis
    far = S * 2
    ImageDraw.Draw(side).polygon([(cx + px * far, cy + py * far), (cx - px * far, cy - py * far), (cx - px * far + ux * far, cy - py * far + uy * far),
                                  (cx + px * far + ux * far, cy + py * far + uy * far)], fill=255)
    pill = Image.alpha_composite(pill, left)
    pill = Image.composite(right, pill, Image.composite(side, Image.new('L', (S, S), 0), right.split()[3]))
    pd = ImageDraw.Draw(pill)
    pd.line([(cx + px * r, cy + py * r), (cx - px * r, cy - py * r)], fill=OUTLINE, width=int(S * 0.012))
    # highlight along the upper side
    hl = Image.new('RGBA', (S, S), (0, 0, 0, 0))
    h0 = (a[0] + ux * r * 0.2 + px * -r * 0.55, a[1] + uy * r * 0.2 + py * -r * 0.55)
    h1 = (b[0] - ux * r * 0.2 + px * -r * 0.55, b[1] - uy * r * 0.2 + py * -r * 0.55)
    ImageDraw.Draw(hl).line([h0, h1], fill=(255, 255, 255, 90), width=int(r * 0.18))
    hl = hl.filter(ImageFilter.GaussianBlur(S // 90))
    pill = Image.alpha_composite(pill, Image.composite(hl, Image.new('RGBA', (S, S), (0, 0, 0, 0)), pill.split()[3]))
    # a soft shadow under the capsule
    shadow = Image.new('RGBA', (S, S), (0, 0, 0, 0))
    ImageDraw.Draw(shadow).polygon(capsule_poly((a[0] + S * 0.02, a[1] + S * 0.03), (b[0] + S * 0.02, b[1] + S * 0.03), r), fill=(0, 0, 0, 150))
    shadow = shadow.filter(ImageFilter.GaussianBlur(S // 60))
    img = Image.alpha_composite(img, Image.composite(shadow, Image.new('RGBA', (S, S), (0, 0, 0, 0)), mask))
    img = Image.alpha_composite(img, pill)

    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    img.resize((1024, 1024), Image.LANCZOS).save(OUT)
    print('wrote', OUT)


if __name__ == '__main__':
    main()
