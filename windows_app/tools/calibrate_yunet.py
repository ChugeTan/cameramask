"""YuNet -> MediaPipe 口径标定工具。

冻结观感依赖“脸宽 = 脸颊到脸颊距离”换算像素/米（spec/visual_spec_v1.md 第 3 节），
因此 YuNet 的包围盒 / 5 点测量必须标定到 MediaPipe 的口径，否则遮蔽尺度会变。

用法：
  python windows_app/tools/calibrate_yunet.py --probe <yunet_probe.exe> --model <onnx>
        --images <dir> [--out <json>] [--report <md>] [--min-face-width 30]

对每张图：
  1) MediaPipe Face Landmarker 计算参考量（与 windows_viewer/tracker.py 定义一致，最多 5 张脸）
  2) 调用 yunet_probe 取 YuNet 原始输出（包围盒 + 5 点 + 分数）
  3) 按中心距离把 YuNet 人脸与 MediaPipe 人脸配对
  4) 稳健拟合标定常数（剔除离群样本），输出残差与相关系数
"""

import argparse
import json
import os
import subprocess
import sys

import numpy as np

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
VIEWER_DIR = os.path.join(ROOT, "windows_viewer")
MODEL_TASK = os.path.join(VIEWER_DIR, "models", "face_landmarker.task")

sys.path.insert(0, VIEWER_DIR)

import cv2  # noqa: E402
import mediapipe as mp  # noqa: E402
from mediapipe.tasks import python as mp_python  # noqa: E402
from mediapipe.tasks.python import vision  # noqa: E402


def make_landmarker(num_faces=5):
    with open(MODEL_TASK, "rb") as f:
        model_bytes = f.read()
    return vision.FaceLandmarker.create_from_options(
        vision.FaceLandmarkerOptions(
            base_options=mp_python.BaseOptions(model_asset_buffer=model_bytes),
            running_mode=vision.RunningMode.IMAGE,
            num_faces=num_faces,
            output_facial_transformation_matrixes=True,
        )
    )


def mediapipe_references(landmarker, image_bgr):
    h, w = image_bgr.shape[:2]
    rgb = np.ascontiguousarray(image_bgr[:, :, ::-1])
    res = landmarker.detect(mp.Image(image_format=mp.ImageFormat.SRGB, data=rgb))
    refs = []
    for idx, lm in enumerate(res.face_landmarks or []):
        pts = np.array([[p.x * w, p.y * h] for p in lm], dtype=np.float32)
        left, right = pts[234], pts[454]
        top, chin = pts[10], pts[152]
        ref = {
            "width_px": float(np.hypot(*(right - left))),
            "height_px": float(np.hypot(*(chin - top))),
            "cx": float((left[0] + right[0]) * 0.5),
            "cy": float((top[1] + chin[1]) * 0.5),
            "yaw": 0.0,
            "pitch": 0.0,
            "roll": 0.0,
        }
        if res.facial_transformation_matrixes and idx < len(res.facial_transformation_matrixes):
            m = np.array(res.facial_transformation_matrixes[idx], dtype=np.float64)
            r = m[:3, :3]
            ref["yaw"] = float(np.arctan2(r[0, 2], r[2, 2]))
            ref["pitch"] = float(-np.arcsin(max(-1.0, min(1.0, r[1, 2]))))
            ref["roll"] = float(np.arctan2(r[1, 0], r[1, 1]))
        refs.append(ref)
    return refs


def yunet_features(raw):
    """与 C++ 检测器一致的中间量。"""
    x, y, w, h = raw["x"], raw["y"], raw["w"], raw["h"]
    k = raw["kps"]
    ex0, ey0, ex1, ey1 = k[0], k[1], k[2], k[3]
    nx, ny = k[4], k[5]
    mx0, my0, mx1, my1 = k[6], k[7], k[8], k[9]
    if ex1 < ex0:
        lx, ly, rx, ry = ex1, ey1, ex0, ey0
    else:
        lx, ly, rx, ry = ex0, ey0, ex1, ey1
    iod = max(1e-3, float(np.hypot(rx - lx, ry - ly)))
    eye_mid_x = (lx + rx) * 0.5
    eye_mid_y = (ly + ry) * 0.5
    mouth_mid_y = (my0 + my1) * 0.5
    d1 = max(1e-3, ny - eye_mid_y)
    d2 = max(1e-3, mouth_mid_y - ny)
    return {
        "bbox_cx": x + w * 0.5,
        "bbox_cy": y + h * 0.5,
        "bbox_w": w,
        "bbox_h": h,
        "iod": iod,
        "roll_raw": float(np.arctan2(ry - ly, rx - lx)),
        "yaw_raw": float(np.arctan2(nx - eye_mid_x, iod)),
        "pitch_ratio": float(d1 / d2),
    }


