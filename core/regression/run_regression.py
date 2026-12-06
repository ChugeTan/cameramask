"""离线视频回归：共享 C++ 核心 vs windows_viewer 参考实现。

用法：
  python core/regression/run_regression.py --build-dir <CMake 构建目录>
        [--data-dir <目录>] [--report <md 路径>] [--images-dir <目录>]
        [--video <mp4>] [--max-frames N]

步骤：
  1) 准备数据：合成帧（或真实视频）+ 原始检测 + Python 滤波后的面部状态
     + 噪声纹理（灰度原始）+ 冻结参数文件
  2) 参考实现渲染（windows_viewer/effect.py + postfx.py，不改动其代码）
  3) C++ 核心渲染：注入状态模式（与参考完全相同的面部状态）与检测模式（核心内部关联+滤波）
  4) 对比：参数一致性、滤波一致性、粒子数量、遮蔽范围与像素统计、确定性、后期一致性
  5) 输出报告与并排对比图

说明：粒子随机序列由各自实现产生，因此不要求逐帧像素一致；
对比的是粒子数量、遮蔽范围与像素级统计。
"""

import argparse
import json
import os
import shutil
import subprocess
import sys
import time

import cv2
import numpy as np

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
VIEWER_DIR = os.path.join(ROOT, "windows_viewer")
SPEC_DIR = os.path.join(ROOT, "spec")
NOISE_PNG = os.path.join(VIEWER_DIR, "assets", "fx_digital_noise_01_d.png")
DEFAULT_PARAMS = os.path.join(SPEC_DIR, "default_params.json")

sys.path.insert(0, VIEWER_DIR)

from params import EffectParams  # noqa: E402
from effect import CameraMaskEffect  # noqa: E402
from postfx import apply_postfx  # noqa: E402
from tracker import FaceState, OneEuro  # noqa: E402

FILTER_SPEC = {
    "cx": (1.5, 0.02),
    "cy": (1.5, 0.02),
    "w": (1.0, 0.01),
    "yaw": (1.0, 0.02),
    "pitch": (1.0, 0.02),
    "roll": (1.0, 0.02),
}


# ---------------------------------------------------------------- 数据准备


def load_params(path=DEFAULT_PARAMS):
    with open(path, "r", encoding="utf-8") as f:
        data = json.load(f)
    return data["params"] if "params" in data else data


def write_jsonl(path, rows):
    with open(path, "w", encoding="utf-8") as f:
        for row in rows:
            f.write(json.dumps(row, ensure_ascii=False) + "\n")


def read_jsonl(path):
    rows = []
    with open(path, "r", encoding="utf-8") as f:
        for line in f:
            line = line.strip()
            if line:
                rows.append(json.loads(line))
    return rows


def write_noise(out_dir):
    raw = np.fromfile(NOISE_PNG, dtype=np.uint8)
    gray = cv2.imdecode(raw, cv2.IMREAD_GRAYSCALE)
    if gray is None:
        raise RuntimeError("无法解码噪声纹理: " + NOISE_PNG)
    path = os.path.join(out_dir, "noise.gray")
    with open(path, "wb") as f:
        f.write(gray.tobytes())
    return path, gray.shape[1], gray.shape[0]


def synthetic_face(i, w, h, fps):
    t = i / float(fps)
    cx = w * 0.5 + 18.0 * np.sin(t * 1.3)
    cy = h * 0.5 + 10.0 * np.sin(t * 0.9 + 0.5)
    width = 120.0 + 10.0 * np.sin(t * 0.7)
    yaw = 0.40 * np.sin(t * 1.1)
    pitch = 0.15 * np.sin(t * 0.8 + 1.0)
    roll = 0.10 * np.sin(t * 0.6 + 2.0)
    return cx, cy, width, width * 1.33, yaw, pitch, roll


