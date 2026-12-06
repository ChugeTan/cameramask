"""下载标定用人脸图像（COCO 2017 val，CC BY 4.0）。

用途：YuNet -> MediaPipe 口径标定需要一批“两种检测器都能检出、且姿态各异”的人脸图像。
COCO val2017 的图像许可为 CC BY 4.0（需署名），这里只用于推导标定常数，不随产品分发。

用法：
  python windows_app/tools/fetch_calib_images.py --out <dir> [--count 150] [--seed 20261205]

步骤：
  1) 下载 annotations_trainval2017.zip（约 241 MB），只取 instances_val2017.json
  2) 选出含较大 person 标注框的图像（人脸大概率可见）
  3) 下载对应 val2017 图像，并写出 manifest.json（来源与许可）
"""

import argparse
import json
import os
import random
import sys
import urllib.request
import zipfile

ANNOTATIONS_URL = "http://images.cocodataset.org/annotations/annotations_trainval2017.zip"
IMAGE_BASE = "http://images.cocodataset.org/val2017/"
LICENSE_NOTE = "COCO 2017 val (images.cocodataset.org), CC BY 4.0"


def download(url, dst, timeout=600):
    if os.path.isfile(dst) and os.path.getsize(dst) > 0:
        return dst
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    print("下载 %s ..." % url, flush=True)
    with urllib.request.urlopen(url, timeout=timeout) as resp, open(dst, "wb") as f:
        while True:
            chunk = resp.read(1 << 20)
            if not chunk:
                break
            f.write(chunk)
    return dst


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", required=True)
    ap.add_argument("--count", type=int, default=150)
    ap.add_argument("--seed", type=int, default=20261205)
    ap.add_argument("--min-person-area", type=int, default=30000)
    ap.add_argument("--min-person-width", type=int, default=100)
    ap.add_argument("--cache", default=os.path.join(os.environ.get("TEMP", "."), "coco_cache"))
    args = ap.parse_args()

    os.makedirs(args.out, exist_ok=True)
    os.makedirs(args.cache, exist_ok=True)

    zip_path = os.path.join(args.cache, "annotations_trainval2017.zip")
    download(ANNOTATIONS_URL, zip_path)

    ann_path = os.path.join(args.cache, "instances_val2017.json")
    if not os.path.isfile(ann_path):
        print("解压 instances_val2017.json ...", flush=True)
        with zipfile.ZipFile(zip_path) as z:
            with z.open("annotations/instances_val2017.json") as src, open(ann_path, "wb") as dst:
                while True:
                    chunk = src.read(1 << 20)
                    if not chunk:
                        break
                    dst.write(chunk)

    print("读取标注 ...", flush=True)
    with open(ann_path, "r", encoding="utf-8") as f:
        data = json.load(f)

    person_id = None
    for cat in data["categories"]:
        if cat["name"] == "person":
            person_id = cat["id"]
            break
    if person_id is None:
        raise SystemExit("标注中找不到 person 类别")

    images = {img["id"]: img for img in data["images"]}
    best_area = {}
    best_width = {}
    for ann in data["annotations"]:
        if ann.get("category_id") != person_id or ann.get("iscrowd", 0):
            continue
        x, y, w, h = ann["bbox"]
        area = w * h
        img_id = ann["image_id"]
        if area > best_area.get(img_id, 0):
            best_area[img_id] = area
            best_width[img_id] = w

    candidates = [img_id for img_id, area in best_area.items()
                  if area >= args.min_person_area and best_width.get(img_id, 0) >= args.min_person_width]
    candidates.sort()
    random.Random(args.seed).shuffle(candidates)
    selected = candidates[:args.count]
    print("候选 %d 张，选中 %d 张" % (len(candidates), len(selected)), flush=True)

    manifest = []
    for img_id in selected:
        img = images[img_id]
        name = img["file_name"]
        dst = os.path.join(args.out, name)
        url = IMAGE_BASE + name
        try:
            download(url, dst, timeout=120)
        except Exception as exc:  # noqa: BLE001
            print("下载失败 %s: %s" % (name, exc), flush=True)
            continue
        manifest.append({
            "file": name,
            "coco_image_id": img_id,
            "url": url,
            "width": img.get("width"),
            "height": img.get("height"),
            "license": LICENSE_NOTE,
        })

    manifest_path = os.path.join(args.out, "manifest.json")
    with open(manifest_path, "w", encoding="utf-8") as f:
        json.dump({"license": LICENSE_NOTE, "images": manifest}, f, ensure_ascii=False, indent=2)
    print("已下载 %d 张，manifest: %s" % (len(manifest), manifest_path))
    return 0


if __name__ == "__main__":
    sys.exit(main())