def robust_fit_through_origin(x, y, iters=4, k=3.0):
    """过原点最小二乘 + 基于 MAD 的离群剔除。返回 (系数, 保留掩码)。"""
    x = np.asarray(x, dtype=np.float64)
    y = np.asarray(y, dtype=np.float64)
    keep = np.ones(x.shape, dtype=bool)
    coef = 0.0
    for _ in range(iters):
        if keep.sum() < 5:
            break
        denom = float((x[keep] ** 2).sum())
        if denom <= 1e-12:
            break
        coef = float((x[keep] * y[keep]).sum() / denom)
        res = np.abs(coef * x - y)
        med = float(np.median(res[keep]))
        mad = float(np.median(np.abs(res[keep] - med))) + 1e-9
        thr = med + k * 1.4826 * mad
        new_keep = res <= thr
        if new_keep.sum() < 5:
            break
        if np.array_equal(new_keep, keep):
            break
        keep = new_keep
    return coef, keep


def robust_fit_line(x, y, iters=4, k=3.0):
    """带截距的稳健线性拟合。返回 (斜率, 截距, 保留掩码)。"""
    x = np.asarray(x, dtype=np.float64)
    y = np.asarray(y, dtype=np.float64)
    keep = np.ones(x.shape, dtype=bool)
    slope, intercept = 0.0, 0.0
    for _ in range(iters):
        if keep.sum() < 5:
            break
        a = np.stack([x[keep], np.ones(int(keep.sum()))], axis=1)
        coef, *_ = np.linalg.lstsq(a, y[keep], rcond=None)
        slope, intercept = float(coef[0]), float(coef[1])
        res = np.abs(slope * x + intercept - y)
        med = float(np.median(res[keep]))
        mad = float(np.median(np.abs(res[keep] - med))) + 1e-9
        thr = med + k * 1.4826 * mad
        new_keep = res <= thr
        if new_keep.sum() < 5 or np.array_equal(new_keep, keep):
            break
        keep = new_keep
    return slope, intercept, keep


