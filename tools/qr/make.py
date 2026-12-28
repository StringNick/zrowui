"""make.py GEN DIR: photographs of QR codes, for tools/check_qr.sh. Every code four times: straight, and three times turned, seen from the side, blurred,
lit from one side and grainy. DIR/list has a line for each picture: file, width, height, file of the text in it."""
import math
import os
import random
import subprocess
import sys

from PIL import Image, ImageChops, ImageFilter

GEN, DIR = sys.argv[1:3]
random.seed(7)
W, H = 960, 720
TEXTS = {
    'pair': 'myapp://pair?k=Vd8s9xJq2mB7tYh3&h=studio.local:4817&n=1',
    'num': '0123456789012345',
    'alnum': 'HELLO WORLD-42/7',
    'utf': 'Привет, мир 日本 🎉',
    'v10': 'x7Qp' * 50,
    'v25': 'Lorem ipsum dolor ' * 45,
    'one': 'A',
}


def coeffs(src, dst):
    """The eight numbers of a perspective, from the picture back to the code: what PIL wants."""
    m = []
    for (x, y), (u, v) in zip(dst, src):
        m.append([x, y, 1, 0, 0, 0, -u * x, -u * y, u])
        m.append([0, 0, 0, x, y, 1, -v * x, -v * y, v])
    for c in range(8):
        p = max(range(c, 8), key=lambda r: abs(m[r][c]))
        m[c], m[p] = m[p], m[c]
        for r in range(8):
            if r != c:
                f = m[r][c] / m[c][c]
                m[r] = [a - f * b for a, b in zip(m[r], m[c])]
    return [m[i][8] / m[i][i] for i in range(8)]


def photo(code, i):
    size = random.uniform(.6, .85) * H if i else .8 * H
    angle = [0, random.uniform(-.4, .4), math.pi / 2 + random.uniform(-.3, .3), random.uniform(0, 6.28)][i]
    tilt = [0, .12, .18, .22][i]
    cx, cy = W / 2 + random.uniform(-40, 40), H / 2 + random.uniform(-10, 10)
    if i == 3:
        size *= .8
    quad = []
    for a, b in ((-1, -1), (1, -1), (1, 1), (-1, 1)):
        s = 1 + tilt * (a * .6 + b * .8) * (1 if i % 2 else -1) * .5
        x, y = a * size / 2 * s, b * size / 2 * s
        quad.append((cx + x * math.cos(angle) - y * math.sin(angle), cy + x * math.sin(angle) + y * math.cos(angle)))
    corners = [(0, 0), (code.width, 0), (code.width, code.height), (0, code.height)]
    p = code.transform((W, H), Image.PERSPECTIVE, coeffs(corners, quad), Image.BILINEAR, fillcolor=170)
    if i == 0:
        return p
    p = p.filter(ImageFilter.GaussianBlur([0, .8, 1.0, 1.1][i]))
    light = Image.linear_gradient('L').resize((W, H)).rotate(90 * i).point(lambda v: 90 + v * 165 // 255)
    p = Image.blend(p, ImageChops.multiply(p, light), .8)
    return ImageChops.add(p, Image.effect_noise((W, H), 6 * i), 1, -128)


names = [(n, level) for n in TEXTS for level in 'LMQH']
subprocess.run([GEN, DIR], input='\n'.join(f'{n}{l}|{l}|{TEXTS[n]}' for n, l in names).encode(), check=True)
out = []
for n, l in names:
    with open(f'{DIR}/{n}.txt', 'w') as f:
        f.write(TEXTS[n])
    # The longest text does not fit at the highest level.
    if not os.path.exists(f'{DIR}/{n}{l}.png'):
        continue
    code = Image.open(f'{DIR}/{n}{l}.png').convert('L')
    code = code.resize((code.width * 8, code.height * 8), Image.NEAREST)
    for i in range(4):
        raw = f'{DIR}/{n}{l}{i}.raw'
        with open(raw, 'wb') as f:
            f.write(photo(code, i).tobytes())
        out.append(f'{raw} {W} {H} {DIR}/{n}.txt')
with open(DIR + '/list', 'w') as f:
    f.write('\n'.join(out))
