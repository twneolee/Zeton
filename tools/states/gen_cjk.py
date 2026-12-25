#!/usr/bin/env python3
# 產生 tools/states/cjk18.bin：看板上中文說明用的點陣字，18×18、每點 2 位元
#
# 只在要換字型、字級時才需要重跑；產生的檔案進 git，平常建置不需要 Python。zeton-states 只挑用到的字放進開機檔。
#   python3 tools/states/gen_cjk.py
# 需要 Pillow 和 Noto Sans CJK TC（SIL Open Font License 1.1；Linux 套件 fonts-noto-cjk）
# 收 Big5 的符號和常用字（A140–A3BF、A440–C67E）。格式："ZCJK"、u32 字數、u16 字碼[]（由小到大）、點陣[]（每字 81 bytes）
import os
import struct

from PIL import Image, ImageDraw, ImageFont

FONT, PX, BASELINE, SIDE = "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc", 17, 15, 18


def face():
    for i in range(16):
        f = ImageFont.truetype(FONT, PX, index=i)
        if f.getname()[0] == "Noto Sans CJK TC":
            return f
    raise SystemExit("找不到 Noto Sans CJK TC")


def codes():
    out = set("→←↑↓「」『』、。，：；？！（）…—·×÷≤≥≠《》〈〉")
    for hi in range(0xA1, 0xC7):
        for lo in [*range(0x40, 0x7F), *range(0xA1, 0xFF)]:
            b = hi << 8 | lo
            if 0xA140 <= b <= 0xA3BF or 0xA440 <= b <= 0xC67E:
                try:
                    out.add(bytes((hi, lo)).decode("big5"))
                except UnicodeDecodeError:
                    pass
    return sorted(ord(c) for c in out if ord(c) > 0x7F)


def main():
    f, cs, bits = face(), codes(), bytearray()
    for c in cs:
        img = Image.new("L", (SIDE, SIDE), 0)
        ImageDraw.Draw(img).text((SIDE / 2, BASELINE), chr(c), font=f, fill=255, anchor="ms")
        p = img.tobytes()
        for i in range(0, len(p), 4):
            bits.append(sum(((p[i + k] * 3 + 127) // 255) << 2 * k for k in range(4)))
    dst = os.path.join(os.path.dirname(os.path.abspath(__file__)), "cjk18.bin")
    with open(dst, "wb") as o:
        o.write(b"ZCJK" + struct.pack("<I", len(cs)) + struct.pack(f"<{len(cs)}H", *cs) + bits)
    print(dst, len(cs), "字", os.path.getsize(dst), "bytes")


if __name__ == "__main__":
    main()