def pearson(a, b):
    a = np.asarray(a, dtype=np.float64)
    b = np.asarray(b, dtype=np.float64)
    if a.size < 2:
        return 0.0
    sa, sb = a.std(), b.std()
    if sa <= 1e-12 or sb <= 1e-12:
        return 0.0
    return float(((a - a.mean()) * (b - b.mean())).mean() / (sa * sb))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--probe", required=True)
    ap.add_argument("--model", required=True)
    ap.add_argument("--images", required=True)
    ap.add_argument("--out", default=os.path.join(ROOT, "windows_app", "models",
                                                  "yunet_calibration.json"))
    ap.add_argument("--report", default="")
    ap.add_argument("--score", type=float, default=0.6)
    ap.add_argument("--min-face-width", type=float, default=30.0)
    args = ap.parse_args()

    dump = os.path.join(os.environ.get("TEMP", "."), "yunet_calib_dump.jsonl")
    cmd = [args.probe, "--model", args.model, "--images", args.images, "--out", dump,
           "--score", str(args.score)]
    proc = subprocess.run(cmd, capture_output=True, text=True)
    if proc.returncode != 0:
        print(proc.stdout)
        print(proc.stderr, file=sys.stderr)
        raise SystemExit("yunet_probe 失败")

    rows = []
    with open(dump, "r", encoding="utf-8") as f:
        for line in f:
            line = line.strip()
            if line:
                rows.append(json.loads(line))
    if not rows:
        raise SystemExit("没有可用的探测结果")

    landmarker = make_landmarker()
    samples = []
    stats = {"images": 0, "yunet_any": 0, "mp_any": 0, "paired": 0,
             "rejected_gate": 0, "rejected_small": 0}

    for row in rows:
        stats["images"] += 1
        if row["raw"]:
            stats["yunet_any"] += 1
        path = row["file"]
        raw_bytes = np.fromfile(path, dtype=np.uint8)
        img = cv2.imdecode(raw_bytes, cv2.IMREAD_COLOR)
        if img is None:
            continue
        refs = mediapipe_references(landmarker, img)
        if refs:
            stats["mp_any"] += 1
        if not row["raw"] or not refs:
            continue
        for raw_face in row["raw"]:
            feat = yunet_features(raw_face)
            best = None
            best_dist = 1e18
            for ref in refs:
                dist = float(np.hypot(ref["cx"] - feat["bbox_cx"], ref["cy"] - feat["bbox_cy"]))
                if dist < best_dist:
                    best_dist = dist
                    best = ref
            if best is None:
                continue
            gate = max(feat["bbox_w"], best["width_px"])
            if best_dist > gate:
                stats["rejected_gate"] += 1
                continue
            if best["width_px"] < args.min_face_width:
                stats["rejected_small"] += 1
                continue
            samples.append((os.path.basename(path), best, feat))
            stats["paired"] += 1

    if len(samples) < 10:
        raise SystemExit("配对样本不足（%d），无法拟合；请增加图像或放宽过滤条件" % len(samples))

    refs = [s[1] for s in samples]
    feats = [s[2] for s in samples]

    bbox_w = np.array([f["bbox_w"] for f in feats])
    bbox_h = np.array([f["bbox_h"] for f in feats])
    iod = np.array([f["iod"] for f in feats])
    width_ref = np.array([r["width_px"] for r in refs])
    height_ref = np.array([r["height_px"] for r in refs])
    cx_ref = np.array([r["cx"] for r in refs])
    cy_ref = np.array([r["cy"] for r in refs])
    bbox_cx = np.array([f["bbox_cx"] for f in feats])
    bbox_cy = np.array([f["bbox_cy"] for f in feats])

    # 尺度：单参数稳健拟合（包围盒宽与眼距高度共线，双参数拟合不稳定）。
    width_from_bbox, keep_w = robust_fit_through_origin(bbox_w, width_ref)
    width_from_iod = 0.0
    height_from_bbox, keep_h = robust_fit_through_origin(bbox_h, height_ref)

    # 中心偏移：取比值的中位数（稳健）。
    center_x_offset = float(np.median((cx_ref - bbox_cx) / np.maximum(1e-6, bbox_w)))
    center_y_offset = float(np.median((cy_ref - bbox_cy) / np.maximum(1e-6, bbox_h)))

    roll_raw = np.array([f["roll_raw"] for f in feats])
    yaw_raw = np.array([f["yaw_raw"] for f in feats])
    pitch_ratio = np.array([f["pitch_ratio"] for f in feats])
    roll_ref = np.array([r["roll"] for r in refs])
    yaw_ref = np.array([r["yaw"] for r in refs])
    pitch_ref = np.array([r["pitch"] for r in refs])

    roll_k, keep_roll = robust_fit_through_origin(roll_raw, roll_ref)
    yaw_k, keep_yaw = robust_fit_through_origin(yaw_raw, yaw_ref)
    pitch_gain_signed, pitch_intercept, keep_pitch = robust_fit_line(pitch_ratio, pitch_ref)
    pitch_ratio_neutral = (float(-pitch_intercept / pitch_gain_signed)
                           if abs(pitch_gain_signed) > 1e-9 else float(np.median(pitch_ratio)))

    calibration = {
        "width_from_bbox": width_from_bbox,
        "width_from_iod": width_from_iod,
        "center_x_offset": center_x_offset,
        "center_y_offset": center_y_offset,
        "height_from_bbox": height_from_bbox,
        "yaw_sign": 1.0 if yaw_k >= 0 else -1.0,
        "yaw_gain": abs(yaw_k),
        "pitch_sign": 1.0 if pitch_gain_signed >= 0 else -1.0,
        "pitch_gain": abs(pitch_gain_signed),
        "roll_sign": 1.0 if roll_k >= 0 else -1.0,
        "roll_gain": abs(roll_k),
        "pitch_ratio_neutral": pitch_ratio_neutral,
        "yaw_iod_scale": 1.0,
        "_samples": len(samples),
        "_images": stats["images"],
    }

    width_pred = width_from_bbox * bbox_w
    height_pred = height_from_bbox * bbox_h
    cx_pred = bbox_cx + center_x_offset * bbox_w
    cy_pred = bbox_cy + center_y_offset * bbox_h
    roll_pred = roll_k * roll_raw
    yaw_pred = yaw_k * yaw_raw
    pitch_pred = pitch_gain_signed * (pitch_ratio - pitch_ratio_neutral)

    def stats_fn(err, mask=None):
        err = np.asarray(err, dtype=np.float64)
        if mask is not None:
            err = err[mask]
        return float(np.abs(err).mean()), float(np.abs(err).max())

    residuals = {
        "width_px": stats_fn(width_pred - width_ref, keep_w),
        "height_px": stats_fn(height_pred - height_ref, keep_h),
        "cx_px": stats_fn(cx_pred - cx_ref),
        "cy_px": stats_fn(cy_pred - cy_ref),
        "roll_rad": stats_fn(roll_pred - roll_ref, keep_roll),
        "yaw_rad": stats_fn(yaw_pred - yaw_ref, keep_yaw),
        "pitch_rad": stats_fn(pitch_pred - pitch_ref, keep_pitch),
        "width_rel": stats_fn((width_pred - width_ref) / np.maximum(1e-6, width_ref), keep_w),
    }
    kept = {
        "width": int(keep_w.sum()),
        "height": int(keep_h.sum()),
        "roll": int(keep_roll.sum()),
        "yaw": int(keep_yaw.sum()),
        "pitch": int(keep_pitch.sum()),
    }
    correlations = {
        "roll": pearson(roll_raw, roll_ref),
        "yaw": pearson(yaw_raw, yaw_ref),
        "pitch": pearson(pitch_ratio, pitch_ref),
    }

    os.makedirs(os.path.dirname(args.out), exist_ok=True)
    with open(args.out, "w", encoding="utf-8") as f:
        json.dump(calibration, f, ensure_ascii=False, indent=2)

    print("图像 %d 张（YuNet 有人脸 %d，MediaPipe 有人脸 %d），配对样本 %d 个"
          "（门限剔除 %d，过小剔除 %d）" %
          (stats["images"], stats["yunet_any"], stats["mp_any"], stats["paired"],
           stats["rejected_gate"], stats["rejected_small"]))
    print("标定常数:")
    for k, v in calibration.items():
        print("  %-22s %s" % (k, v))
    print("残差（平均绝对 / 最大绝对，仅统计保留样本）:")
    for k, (m, mx) in residuals.items():
        print("  %-12s %.4f / %.4f" % (k, m, mx))
    print("保留样本数: %s" % kept)
    print("相关系数（5 点特征 vs MediaPipe 姿态）:")
    for k, v in correlations.items():
        print("  %-8s %.3f" % (k, v))
    if len(samples) < 100:
        print("警告：配对样本少于 100，姿态标定仍可能不稳定。")

    if args.report:
        lines = ["# YuNet -> MediaPipe 标定报告", "",
                 "- 图像：%d 张（YuNet 有人脸 %d，MediaPipe 有人脸 %d）"
                 % (stats["images"], stats["yunet_any"], stats["mp_any"]),
                 "- 配对样本：%d 个（门限剔除 %d，过小剔除 %d）"
                 % (stats["paired"], stats["rejected_gate"], stats["rejected_small"]),
                 "- 标定文件：`%s`" % os.path.relpath(args.out, ROOT).replace("\\", "/"),
                 "", "## 标定常数", "", "| 常数 | 值 |", "| --- | --- |"]
        for k, v in calibration.items():
            lines.append("| %s | %s |" % (k, v))
        lines += ["", "## 残差（平均绝对 / 最大绝对，仅统计保留样本）", "",
                  "| 量 | 平均 | 最大 | 保留样本 |", "| --- | --- | --- | --- |"]
        for k, (m, mx) in residuals.items():
            lines.append("| %s | %.4f | %.4f | %s |" % (k, m, mx, kept.get(k.split("_")[0], "-")))
        lines += ["", "## 相关系数（5 点特征 vs MediaPipe 姿态）", "", "| 姿态 | 相关系数 |",
                  "| --- | --- |"]
        for k, v in correlations.items():
            lines.append("| %s | %.3f |" % (k, v))
        if len(samples) < 100:
            lines += ["", "> 配对样本少于 100，姿态标定仍可能不稳定。"]
        with open(args.report, "w", encoding="utf-8") as f:
            f.write("\n".join(lines) + "\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
