#!/usr/bin/env python3
# 產生 boot/uefi/font.h：開機畫面用的點陣字（8 位元 alpha，反鋸齒）
#
# 只在要換字型、字級時才需要重跑；產生的 font.h 進 git，平常建置不需要 Python。
#   python3 os/boot/uefi/tools/gen_font.py [輸出路徑]
# 需要 Pillow，以及兩套字型（Linux 套件 fonts-dejavu-core、fonts-noto-cjk）：
#   ASCII：DejaVu Sans Mono（Bitstream Vera 授權，可自由散佈）
#   「無極」：Noto Serif CJK TC Bold（SIL Open Font License 1.1）
import os
import sys

from PIL import Image, ImageDraw, ImageFont

MONO = "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf"
CJK = "/usr/share/fonts/opentype/noto/NotoSerifCJK-Bold.ttc"

CELL_W, CELL_H, MONO_PX, BASELINE = 9, 18, 15, 14
TITLE = "無極"
TITLE_PX = 96


def cjk_face(size):
    for i in range(16):
        try:
            f = ImageFont.truetype(CJK, size, index=i)
        except OSError:
            break
        if f.getname()[0].endswith("CJK TC"):
            return f
    raise SystemExit("找不到 Noto Serif CJK TC")


def c_array(name, data, per_line=24):
    out = [f"inline constexpr uint8_t {name}[{len(data)}] = {{"]
    for i in range(0, len(data), per_line):
        out.append("    " + ",".join(str(b) for b in data[i:i + per_line]) + ",")
    out.append("};")
    return "\n".join(out)


def main():
    dst = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__), "..", "font.h")

    mono = ImageFont.truetype(MONO, MONO_PX)
    glyphs = bytearray()
    for code in range(0x20, 0x7F):
        img = Image.new("L", (CELL_W, CELL_H), 0)
        ImageDraw.Draw(img).text((0, BASELINE), chr(code), font=mono, fill=255, anchor="ls")
        glyphs += img.tobytes()

    face = cjk_face(TITLE_PX)
    l, t, r, b = face.getbbox(TITLE, anchor="ls")
    tw, th = r - l, b - t
    img = Image.new("L", (tw, th), 0)
    ImageDraw.Draw(img).text((-l, -t), TITLE, font=face, fill=255, anchor="ls")
    title = img.tobytes()

    with open(dst, "w", encoding="utf-8") as f:
        f.write("// 由 boot/uefi/tools/gen_font.py 產生，請勿手改\n")
        f.write("// ASCII：DejaVu Sans Mono（Bitstream Vera 授權）；「無極」：Noto Serif CJK TC Bold（SIL OFL 1.1）\n")
        f.write("#pragma once\n#include <stdint.h>\n\nnamespace loader::font {\n\n")
        f.write(f"constexpr int kCellW = {CELL_W}, kCellH = {CELL_H};      // ASCII 0x20–0x7E，每字 kCellW×kCellH 個 alpha\n")
        f.write(f"constexpr int kTitleW = {tw}, kTitleH = {th};   // 「無極」\n\n")
        f.write(c_array("kAscii", glyphs) + "\n\n")
        f.write(c_array("kTitle", title) + "\n\n")
        f.write("} // namespace loader::font\n")
    print(f"{dst}: ASCII {CELL_W}x{CELL_H}, 無極 {tw}x{th}")


if __name__ == "__main__":
    main()