def make_synthetic(out_dir, width, height, frames, fps, seed):
    rng = np.random.default_rng(seed)
    yy, xx = np.mgrid[0:height, 0:width].astype(np.float32)
    buf = np.zeros((frames, height, width, 3), dtype=np.uint8)
    det_rows = []
    lost_from, lost_to = int(frames * 0.66), int(frames * 0.66) + 5  # 5 帧丢失（不超过关联上限）

    for i in range(frames):
        t = i / float(fps)
        cx, cy, fw, fh, yaw, pitch, roll = synthetic_face(i, width, height, fps)
        base = (xx * 0.35 + yy * 0.2 + i * 1.5) % 255.0
        frame = np.stack([base * 0.6, base * 0.8, base], axis=-1)
        # 头部椭圆（给遮蔽一个可辨认的目标）
        nx = (xx - cx) / (fw * 0.5)
        ny = (yy - cy) / (fh * 0.5)
        head = (nx * nx + ny * ny) <= 1.0
        frame[head] = frame[head] * 0.5 + np.array([40.0, 90.0, 160.0], dtype=np.float32)
        # 竖条纹：让位移可见
        stripes = (((xx // 6).astype(np.int32) + i) % 2) * 40.0
        frame[..., 1] += stripes
        buf[i] = np.clip(frame, 0, 255).astype(np.uint8)

        if lost_from <= i < lost_to:
            det_rows.append({"t": t, "dt": 1.0 / fps, "faces": []})
            continue
        det = {
            "found": True,
            "cx": float(cx + rng.normal(0.0, 0.8)),
            "cy": float(cy + rng.normal(0.0, 0.8)),
            "width_px": float(fw + rng.normal(0.0, 0.8)),
            "height_px": float(fh),
            "yaw": float(yaw + rng.normal(0.0, 0.01)),
            "pitch": float(pitch + rng.normal(0.0, 0.01)),
            "roll": float(roll + rng.normal(0.0, 0.01)),
            "score": 1.0,
        }
        det_rows.append({"t": t, "dt": 1.0 / fps, "faces": [det]})

    frames_path = os.path.join(out_dir, "frames.raw")
    with open(frames_path, "wb") as f:
        f.write(buf.tobytes())
    return frames_path, det_rows


def make_from_video(out_dir, video, width, max_frames):
    """用 MediaPipe 从真实视频提取原始检测（与 tracker.py 相同的几何定义）。"""
    import mediapipe as mp
    from mediapipe.tasks import python as mp_python
    from mediapipe.tasks.python import vision

    model_path = os.path.join(VIEWER_DIR, "models", "face_landmarker.task")
    with open(model_path, "rb") as f:
        model_bytes = f.read()
    options = vision.FaceLandmarkerOptions(
        base_options=mp_python.BaseOptions(model_asset_buffer=model_bytes),
        running_mode=vision.RunningMode.VIDEO,
        num_faces=1,
        output_facial_transformation_matrixes=True,
    )
    landmarker = vision.FaceLandmarker.create_from_options(options)

    cap = cv2.VideoCapture(video)
    if not cap.isOpened():
        raise RuntimeError("无法打开视频: " + video)
    src_fps = cap.get(cv2.CAP_PROP_FPS) or 30.0
    frames = []
    det_rows = []
    last_ts = 0
    i = 0
    while True:
        ok, frame = cap.read()
        if not ok:
            break
        if max_frames > 0 and i >= max_frames:
            break
        h, w = frame.shape[:2]
        if w > width:
            scale = width / float(w)
            frame = cv2.resize(frame, (width, int(round(h * scale))), interpolation=cv2.INTER_AREA)
        h, w = frame.shape[:2]
        frames.append(frame)
        rgb = np.ascontiguousarray(frame[:, :, ::-1])
        image = mp.Image(image_format=mp.ImageFormat.SRGB, data=rgb)
        ts_ms = int(i * 1000.0 / src_fps)
        if ts_ms <= last_ts:
            ts_ms = last_ts + 1
        last_ts = ts_ms
        result = landmarker.detect_for_video(image, ts_ms)
        faces = []
        if result.face_landmarks:
            lm = result.face_landmarks[0]
            pts = np.array([[p.x * w, p.y * h] for p in lm], dtype=np.float32)
            left, right = pts[234], pts[454]
            top, chin = pts[10], pts[152]
            det = {
                "found": True,
                "cx": float((left[0] + right[0]) * 0.5),
                "cy": float((top[1] + chin[1]) * 0.5),
                "width_px": float(np.hypot(*(right - left))),
                "height_px": float(np.hypot(*(chin - top))),
                "yaw": 0.0,
                "pitch": 0.0,
                "roll": 0.0,
                "score": 1.0,
            }
            if result.facial_transformation_matrixes:
                m = np.array(result.facial_transformation_matrixes[0], dtype=np.float64)
                r = m[:3, :3]
                det["yaw"] = float(np.arctan2(r[0, 2], r[2, 2]))
                det["pitch"] = float(-np.arcsin(max(-1.0, min(1.0, r[1, 2]))))
                det["roll"] = float(np.arctan2(r[1, 0], r[1, 1]))
            faces.append(det)
        det_rows.append({"t": i / src_fps, "dt": 1.0 / src_fps, "faces": faces})
        i += 1
    cap.release()
    if not frames:
        raise RuntimeError("视频没有可读帧: " + video)

    height = frames[0].shape[0]
    width = frames[0].shape[1]
    buf = np.stack(frames, axis=0)
    frames_path = os.path.join(out_dir, "frames.raw")
    with open(frames_path, "wb") as f:
        f.write(buf.tobytes())
    return frames_path, det_rows, width, height, src_fps


def filter_faces(det_rows, face_width_m):
    """与 tracker.py 相同的 One Euro 滤波，输出注入用的面部状态。"""
    filters = {k: OneEuro(*v) for k, v in FILTER_SPEC.items()}
    rows = []
    for row in det_rows:
        t = row["t"]
        out = []
        for det in row["faces"]:
            if not det.get("found", True) or det["width_px"] <= 0:
                continue
            cx = float(filters["cx"](det["cx"], t))
            cy = float(filters["cy"](det["cy"], t))
            width = float(filters["w"](det["width_px"], t))
            out.append({
                "track_id": 1,
                "found": True,
                "cx": cx,
                "cy": cy,
                "width_px": width,
                "height_px": float(det["height_px"]),
                "yaw": float(filters["yaw"](det["yaw"], t)),
                "pitch": float(filters["pitch"](det["pitch"], t)),
                "roll": float(filters["roll"](det["roll"], t)),
                "px_per_m": width / max(face_width_m, 1e-6),
            })
        rows.append({"t": t, "dt": row["dt"], "faces": out})
    return rows


# ---------------------------------------------------------------- 统计


def luma(img):
    return 0.114 * img[..., 0].astype(np.float32) + 0.587 * img[..., 1].astype(np.float32) + \
        0.299 * img[..., 2].astype(np.float32)


def frame_stats(i, t, dt, src, out, region, e0_particles, e1_particles):
    x0, y0, x1, y1 = region
    has_region = x1 > x0 and y1 > y0
    stat = {
        "i": i,
        "t": t,
        "dt": dt,
        "e0_particles": e0_particles,
        "e1_particles": e1_particles,
        "e0_quads": -1,  # 参考实现不暴露绘制四边形数量
        "e1_quads": -1,
        "region": [x0, y0, x1, y1],
        "region_area": int(max(0, x1 - x0) * max(0, y1 - y0)),
        "cover_area": -1.0,
        "mean_disp": -1.0,
        "max_disp": -1.0,
        "mean_luma_src_region": 0.0,
        "mean_luma_out_region": 0.0,
        "mean_abs_diff_region": 0.0,
        "max_abs_diff_region": 0.0,
        "mean_abs_diff_outside": 0.0,
        "darkened_fraction": 0.0,
    }
    diff = np.abs(out.astype(np.int16) - src.astype(np.int16)).astype(np.float32).mean(axis=2)
    if has_region:
        sub_src = src[y0:y1, x0:x1]
        sub_out = out[y0:y1, x0:x1]
        ls = luma(sub_src)
        lo = luma(sub_out)
        stat["mean_luma_src_region"] = float(ls.mean())
        stat["mean_luma_out_region"] = float(lo.mean())
        d = diff[y0:y1, x0:x1]
        stat["mean_abs_diff_region"] = float(d.mean())
        stat["max_abs_diff_region"] = float(d.max())
        stat["darkened_fraction"] = float((lo < ls - 8.0).mean())
        mask = np.ones(diff.shape, dtype=bool)
        mask[y0:y1, x0:x1] = False
        if mask.any():
            stat["mean_abs_diff_outside"] = float(diff[mask].mean())
    else:
        stat["mean_abs_diff_outside"] = float(diff.mean())
    return stat


def read_frames(path, width, height, count):
    raw = np.fromfile(path, dtype=np.uint8)
    need = width * height * 3 * count
    if raw.size < need:
        raise RuntimeError("帧数据不足: %s" % path)
    return raw[:need].reshape(count, height, width, 3)


# ---------------------------------------------------------------- 参考实现


def run_reference(data_dir, out_frames, out_stats, postfx=False):
    meta = json.load(open(os.path.join(data_dir, "meta.json"), "r", encoding="utf-8"))
    params_dict = load_params(os.path.join(data_dir, "params.json"))
    params = EffectParams.from_json(json.dumps(params_dict, ensure_ascii=False))
    frames = read_frames(os.path.join(data_dir, "frames.raw"), meta["width"], meta["height"],
                         meta["frames"])
    face_rows = read_jsonl(os.path.join(data_dir, "faces_py.jsonl"))
    effect = CameraMaskEffect(params, NOISE_PNG)

    stats = []
    with open(out_frames, "wb") as f:
        for i in range(meta["frames"]):
            row = face_rows[i]
            face = FaceState()
            if row["faces"]:
                d = row["faces"][0]
                face.found = True
                face.cx = d["cx"]
                face.cy = d["cy"]
                face.width_px = d["width_px"]
                face.height_px = d["height_px"]
                face.yaw = d["yaw"]
                face.pitch = d["pitch"]
                face.roll = d["roll"]
                face.px_per_m = d["px_per_m"]
            effect.step(row["dt"])
            out = effect.render(frames[i], face)
            if postfx:
                out = apply_postfx(out, params, row["t"])
            f.write(np.ascontiguousarray(out).tobytes())
            region = effect.region if effect.region else (0, 0, 0, 0)
            stats.append(frame_stats(i, row["t"], row["dt"], frames[i], out, region,
                                     len(effect.e0.particles), len(effect.e1.particles)))
    write_jsonl(out_stats, stats)
    return stats


# ---------------------------------------------------------------- C++ 核心


def run_core(build_dir, data_dir, out_frames, out_stats, faces=None, detections=None,
             out_faces=None, out_params=None, postfx=False, seed=20261205):
    exe = os.path.join(build_dir, "cm_regress.exe")
    if not os.path.isfile(exe):
        raise RuntimeError("找不到 cm_regress.exe: " + exe)
    meta = json.load(open(os.path.join(data_dir, "meta.json"), "r", encoding="utf-8"))
    cmd = [
        exe,
        "--frames", os.path.join(data_dir, "frames.raw"),
        "--width", str(meta["width"]),
        "--height", str(meta["height"]),
        "--noise", os.path.join(data_dir, "noise.gray"),
        "--noise-w", str(meta["noise_w"]),
        "--noise-h", str(meta["noise_h"]),
        "--params", os.path.join(data_dir, "params.json"),
        "--out-frames", out_frames,
        "--out-stats", out_stats,
        "--seed", str(seed),
    ]
    if faces:
        cmd += ["--faces", faces]
    if detections:
        cmd += ["--detections", detections]
    if out_faces:
        cmd += ["--out-faces", out_faces]
    if out_params:
        cmd += ["--out-params", out_params]
    if postfx:
        cmd += ["--postfx"]
    proc = subprocess.run(cmd, capture_output=True, text=True)
    if proc.returncode != 0:
        raise RuntimeError("cm_regress 失败 (%d): %s%s" % (proc.returncode, proc.stdout, proc.stderr))
    return read_jsonl(out_stats)


# ---------------------------------------------------------------- 对比


class Checks:
    def __init__(self):
        self.rows = []

    def add(self, name, ok, detail):
        self.rows.append({"name": name, "ok": bool(ok), "detail": detail})
        print("[%s] %s — %s" % ("PASS" if ok else "FAIL", name, detail))


def region_iou(a, b):
    ax0, ay0, ax1, ay1 = a
    bx0, by0, bx1, by1 = b
    ix0, iy0 = max(ax0, bx0), max(ay0, by0)
    ix1, iy1 = min(ax1, bx1), min(ay1, by1)
    inter = max(0, ix1 - ix0) * max(0, iy1 - iy0)
    area_a = max(0, ax1 - ax0) * max(0, ay1 - ay0)
    area_b = max(0, bx1 - bx0) * max(0, by1 - by0)
    union = area_a + area_b - inter
    return 1.0 if union == 0 else inter / float(union)


def _values_close(a, b, tol=1e-6):
    if isinstance(a, list) and isinstance(b, list):
        if len(a) != len(b):
            return False
        return all(_values_close(x, y, tol) for x, y in zip(a, b))
    if isinstance(a, bool) or isinstance(b, bool):
        return bool(a) == bool(b)
    if isinstance(a, (int, float)) and isinstance(b, (int, float)):
        return abs(float(a) - float(b)) <= tol
    return a == b


def compare_stats(ref, core, checks, prefix, faces_py, params, tol_iou=0.6, tol_center=0.30,
                  tol_area_mean=0.20, tol_e0_mean=0.25, tol_e1_mean=0.08,
                  tol_diff_mean=0.20, tol_dark_mean=0.03, tol_diff_px=0.30, tol_dark_px=0.10):
    n = min(len(ref), len(core))
    mask_frames = [i for i in range(n) if ref[i]["region_area"] > 0 and core[i]["region_area"] > 0]
    if not mask_frames:
        checks.add(prefix + "存在遮蔽帧", False, "参考与核心都没有产生遮蔽")
        return {}

    def mean(rows, key, frames):
        vals = [rows[i][key] for i in frames]
        return float(np.mean(vals)) if vals else 0.0

    # 1) 出生阶段：寿命下限之前不会死粒子，粒子数必须逐帧一致
    early_e0 = [i for i in range(n) if ref[i]["t"] < params["e0_life_min"]]
    early_e1 = [i for i in range(n) if ref[i]["t"] < params["e1_life_min"]]
    early_ok = (all(ref[i]["e0_particles"] == core[i]["e0_particles"] for i in early_e0) and
                all(ref[i]["e1_particles"] == core[i]["e1_particles"] for i in early_e1))
    checks.add(prefix + "出生阶段粒子数逐帧一致", early_ok,
               "e0 前 %d 帧、e1 前 %d 帧（寿命下限之前无死亡）" % (len(early_e0), len(early_e1)))

    # 2) 稳态粒子数：寿命随机，只比较均值与上限
    mature = [i for i in mask_frames if ref[i]["t"] >= 2.0] or mask_frames
    ref_e0 = mean(ref, "e0_particles", mature)
    core_e0 = mean(core, "e0_particles", mature)
    ref_e1 = mean(ref, "e1_particles", mature)
    core_e1 = mean(core, "e1_particles", mature)
    dev_e0 = abs(core_e0 - ref_e0) / max(1.0, ref_e0)
    dev_e1 = abs(core_e1 - ref_e1) / max(1.0, ref_e1)
    cap_ok = (max(core[i]["e0_particles"] for i in range(n)) <= params["e0_max_particles"] and
              max(core[i]["e1_particles"] for i in range(n)) <= params["e1_max_particles"])
    checks.add(prefix + "稳态粒子数均值", dev_e0 <= tol_e0_mean and dev_e1 <= tol_e1_mean and cap_ok,
               "e0 参考=%.2f 核心=%.2f（偏差 %.3f，容差 %.2f）；"
               "e1 参考=%.2f 核心=%.2f（偏差 %.3f，容差 %.2f）；未超上限=%s" %
               (ref_e0, core_e0, dev_e0, tol_e0_mean, ref_e1, core_e1, dev_e1, tol_e1_mean, cap_ok))

    # 3) 遮蔽范围：覆盖面部中心、限制在头部量级、两者中心接近
    ppm_of = {}
    for i in mask_frames:
        if faces_py[i]["faces"]:
            f = faces_py[i]["faces"][0]
            ppm_of[i] = (f["cx"], f["cy"], f["px_per_m"])
    covered = {"ref": 0, "core": 0, "ref_mature": 0, "core_mature": 0}
    mature_total = 0
    within_head = True
    max_offset_ratio = 0.0
    for i in mask_frames:
        if i not in ppm_of:
            continue
        cx, cy, ppm = ppm_of[i]
        is_mature = ref[i]["t"] >= 2.0
        if is_mature:
            mature_total += 1
        for rows, key in ((ref, "ref"), (core, "core")):
            x0, y0, x1, y1 = rows[i]["region"]
            if x0 <= cx <= x1 and y0 <= cy <= y1:
                covered[key] += 1
                if is_mature:
                    covered[key + "_mature"] += 1
            limit = 0.32 * ppm * 1.3 + 8
            if (x1 - x0) > limit or (y1 - y0) > limit:
                within_head = False
            down_limit = ((0.5 * params["e0_box_y"] - params["head_offset_y"]) * ppm * 1.3 +
                         params["e0_size_max"] * params["e0_size_scale"] * ppm * 1.3 + 8)
            if (y1 - cy) > down_limit:
                within_head = False
        if is_mature:
            rx = (ref[i]["region"][0] + ref[i]["region"][2]) * 0.5
            ry = (ref[i]["region"][1] + ref[i]["region"][3]) * 0.5
            qx = (core[i]["region"][0] + core[i]["region"][2]) * 0.5
            qy = (core[i]["region"][1] + core[i]["region"][3]) * 0.5
            max_offset_ratio = max(max_offset_ratio, float(np.hypot(rx - qx, ry - qy)) / ppm)
    total_px = max(1, len(ppm_of))
    mature_total = max(1, mature_total)
    cover_ok = (covered["ref_mature"] == mature_total and covered["core_mature"] == mature_total and
                covered["ref"] >= 0.9 * total_px and covered["core"] >= 0.9 * total_px)
    checks.add(prefix + "遮蔽覆盖面部中心", cover_ok,
               "稳态帧 参考 %d/%d、核心 %d/%d；全部遮蔽帧 参考 %d/%d、核心 %d/%d"
               "（早期帧粒子少且发射器 1 alpha≈0，包围盒可能不跨过中心）" %
               (covered["ref_mature"], mature_total, covered["core_mature"], mature_total,
                covered["ref"], total_px, covered["core"], total_px))
    checks.add(prefix + "遮蔽限制在头部范围", within_head,
               "包围盒不超过 0.32 m×1.3 量级，且向下不超过下巴附近")
    checks.add(prefix + "遮蔽中心偏差", max_offset_ratio <= tol_center,
               "最大中心偏差=%.3f 脸宽（容差 %.2f）" % (max_offset_ratio, tol_center))

    ious = [region_iou(ref[i]["region"], core[i]["region"]) for i in mature]
    min_iou = min(ious) if ious else 1.0
    checks.add(prefix + "遮蔽范围 IoU（稳态帧）", min_iou >= tol_iou,
               "最小 IoU=%.3f（容差 %.2f，%d 帧）" % (min_iou, tol_iou, len(mature)))

    # 4) 面积与像素统计
    ref_area = mean(ref, "region_area", mature)
    core_area = mean(core, "region_area", mature)
    area_dev = abs(core_area - ref_area) / max(1.0, ref_area)
    checks.add(prefix + "遮蔽面积均值", area_dev <= tol_area_mean,
               "参考=%.1f 核心=%.1f 相对偏差=%.3f（容差 %.2f）" %
               (ref_area, core_area, area_dev, tol_area_mean))

    ref_diff = mean(ref, "mean_abs_diff_region", mature)
    core_diff = mean(core, "mean_abs_diff_region", mature)
    diff_mean_dev = abs(core_diff - ref_diff) / max(1e-6, ref_diff)
    px_dev = max([abs(core[i]["mean_abs_diff_region"] - ref[i]["mean_abs_diff_region"]) /
                  ref[i]["mean_abs_diff_region"] for i in mature
                  if ref[i]["mean_abs_diff_region"] > 2.0] or [0.0])
    checks.add(prefix + "遮蔽区像素变化量", diff_mean_dev <= tol_diff_mean and px_dev <= tol_diff_px,
               "均值 参考=%.2f 核心=%.2f（偏差 %.3f，容差 %.2f）；逐帧最大偏差=%.3f（容差 %.2f）" %
               (ref_diff, core_diff, diff_mean_dev, tol_diff_mean, px_dev, tol_diff_px))

    ref_dark = mean(ref, "darkened_fraction", mature)
    core_dark = mean(core, "darkened_fraction", mature)
    dark_mean_dev = abs(core_dark - ref_dark)
    dark_px_dev = max([abs(core[i]["darkened_fraction"] - ref[i]["darkened_fraction"])
                       for i in mature if ref[i]["darkened_fraction"] > 0.02] or [0.0])
    checks.add(prefix + "压暗像素占比", dark_mean_dev <= tol_dark_mean and dark_px_dev <= tol_dark_px,
               "均值 参考=%.3f 核心=%.3f（偏差 %.3f，容差 %.2f）；逐帧最大偏差=%.3f（容差 %.2f）" %
               (ref_dark, core_dark, dark_mean_dev, tol_dark_mean, dark_px_dev, tol_dark_px))

    outside_ref = max(ref[i]["mean_abs_diff_outside"] for i in range(n))
    outside_core = max(core[i]["mean_abs_diff_outside"] for i in range(n))
    checks.add(prefix + "遮蔽区外无改动", outside_ref == 0.0 and outside_core == 0.0,
               "参考=%.6g 核心=%.6g" % (outside_ref, outside_core))

    eff_ref = min(ref[i]["darkened_fraction"] for i in mask_frames)
    eff_core = min(core[i]["darkened_fraction"] for i in mask_frames)
    checks.add(prefix + "遮蔽确实生效", eff_ref > 0.01 and eff_core > 0.01,
               "最小压暗占比 参考=%.3f 核心=%.3f" % (eff_ref, eff_core))

    return {
        "frames": len(mask_frames),
        "mature_frames": len(mature),
        "min_iou": min_iou,
        "area_dev": area_dev,
        "diff_mean_dev": diff_mean_dev,
        "dark_mean_dev": dark_mean_dev,
        "ref_area": ref_area,
        "core_area": core_area,
        "ref_diff": ref_diff,
        "core_diff": core_diff,
        "ref_dark": ref_dark,
        "core_dark": core_dark,
        "ref_e0": ref_e0,
        "core_e0": core_e0,
        "ref_e1": ref_e1,
        "core_e1": core_e1,
    }


def compare_filter(faces_py, faces_cpp, checks):
    n = min(len(faces_py), len(faces_cpp))
    max_px = 0.0
    max_rad = 0.0
    count_mismatch = 0
    compared = 0
    for i in range(n):
        a = faces_py[i]["faces"]
        b = faces_cpp[i].get("faces", [])
        if len(a) != len(b):
            count_mismatch += 1
            continue
        for x, y in zip(a, b):
            compared += 1
            max_px = max(max_px, abs(x["cx"] - y["cx"]), abs(x["cy"] - y["cy"]),
                         abs(x["width_px"] - y["width_px"]), abs(x["px_per_m"] - y["px_per_m"]))
            max_rad = max(max_rad, abs(x["yaw"] - y["yaw"]), abs(x["pitch"] - y["pitch"]),
                          abs(x["roll"] - y["roll"]))
    ok = count_mismatch == 0 and max_px <= 0.01 and max_rad <= 1e-4
    checks.add("滤波与关联一致性（核心 vs tracker.py）", ok,
               "比较 %d 个状态；最大像素偏差=%.6f（容差 0.01），最大角度偏差=%.2e（容差 1e-4），"
               "数量不一致帧=%d" % (compared, max_px, max_rad, count_mismatch))
    return {"compared": compared, "max_px": max_px, "max_rad": max_rad}


def compare_params(params_cpp_path, checks):
    params_dict = load_params(os.path.join(os.path.dirname(params_cpp_path), "params.json"))
    with open(params_cpp_path, "r", encoding="utf-8") as f:
        cpp = json.load(f)
    try:
        loaded = EffectParams.from_json(json.dumps(cpp, ensure_ascii=False))
    except Exception as exc:  # noqa: BLE001
        checks.add("参数文件跨实现兼容", False, "windows_viewer 无法读取核心导出的参数: %s" % exc)
        return
    ref = EffectParams.from_json(json.dumps(params_dict, ensure_ascii=False))
    diffs = []
    for field in ref.__dataclass_fields__:
        a = getattr(ref, field)
        b = getattr(loaded, field)
        if not _values_close(a, b):
            diffs.append("%s: %r != %r" % (field, a, b))
    checks.add("参数文件跨实现兼容", not diffs,
               "核心导出参数可被 windows_viewer 读取，字段差异 %d 项%s" %
               (len(diffs), ("：" + "; ".join(diffs[:5])) if diffs else ""))


def compare_postfx(data_dir, build_dir, checks):
    """后期只对比确定性部分（扫描线 / 色差 / 暗角）；撕裂与噪点含随机序列，不做像素对比。"""
    meta = json.load(open(os.path.join(data_dir, "meta.json"), "r", encoding="utf-8"))
    params_dict = load_params(os.path.join(data_dir, "params.json"))
    det_rows = read_jsonl(os.path.join(data_dir, "detections.jsonl"))
    empty_path = os.path.join(data_dir, "detections_empty.jsonl")
    rows = [{"t": r["t"], "dt": r["dt"], "faces": []} for r in det_rows]
    write_jsonl(empty_path, rows)

    postfx_params = dict(params_dict)
    postfx_params.update({"scanline": 0.55, "chroma": 2.5, "vignette": 0.45,
                          "noise": 0.0, "tear": 0.0, "hud": False})
    postfx_path = os.path.join(data_dir, "params_postfx.json")
    with open(postfx_path, "w", encoding="utf-8") as f:
        json.dump({"params": postfx_params}, f, ensure_ascii=False, indent=2)

    params = EffectParams.from_json(json.dumps(postfx_params, ensure_ascii=False))
    frames = read_frames(os.path.join(data_dir, "frames.raw"), meta["width"], meta["height"],
                         meta["frames"])
    ref_path = os.path.join(data_dir, "postfx_ref.raw")
    with open(ref_path, "wb") as f:
        for i in range(meta["frames"]):
            out = apply_postfx(frames[i].copy(), params, rows[i]["t"])
            f.write(np.ascontiguousarray(out).tobytes())

    # 核心侧：临时把参数文件换成后期参数（无人脸 -> 无遮蔽，只剩后期）
    backup = os.path.join(data_dir, "params.json")
    shutil.copyfile(backup, os.path.join(data_dir, "params_orig.json"))
    shutil.copyfile(postfx_path, backup)
    try:
        core_path = os.path.join(data_dir, "postfx_core.raw")
        run_core(build_dir, data_dir, core_path, os.path.join(data_dir, "postfx_core_stats.jsonl"),
                 detections=empty_path, postfx=True)
    finally:
        shutil.copyfile(os.path.join(data_dir, "params_orig.json"), backup)

    ref = np.fromfile(ref_path, dtype=np.uint8).astype(np.int16)
    core = np.fromfile(core_path, dtype=np.uint8).astype(np.int16)
    if ref.size != core.size:
        checks.add("监控后期一致性", False, "输出尺寸不一致")
        return 0
    max_diff = int(np.abs(ref - core).max())
    mean_diff = float(np.abs(ref - core).mean())
    checks.add("监控后期一致性（扫描线/色差/暗角）", max_diff <= 3,
               "最大像素差=%d，平均=%.4f（容差 3）" % (max_diff, mean_diff))
    return max_diff


def make_images(data_dir, images_dir, frame_ids, ref_frames, core_frames):
    os.makedirs(images_dir, exist_ok=True)
    meta = json.load(open(os.path.join(data_dir, "meta.json"), "r", encoding="utf-8"))
    src = read_frames(os.path.join(data_dir, "frames.raw"), meta["width"], meta["height"],
                      meta["frames"])
    paths = []
    for i in frame_ids:
        if i >= meta["frames"]:
            continue
        panel = np.concatenate([src[i], ref_frames[i], core_frames[i]], axis=1)
        ok, buf = cv2.imencode(".jpg", panel, [cv2.IMWRITE_JPEG_QUALITY, 90])
        if not ok:
            continue
        path = os.path.join(images_dir, "regress_frame_%03d.jpg" % i)
        with open(path, "wb") as f:
            f.write(buf.tobytes())
        paths.append(path)
    return paths


# ---------------------------------------------------------------- 报告


def write_report(path, checks, summary, meta, extra):
    lines = []
    lines.append("# 离线视频回归报告（共享 C++ 核心 vs windows_viewer 参考实现）")
    lines.append("")
    lines.append("- 生成时间：%s" % time.strftime("%Y-%m-%d %H:%M:%S"))
    lines.append("- 数据：%s，%d×%d，%d 帧 @ %.2f fps" %
                 (meta.get("source", "合成"), meta["width"], meta["height"], meta["frames"],
                  meta["fps"]))
    lines.append("- 参数：`spec/default_params.json`（视觉规格 v1，已冻结）")
    lines.append("- 参考实现：`windows_viewer/effect.py` + `postfx.py`（未改动）")
    lines.append("- 核心：`core/`（C++17，本机由 zig clang 构建）")
    lines.append("")
    lines.append("## 检查结果")
    lines.append("")
    lines.append("| 检查项 | 结果 | 细节 |")
    lines.append("| --- | --- | --- |")
    for row in checks.rows:
        lines.append("| %s | %s | %s |" % (row["name"], "通过" if row["ok"] else "未通过",
                                        row["detail"]))
    lines.append("")
    if summary:
        lines.append("## 逐帧统计对比（稳态遮蔽帧 %d 帧）" % summary["mature_frames"])
        lines.append("")
        lines.append("| 指标 | 参考实现均值 | 核心均值 | 偏差 |")
        lines.append("| --- | --- | --- | --- |")
        lines.append("| 发射器 0 粒子数 | %.2f | %.2f | 见粒子数检查 |" %
                     (summary["ref_e0"], summary["core_e0"]))
        lines.append("| 发射器 1 粒子数 | %.2f | %.2f | 见粒子数检查 |" %
                     (summary["ref_e1"], summary["core_e1"]))
        lines.append("| 遮蔽面积（px²） | %.1f | %.1f | 相对 %.3f |" %
                     (summary["ref_area"], summary["core_area"], summary["area_dev"]))
        lines.append("| 遮蔽区像素变化量 | %.2f | %.2f | 相对 %.3f |" %
                     (summary["ref_diff"], summary["core_diff"], summary["diff_mean_dev"]))
        lines.append("| 压暗像素占比 | %.3f | %.3f | 绝对 %.3f |" %
                     (summary["ref_dark"], summary["core_dark"], summary["dark_mean_dev"]))
        lines.append("| 遮蔽范围 IoU | - | - | 最小 %.3f |" % summary["min_iou"])
        lines.append("")
    lines.append("## 说明")
    lines.append("")
    lines.append("1. 粒子随机序列由各自实现产生（核心使用 PCG32，参考实现使用 numpy），"
                 "因此不要求逐帧像素一致；对比的是发射时序、遮蔽范围与像素级统计。")
    lines.append("2. 寿命下限之前（尚无粒子死亡）粒子数必须逐帧一致，用于验证出生率曲线与封顶逻辑；"
                 "稳态阶段寿命随机，只比较均值与上限。")
    lines.append("3. 监控后期只对比确定性部分（扫描线、色差、暗角）；撕裂与噪点含随机序列，不做像素对比。")
    lines.append("4. 冻结规格为 2D 屏幕空间效果，没有厚度与自遮挡，因此不存在深度测试；"
                 "相关验证由单元测试 `synthetic_pose_coverage`（合成姿态覆盖）替代。")
    if extra.get("filter"):
        lines.append("5. 核心内部关联 + One Euro 滤波与 `tracker.py` 的逐帧状态最大偏差："
                     "像素 %.6f、角度 %.2e。" % (extra["filter"]["max_px"], extra["filter"]["max_rad"]))
    if extra.get("images"):
        lines.append("")
        lines.append("## 并排对比图（左：源帧，中：参考实现，右：核心）")
        lines.append("")
        for p in extra["images"]:
            lines.append("- `%s`" % os.path.relpath(p, os.path.dirname(path)).replace("\\", "/"))
    lines.append("")
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8") as f:
        f.write("\n".join(lines))


# ---------------------------------------------------------------- 主流程


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--build-dir", required=True)
    ap.add_argument("--data-dir", default=os.path.join(os.environ.get("TEMP", "."), "cm_regress_data"))
    ap.add_argument("--report", default=os.path.join(ROOT, "core", "regression", "report.md"))
    ap.add_argument("--images-dir", default=os.path.join(ROOT, "core", "regression", "out"))
    ap.add_argument("--video", default="")
    ap.add_argument("--max-frames", type=int, default=90)
    ap.add_argument("--width", type=int, default=640)
    ap.add_argument("--height", type=int, default=360)
    ap.add_argument("--fps", type=float, default=30.0)
    ap.add_argument("--seed", type=int, default=20261205)
    args = ap.parse_args()

    data_dir = args.data_dir
    os.makedirs(data_dir, exist_ok=True)
    checks = Checks()

    # 1) 数据准备
    noise_path, noise_w, noise_h = write_noise(data_dir)
    shutil.copyfile(DEFAULT_PARAMS, os.path.join(data_dir, "params.json"))
    params_dict = load_params(os.path.join(data_dir, "params.json"))

    if args.video:
        frames_path, det_rows, width, height, fps = make_from_video(
            data_dir, args.video, args.width, args.max_frames)
        source = "真实视频 %s" % os.path.basename(args.video)
    else:
        frames_path, det_rows = make_synthetic(data_dir, args.width, args.height,
                                              args.max_frames, args.fps, args.seed)
        width, height, fps = args.width, args.height, args.fps
        source = "合成序列"

    faces_py = filter_faces(det_rows, params_dict.get("face_width_m", 0.15))
    write_jsonl(os.path.join(data_dir, "detections.jsonl"), det_rows)
    write_jsonl(os.path.join(data_dir, "faces_py.jsonl"), faces_py)

    meta = {
        "source": source,
        "width": width,
        "height": height,
        "frames": len(det_rows),
        "fps": fps,
        "noise_w": noise_w,
        "noise_h": noise_h,
    }
    with open(os.path.join(data_dir, "meta.json"), "w", encoding="utf-8") as f:
        json.dump(meta, f, ensure_ascii=False, indent=2)

    face_frames = sum(1 for r in faces_py if r["faces"])
    checks.add("数据准备", face_frames > 0,
               "%s，%d 帧，其中 %d 帧有面部状态" % (source, meta["frames"], face_frames))

    # 2) 参考实现
    ref_stats = run_reference(data_dir, os.path.join(data_dir, "ref_frames.raw"),
                              os.path.join(data_dir, "ref_stats.jsonl"))

    # 3) 核心：注入状态模式 + 检测模式
    core_stats = run_core(args.build_dir, data_dir, os.path.join(data_dir, "core_frames.raw"),
                          os.path.join(data_dir, "core_stats.jsonl"),
                          faces=os.path.join(data_dir, "faces_py.jsonl"),
                          out_params=os.path.join(data_dir, "params_cpp.json"))
    core_det_stats = run_core(args.build_dir, data_dir,
                              os.path.join(data_dir, "core_det_frames.raw"),
                              os.path.join(data_dir, "core_det_stats.jsonl"),
                              detections=os.path.join(data_dir, "detections.jsonl"),
                              out_faces=os.path.join(data_dir, "faces_cpp.jsonl"))

    # 4) 对比
    compare_params(os.path.join(data_dir, "params_cpp.json"), checks)
    filter_info = compare_filter(faces_py, read_jsonl(os.path.join(data_dir, "faces_cpp.jsonl")),
                                 checks)
    summary = compare_stats(ref_stats, core_stats, checks, "注入状态模式 · ", faces_py, params_dict)
    compare_stats(core_stats, core_det_stats, checks, "检测模式 vs 注入模式 · ", faces_py,
                  params_dict, tol_iou=0.8, tol_center=0.05, tol_area_mean=0.05, tol_e0_mean=0.05,
                  tol_e1_mean=0.05, tol_diff_mean=0.05, tol_dark_mean=0.01, tol_diff_px=0.10,
                  tol_dark_px=0.05)

    # 确定性：同一输入跑两次，输出字节一致
    run_core(args.build_dir, data_dir, os.path.join(data_dir, "core_frames2.raw"),
             os.path.join(data_dir, "core_stats2.jsonl"),
             faces=os.path.join(data_dir, "faces_py.jsonl"))
    a = np.fromfile(os.path.join(data_dir, "core_frames.raw"), dtype=np.uint8)
    b = np.fromfile(os.path.join(data_dir, "core_frames2.raw"), dtype=np.uint8)
    same = a.size == b.size and bool(np.array_equal(a, b))
    checks.add("核心输出确定性", same, "两次运行输出%s（%d 字节）" %
               ("字节一致" if same else "不一致", a.size))

    postfx_max = compare_postfx(data_dir, args.build_dir, checks)

    # 5) 图像与报告
    ref_frames = read_frames(os.path.join(data_dir, "ref_frames.raw"), width, height,
                             meta["frames"])
    core_frames = read_frames(os.path.join(data_dir, "core_frames.raw"), width, height,
                              meta["frames"])
    image_ids = [int(meta["frames"] * 0.25), int(meta["frames"] * 0.5), int(meta["frames"] * 0.9)]
    images = make_images(data_dir, args.images_dir, image_ids, ref_frames, core_frames)

    extra = {"filter": filter_info, "images": images, "postfx_max": postfx_max}
    write_report(args.report, checks, summary, meta, extra)

    failed = [r for r in checks.rows if not r["ok"]]
    print("\n%d 项检查，%d 项未通过；报告：%s" % (len(checks.rows), len(failed), args.report))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
