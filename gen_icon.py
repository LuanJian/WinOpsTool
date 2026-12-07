#!/usr/bin/env python3
"""生成 WinOpsTool 的应用图标（纯标准库，蓝底白色 IT 字样，32x32）。

用法: python3 gen_icon.py  （在仓库根目录运行，输出 src/app.ico）
"""
import struct
import os

SIZE = 32
BG = (0, 102, 204, 255)      # 企业蓝
FG = (255, 255, 255, 255)    # 白色

img = [BG] * (SIZE * SIZE)
# 四角透明一点，视觉柔和
for cx, cy in [(0, 0), (1, 0), (0, 1), (31, 0), (30, 0), (31, 1),
               (0, 31), (1, 31), (0, 30), (31, 31), (30, 31), (31, 30)]:
    img[cy * SIZE + cx] = (0, 0, 0, 0)

# 3x5 像素字模
GLYPH_I = [0b111, 0b010, 0b010, 0b010, 0b111]
GLYPH_T = [0b111, 0b010, 0b010, 0b010, 0b010]

def stamp(pattern, ox, oy, scale=4):
    for r, row in enumerate(pattern):
        for c in range(3):
            if (row >> (2 - c)) & 1:
                for dy in range(scale):
                    for dx in range(scale):
                        x, y = ox + c * scale + dx, oy + r * scale + dy
                        if 0 <= x < SIZE and 0 <= y < SIZE:
                            img[y * SIZE + x] = FG

stamp(GLYPH_I, 3, 6)    # x: 3..14
stamp(GLYPH_T, 17, 6)   # x: 17..28

# ---- 组装 ICO（单帧 32bpp BMP，自底向上行序）----
rows = b""
for y in range(SIZE - 1, -1, -1):
    for x in range(SIZE):
        r, g, b, a = img[y * SIZE + x]
        rows += struct.pack("<BBBB", b, g, r, a)
and_mask = bytes(SIZE * 4 * SIZE)  # 全 0，透明度由 alpha 通道决定

bih = struct.pack("<IiiHHIIiiII", 40, SIZE, SIZE * 2, 1, 32, 0,
                  len(rows) + len(and_mask), 0, 0, 0, 0)
image = bih + rows + and_mask
entry = struct.pack("<BBBBHHII", SIZE, SIZE, 0, 0, 1, 32, len(image), 6 + 16)
ico = struct.pack("<HHH", 0, 1, 1) + entry + image

out = os.path.join(os.path.dirname(os.path.abspath(__file__)), "src", "app.ico")
with open(out, "wb") as f:
    f.write(ico)
print("图标已生成:", out, f"({len(ico)} bytes)")
