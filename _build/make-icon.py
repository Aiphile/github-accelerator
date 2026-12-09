# -*- coding: utf-8 -*-
"""生成应用图标（PNG + ICO），纯标准库实现，避开 PowerShell 中文路径编码问题"""
import os
import struct
import zlib

S = 256          # 输出尺寸
SS = 3           # 超采样倍数（抗锯齿）
W = S * SS

# 圆角矩形参数
PAD = 10
RADIUS = 54

# 白色闪电（相对 256 坐标系）
LIGHTNING = [(150, 42), (88, 138), (120, 138), (104, 214), (168, 114), (134, 114)]

BLUE_TOP = (58, 122, 248)
BLUE_BOT = (26, 70, 200)


def inside_round_rect(x, y, left, top, right, bottom, r):
    if x < left or x > right or y < top or y > bottom:
        return False
    # 四个角用圆判断
    if x < left + r and y < top + r:
        return (x - (left + r)) ** 2 + (y - (top + r)) ** 2 <= r * r
    if x > right - r and y < top + r:
        return (x - (right - r)) ** 2 + (y - (top + r)) ** 2 <= r * r
    if x < left + r and y > bottom - r:
        return (x - (left + r)) ** 2 + (y - (bottom - r)) ** 2 <= r * r
    if x > right - r and y > bottom - r:
        return (x - (right - r)) ** 2 + (y - (bottom - r)) ** 2 <= r * r
    return True


def inside_poly(x, y, poly):
    """射线法判断点是否在多边形内"""
    n = len(poly)
    inside = False
    j = n - 1
    for i in range(n):
        xi, yi = poly[i]
        xj, yj = poly[j]
        if ((yi > y) != (yj > y)) and (x < (xj - xi) * (y - yi) / (yj - yi + 1e-12) + xi):
            inside = not inside
        j = i
    return inside


def lerp(a, b, t):
    return a + (b - a) * t


def sample(x, y):
    """返回 (r,g,b,a)"""
    scale = S / W
    # 转换到 256 坐标系
    px = x * scale
    py = y * scale
    if not inside_round_rect(px, py, PAD, PAD, S - PAD, S - PAD, RADIUS):
        return (0, 0, 0, 0)
    if inside_poly(px, py, LIGHTNING):
        return (255, 255, 255, 255)
    t = (px + py) / (2.0 * S)
    return (
        int(lerp(BLUE_TOP[0], BLUE_BOT[0], t)),
        int(lerp(BLUE_TOP[1], BLUE_BOT[1], t)),
        int(lerp(BLUE_TOP[2], BLUE_BOT[2], t)),
        255,
    )


def render():
    rows = []
    for Y in range(S):
        row = bytearray()
        for X in range(S):
            ar = ag = ab = aa = 0
            for sy in range(SS):
                for sx in range(SS):
                    r, g, b, a = sample(X * SS + sx + 0.5, Y * SS + sy + 0.5)
                    # 预乘 alpha 后平均，边缘才不会发黑
                    ar += r * a
                    ag += g * a
                    ab += b * a
                    aa += a
            n = SS * SS
            if aa == 0:
                row += bytes((0, 0, 0, 0))
            else:
                row += bytes((min(255, ar // aa), min(255, ag // aa), min(255, ab // aa), aa // n))
        rows.append(bytes(row))
    return b''.join(rows)


def write_png(path, w, h, rgba):
    def chunk(tag, data):
        return (struct.pack('>I', len(data)) + tag + data
                + struct.pack('>I', zlib.crc32(tag + data) & 0xffffffff))

    raw = b''.join(b'\x00' + rgba[y * w * 4:(y + 1) * w * 4] for y in range(h))
    out = b'\x89PNG\r\n\x1a\n'
    out += chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 6, 0, 0, 0))
    out += chunk(b'IDAT', zlib.compress(raw, 9))
    out += chunk(b'IEND', b'')
    with open(path, 'wb') as f:
        f.write(out)


def write_ico(path, png_path):
    """ICO 内嵌 PNG（Vista+ 支持，单 256x256 条目）"""
    with open(png_path, 'rb') as f:
        png = f.read()
    header = struct.pack('<HHH', 0, 1, 1)
    # width/height 写 0 表示 256
    entry = struct.pack('<BBBBHHII', 0, 0, 0, 0, 1, 32, len(png), 22)
    with open(path, 'wb') as f:
        f.write(header + entry + png)


if __name__ == '__main__':
    base = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    res_dir = os.path.join(base, 'src', 'web')
    png_path = os.path.join(res_dir, 'icon.png')
    ico_path = os.path.join(base, 'app.ico')

    data = render()
    write_png(png_path, S, S, data)
    write_ico(ico_path, png_path)
    print('PNG:', png_path, os.path.getsize(png_path), 'bytes')
    print('ICO:', ico_path, os.path.getsize(ico_path), 'bytes')
