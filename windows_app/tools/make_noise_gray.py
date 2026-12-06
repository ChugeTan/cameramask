"""把参考实现的噪声纹理灰度固化为原始文件。

原因：参考实现用 cv2.imdecode(..., IMREAD_GRAYSCALE) 读取 fx_digital_noise_01_d.png，
该结果与常规 BGR->灰度（BT.601 / BT.709）都不完全一致（约 30% 像素不同，最大差 14）。
为保证 Windows 端与冻结观感逐像素一致，这里把参考路径解码出的灰度原样写出，
应用直接加载原始灰度，不再自行做色彩转换。

输出格式（.gray）：
  uint32 width（小端）
  uint32 height（小端）
  width * height 字节灰度（行优先）

用法：
  python windows_app/tools/make_noise_gray.py --png <png> --out <gray>
"""

import argparse
import struct
import sys

import cv2
import numpy as np


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--png", required=True)
    ap.add_argument("--out", required=True)
    args = ap.parse_args()

    raw = np.fromfile(args.png, dtype=np.uint8)
    gray = cv2.imdecode(raw, cv2.IMREAD_GRAYSCALE)
    if gray is None:
        raise SystemExit("无法解码: " + args.png)
    if gray.ndim != 2:
        raise SystemExit("期望单通道灰度，得到 %r" % (gray.shape,))

    h, w = gray.shape
    with open(args.out, "wb") as f:
        f.write(struct.pack("<II", w, h))
        f.write(np.ascontiguousarray(gray).tobytes())
    print("写出 %s：%dx%d，共 %d 字节" % (args.out, w, h, 8 + w * h))
    return 0


if __name__ == "__main__":
    sys.exit(main())
