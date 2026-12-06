"""Windows 效果查看器：实时复刻 camera_mask（摄像头面部遮蔽）。

运行：python app.py
依赖：numpy、opencv-python、mediapipe、Pillow

界面分两级：
  一级：简单调节（强度 / 覆盖 / 块大小 / 密度 / 色调 / 监控感）
  二级：专业参数窗口（全部底层参数，按分组）
"""

import os
import shutil
import tempfile
import time
import tkinter as tk
from tkinter import ttk, filedialog, messagebox, colorchooser

import cv2
import numpy as np
from PIL import Image, ImageTk

from params import EffectParams, PRESETS, DEFAULT_PRESET
from tracker import FaceTracker
from effect import CameraMaskEffect
from postfx import apply_postfx

ROOT = os.path.dirname(os.path.abspath(__file__))
MODEL_PATH = os.path.join(ROOT, "models", "face_landmarker.task")
NOISE_PATH = os.path.join(ROOT, "assets", "fx_digital_noise_01_d.png")
OUT_DIR = os.path.join(ROOT, "out")

PREVIEW_W, PREVIEW_H = 960, 540
MAX_PROC_W = 1280

POSTFX_FIELDS = ("scanline", "chroma", "noise", "vignette", "tear", "hud")
TINT_FIELDS = ("tint_color", "tint_strength")
INT_FIELDS = {"e0_max_particles", "e1_max_particles", "e0_subuv", "e0_frame_max", "block_px"}

# 简易倍率 -> 作用到底层参数的字段
SCALED = {
    "strength": ("distortion_multiplier", "e0_max_alpha"),
    "coverage": ("e0_box_x", "e0_box_y", "e0_box_z", "e1_box_x", "e1_box_y", "e1_box_z"),
    "block": ("e0_size_scale", "e1_size_scale"),
    "density": ("e0_max_particles", "e1_max_particles", "e1_birth_rate"),
}
MANAGED = [f for f in EffectParams.__dataclass_fields__ if f not in POSTFX_FIELDS + TINT_FIELDS]

# 监控感滑块 -> 后期参数上限
CCTV_MAP = {"scanline": 0.55, "chroma": 2.5, "noise": 0.10, "vignette": 0.45, "tear": 0.20}

SIMPLE_SLIDERS = [
    ("整体强度", "strength", 0.0, 2.0, 0.05),
    ("覆盖范围", "coverage", 0.3, 2.0, 0.05),
    ("块大小", "block", 0.3, 3.0, 0.05),
    ("密度", "density", 0.2, 2.0, 0.05),
]

EXPERT_GROUPS = [
    ("发射器 0（块状遮挡）", [
        ("数量上限", "e0_max_particles", 0, 60, 1),
        ("尺寸系数", "e0_size_scale", 0.05, 2.0, 0.05),
        ("出生盒 X (m)", "e0_box_x", 0.02, 1.0, 0.01),
        ("出生盒 Y (m)", "e0_box_y", 0.02, 1.0, 0.01),
        ("出生盒 Z (m)", "e0_box_z", 0.02, 1.0, 0.01),
        ("寿命下限 (s)", "e0_life_min", 0.02, 1.5, 0.01),
        ("寿命上限 (s)", "e0_life_max", 0.05, 1.5, 0.01),
        ("不透明度", "e0_max_alpha", 0.0, 3.0, 0.05),
        ("噪声阈值", "e0_no_alpha_on_texture", 0.0, 0.95, 0.01),
        ("alpha 指数", "e0_alpha_exponent", 0.1, 5.0, 0.1),
        ("subUV 网格", "e0_subuv", 1, 32, 1),
        ("随机帧上限", "e0_frame_max", 0, 60, 1),
    ]),
    ("发射器 1（屏幕空间失真）", [
        ("数量上限", "e1_max_particles", 0, 400, 1),
        ("出生率 (/s)", "e1_birth_rate", 0.0, 400.0, 1.0),
        ("尺寸系数", "e1_size_scale", 0.05, 2.0, 0.05),
        ("出生盒 X (m)", "e1_box_x", 0.02, 1.0, 0.01),
        ("出生盒 Y (m)", "e1_box_y", 0.02, 1.0, 0.01),
        ("出生盒 Z (m)", "e1_box_z", 0.02, 1.0, 0.01),
        ("寿命下限 (s)", "e1_life_min", 0.1, 3.0, 0.05),
        ("寿命上限 (s)", "e1_life_max", 0.1, 3.0, 0.05),
    ]),
    ("材质参数", [
        ("失真强度 DistortionMultiplier", "distortion_multiplier", 0.0, 1.0, 0.01),
        ("失真平铺 DistortionSize", "distortion_size", 1.0, 16.0, 0.5),
        ("采样尺寸 X", "sampled_distort_size_x", 0.0, 1.0, 0.01),
        ("采样尺寸 Y", "sampled_distort_size_y", 0.0, 1.0, 0.01),
        ("块量化 (px，0=关)", "block_px", 0, 64, 1),
        ("线条失真 LinesDistortion", "lines_distortion", 0.0, 1.0, 0.01),
        ("线条高度 LinesSize (px)", "lines_size", 1.0, 800.0, 1.0),
        ("揭示遮罩 UseRevealMask", "use_reveal_mask", 0.0, 1.0, 0.05),
    ]),
    ("挂载", [
        ("头部偏移 X (m)", "head_offset_x", -0.2, 0.2, 0.005),
        ("头部偏移 Y (m)", "head_offset_y", -0.2, 0.2, 0.005),
        ("头部偏移 Z (m)", "head_offset_z", -0.2, 0.2, 0.005),
        ("脸宽假设 (m)", "face_width_m", 0.10, 0.25, 0.005),
    ]),
    ("监控后期", [
        ("扫描线", "scanline", 0.0, 1.0, 0.05),
        ("色差 (px)", "chroma", 0.0, 12.0, 0.5),
        ("噪点", "noise", 0.0, 1.0, 0.05),
        ("暗角", "vignette", 0.0, 1.0, 0.05),
        ("撕裂", "tear", 0.0, 1.0, 0.05),
    ]),
]

KNOWN_DIFFS = (
    "已知差异（未与游戏原版逐帧对比）：\n"
    "1. 观感按第一版粒子方案实现；实机录像中的遮蔽范围更大（覆盖头与躯干），这里按需求改为只遮头部。\n"
    "2. 着色器源码不可得，失真算法按参数语义推断。\n"
    "3. 出生盒按“米、盒为全宽”解释；默认盒尺寸按头部大小设定。\n"
    "4. 颜色：默认关闭（透明观感）；着色预设仅供对比。游戏内粒子初始色为 #FF6F31，\n"
    "   实机录像中遮蔽区暖色均值约 #906D4C。\n"
    "5. 监控后期与 HUD 为示意，不是游戏原版后处理链。\n"
    "6. 无法逐帧一致：游戏有自己的随机数与发射时序。"
)


class ViewerApp:
    def __init__(self, root):
        self.root = root
        self.root.title("camera_mask 面部遮蔽效果查看器（Windows）")

        self.base = PRESETS[DEFAULT_PRESET]          # 基准参数（未乘简易倍率）
        self.params = EffectParams()                  # 实际生效参数
        self.simple = {"strength": 1.0, "coverage": 1.0, "block": 1.0, "density": 1.0}

        self.effect = CameraMaskEffect(self.params, NOISE_PATH)
        self.tracker = FaceTracker(MODEL_PATH, video_mode=True)

        self.cap = None
        self.still = None
        self.source_name = "无"
        self.effect_on = True
        self.show_box = False
        self.writer = None
        self.rec_path = None
        self.expert_win = None
        self.expert_vars = {}

        self.t0 = time.time()
        self.last = self.t0
        self.fps = 0.0
        self.last_out = None

        self._build_ui()
        self._bind_keys()
        os.makedirs(OUT_DIR, exist_ok=True)
        self.apply_preset(DEFAULT_PRESET)
        self._tick()

    # ---------------- 参数合成 ----------------
    def apply_simple(self):
        p = self.params
        for f in MANAGED:
            setattr(p, f, getattr(self.base, f))
        for key, fields in SCALED.items():
            m = self.simple[key]
            for f in fields:
                v = getattr(self.base, f) * m
                if f in INT_FIELDS:
                    v = int(round(v))
                setattr(p, f, v)

    def apply_cctv(self, value):
        for f, top in CCTV_MAP.items():
            setattr(self.params, f, top * value)

    def _cctv_from_params(self):
        v = 0.0
        for f, top in CCTV_MAP.items():
            v = max(v, getattr(self.params, f) / top)
        return max(0.0, min(1.0, v))

    # ---------------- UI：一级 ----------------
    def _build_ui(self):
        top = ttk.Frame(self.root, padding=6)
        top.pack(fill=tk.X)

        ttk.Button(top, text="摄像头", command=self.open_camera).pack(side=tk.LEFT, padx=2)
        ttk.Button(top, text="视频文件…", command=self.open_video).pack(side=tk.LEFT, padx=2)
        ttk.Button(top, text="图片文件…", command=self.open_image).pack(side=tk.LEFT, padx=2)
        ttk.Button(top, text="停止", command=self.stop_source).pack(side=tk.LEFT, padx=2)

        main = ttk.Frame(self.root, padding=6)
        main.pack(fill=tk.BOTH, expand=True)

        left = ttk.Frame(main)
        left.pack(side=tk.LEFT, fill=tk.BOTH, expand=True)
        self.canvas = tk.Canvas(left, width=PREVIEW_W, height=PREVIEW_H, bg="#111111")
        self.canvas.pack(fill=tk.BOTH, expand=True)
        self.status = ttk.Label(left, text="就绪", anchor=tk.W)
        self.status.pack(fill=tk.X, pady=(4, 0))

        btn = ttk.Frame(left)
        btn.pack(fill=tk.X, pady=4)
        ttk.Button(btn, text="截图 (S)", command=self.screenshot).pack(side=tk.LEFT, padx=2)
        self.rec_btn = ttk.Button(btn, text="开始录像 (R)", command=self.toggle_record)
        self.rec_btn.pack(side=tk.LEFT, padx=2)
        ttk.Button(btn, text="重置", command=lambda: self.apply_preset(DEFAULT_PRESET)).pack(side=tk.LEFT, padx=2)

        right = ttk.Frame(main)
        right.pack(side=tk.RIGHT, fill=tk.Y)

        quick = ttk.LabelFrame(right, text="简单调节", padding=6)
        quick.pack(fill=tk.X, padx=4, pady=4)

        ttk.Label(quick, text="预设").pack(anchor=tk.W)
        self.preset_var = tk.StringVar(value=DEFAULT_PRESET)
        cb = ttk.Combobox(quick, textvariable=self.preset_var, values=list(PRESETS.keys()),
                          state="readonly", width=24)
        cb.pack(fill=tk.X, pady=(0, 6))
        cb.bind("<<ComboboxSelected>>", lambda e: self.apply_preset(self.preset_var.get()))

        self.simple_vars = {}
        for label, key, lo, hi, res in SIMPLE_SLIDERS:
            var = tk.DoubleVar(value=1.0)
            self.simple_vars[key] = var
            tk.Scale(quick, label=label, from_=lo, to=hi, resolution=res, orient=tk.HORIZONTAL,
                     variable=var, length=300,
                     command=lambda v, k=key: self._on_simple(k, float(v))).pack(fill=tk.X)

        tint_row = ttk.Frame(quick)
        tint_row.pack(fill=tk.X, pady=(6, 0))
        ttk.Label(tint_row, text="遮蔽颜色").pack(side=tk.LEFT)
        self.color_btn = tk.Button(tint_row, text="  ", width=6, command=self.pick_color)
        self.color_btn.pack(side=tk.LEFT, padx=6)

        self.tint_var = tk.DoubleVar(value=0.85)
        tk.Scale(quick, label="遮蔽不透明度", from_=0.0, to=1.0, resolution=0.05,
                 orient=tk.HORIZONTAL, variable=self.tint_var, length=300,
                 command=lambda v: setattr(self.params, "tint_strength", float(v))).pack(fill=tk.X)

        self.cctv_var = tk.DoubleVar(value=0.0)
        tk.Scale(quick, label="监控感", from_=0.0, to=1.0, resolution=0.05,
                 orient=tk.HORIZONTAL, variable=self.cctv_var, length=300,
                 command=lambda v: self.apply_cctv(float(v))).pack(fill=tk.X)

        flags = ttk.Frame(quick)
        flags.pack(fill=tk.X, pady=(6, 0))
        self.effect_var = tk.BooleanVar(value=True)
        ttk.Checkbutton(flags, text="启用遮蔽 (空格)", variable=self.effect_var,
                        command=lambda: setattr(self, "effect_on", self.effect_var.get())).pack(side=tk.LEFT)
        self.box_var = tk.BooleanVar(value=False)
        ttk.Checkbutton(flags, text="头部框", variable=self.box_var,
                        command=lambda: setattr(self, "show_box", self.box_var.get())).pack(side=tk.LEFT)
        self.hud_var = tk.BooleanVar(value=False)
        ttk.Checkbutton(flags, text="示意 HUD", variable=self.hud_var,
                        command=lambda: setattr(self.params, "hud", bool(self.hud_var.get()))).pack(side=tk.LEFT)

        ttk.Button(right, text="专业参数…", command=self.open_expert).pack(fill=tk.X, padx=4, pady=6)

        diff = ttk.LabelFrame(right, text="已知差异", padding=4)
        diff.pack(fill=tk.X, padx=4, pady=4)
        txt = tk.Text(diff, height=10, width=42, wrap=tk.WORD)
        txt.insert("1.0", KNOWN_DIFFS)
        txt.configure(state=tk.DISABLED)
        txt.pack(fill=tk.X)

    def _bind_keys(self):
        self.root.bind("<space>", lambda e: self._toggle_effect())
        self.root.bind("s", lambda e: self.screenshot())
        self.root.bind("r", lambda e: self.toggle_record())
        self.root.bind("q", lambda e: self.root.destroy())

    def _toggle_effect(self):
        self.effect_var.set(not self.effect_var.get())
        self.effect_on = self.effect_var.get()

    def _on_simple(self, key, value):
        self.simple[key] = value
        self.apply_simple()

    def pick_color(self):
        current = self.params.tint_color
        chosen = colorchooser.askcolor(color=current, title="选择遮蔽颜色")
        if chosen and chosen[1]:
            self.params.tint_color = chosen[1]
            self.color_btn.configure(bg=chosen[1])

    # ---------------- UI：二级（专业参数） ----------------
    def open_expert(self):
        if self.expert_win is not None and self.expert_win.winfo_exists():
            self.expert_win.deiconify()
            self.expert_win.lift()
            return

        win = tk.Toplevel(self.root)
        win.title("专业参数（基准值，实际生效值 = 基准 × 简易倍率）")
        win.geometry("420x640")
        self.expert_win = win

        container = ttk.Frame(win)
        container.pack(fill=tk.BOTH, expand=True)
        canvas = tk.Canvas(container, width=400)
        scroll = ttk.Scrollbar(container, orient=tk.VERTICAL, command=canvas.yview)
        inner = ttk.Frame(canvas)
        inner.bind("<Configure>", lambda e: canvas.configure(scrollregion=canvas.bbox("all")))
        canvas.create_window((0, 0), window=inner, anchor="nw")
        canvas.configure(yscrollcommand=scroll.set)
        canvas.pack(side=tk.LEFT, fill=tk.BOTH, expand=True)
        scroll.pack(side=tk.RIGHT, fill=tk.Y)
        win.bind("<MouseWheel>", lambda e: canvas.yview_scroll(int(-e.delta / 60), "units"))

        self.expert_vars = {}
        for title, items in EXPERT_GROUPS:
            grp = ttk.LabelFrame(inner, text=title, padding=4)
            grp.pack(fill=tk.X, padx=4, pady=4)
            for label, attr, lo, hi, res in items:
                caster = int if attr in INT_FIELDS else float
                var = tk.DoubleVar(value=float(getattr(self.base, attr)))
                self.expert_vars[attr] = (var, caster)
                tk.Scale(grp, label=label, from_=lo, to=hi, resolution=res, orient=tk.HORIZONTAL,
                         variable=var, length=340,
                         command=lambda v, a=attr, c=caster: self._on_expert(a, c(float(v)))).pack(fill=tk.X)

        row = ttk.Frame(win)
        row.pack(fill=tk.X, padx=4, pady=4)
        ttk.Button(row, text="导入参数", command=self.import_params).pack(side=tk.LEFT, padx=2)
        ttk.Button(row, text="导出参数", command=self.export_params).pack(side=tk.LEFT, padx=2)
        ttk.Button(row, text="关闭", command=win.destroy).pack(side=tk.RIGHT, padx=2)

    def _on_expert(self, attr, value):
        setattr(self.base, attr, value)
        self.apply_simple()

    def _refresh_expert(self):
        for attr, (var, _caster) in self.expert_vars.items():
            var.set(float(getattr(self.base, attr)))

    # ---------------- 预设与参数文件 ----------------
    def apply_preset(self, name):
        preset = PRESETS[name]
        self.base = preset
        for f in MANAGED:
            setattr(self.params, f, getattr(preset, f))
        for f in TINT_FIELDS:
            setattr(self.params, f, getattr(preset, f))
        for f in POSTFX_FIELDS:
            setattr(self.params, f, getattr(preset, f))

        for key in self.simple:
            self.simple[key] = 1.0
        for key, var in self.simple_vars.items():
            var.set(1.0)

        self.tint_var.set(float(self.params.tint_strength))
        self.color_btn.configure(bg=self.params.tint_color)
        self.hud_var.set(bool(self.params.hud))
        self.cctv_var.set(self._cctv_from_params())

        self.preset_var.set(name)
        self.apply_simple()
        self._refresh_expert()
        self.effect.reset()

    def export_params(self):
        path = filedialog.asksaveasfilename(title="导出参数", defaultextension=".json",
                                            initialdir=OUT_DIR, initialfile="camera_mask_params.json")
        if not path:
            return
        with open(path, "w", encoding="utf-8") as f:
            f.write(self.params.to_json())

    def import_params(self):
        path = filedialog.askopenfilename(title="导入参数", filetypes=[("JSON", "*.json")])
        if not path:
            return
        with open(path, "r", encoding="utf-8") as f:
            loaded = EffectParams.from_json(f.read())
        for f in MANAGED:
            setattr(self.base, f, getattr(loaded, f))
        for f in TINT_FIELDS + POSTFX_FIELDS:
            setattr(self.params, f, getattr(loaded, f))
        for key in self.simple:
            self.simple[key] = 1.0
        for key, var in self.simple_vars.items():
            var.set(1.0)
        self.tint_var.set(float(self.params.tint_strength))
        self.color_btn.configure(bg=self.params.tint_color)
        self.hud_var.set(bool(self.params.hud))
        self.cctv_var.set(self._cctv_from_params())
        self.apply_simple()
        self._refresh_expert()
        self.effect.reset()

    # ---------------- 输入源 ----------------
    def stop_source(self):
        if self.cap is not None:
            self.cap.release()
            self.cap = None
        self.still = None
        self.source_name = "无"
        self.effect.reset()

    def open_camera(self):
        self.stop_source()
        cap = cv2.VideoCapture(0, cv2.CAP_DSHOW)
        if not cap.isOpened():
            messagebox.showerror("摄像头", "无法打开摄像头 0")
            return
        self.cap = cap
        self.source_name = "摄像头 0"

    def open_video(self):
        path = filedialog.askopenfilename(
            title="选择视频",
            filetypes=[("视频", "*.mp4 *.avi *.mov *.mkv *.webm"), ("所有文件", "*.*")])
        if not path:
            return
        self.stop_source()
        if not path.isascii():
            ext = os.path.splitext(path)[1] or ".mp4"
            tmp = os.path.join(tempfile.gettempdir(), "camera_mask_src" + ext)
            try:
                shutil.copyfile(path, tmp)
            except OSError as exc:
                messagebox.showerror("视频", "无法复制视频文件: %s" % exc)
                return
            path = tmp
        cap = cv2.VideoCapture(path)
        if not cap.isOpened():
            messagebox.showerror("视频", "无法打开视频文件")
            return
        self.cap = cap
        self.source_name = os.path.basename(path)

    def open_image(self):
        path = filedialog.askopenfilename(
            title="选择图片",
            filetypes=[("图片", "*.jpg *.jpeg *.png *.bmp *.webp"), ("所有文件", "*.*")])
        if not path:
            return
        try:
            raw = np.fromfile(path, dtype=np.uint8)
        except OSError as exc:
            messagebox.showerror("图片", "无法读取图片: %s" % exc)
            return
        img = cv2.imdecode(raw, cv2.IMREAD_COLOR)
        if img is None:
            messagebox.showerror("图片", "无法解码图片")
            return
        self.stop_source()
        self.still = img
        self.source_name = os.path.basename(path)

    # ---------------- 输出 ----------------
    def screenshot(self):
        if self.last_out is None:
            return
        path = os.path.join(OUT_DIR, time.strftime("shot_%Y%m%d_%H%M%S.png"))
        ok, buf = cv2.imencode(".png", self.last_out)
        if not ok:
            self.status.configure(text="截图失败")
            return
        with open(path, "wb") as f:
            f.write(buf.tobytes())
        self.status.configure(text="已保存 " + path)

    def toggle_record(self):
        if self.writer is not None:
            self.writer.release()
            self.writer = None
            final = os.path.join(OUT_DIR, os.path.basename(self.rec_path))
            try:
                shutil.copyfile(self.rec_path, final)
                os.remove(self.rec_path)
                self.rec_path = final
            except OSError as exc:
                self.status.configure(text="录像保存失败: %s" % exc)
                self.rec_btn.configure(text="开始录像 (R)")
                return
            self.rec_btn.configure(text="开始录像 (R)")
            self.status.configure(text="录像已保存 " + str(self.rec_path))
            return
        if self.last_out is None:
            return
        h, w = self.last_out.shape[:2]
        self.rec_path = os.path.join(tempfile.gettempdir(), time.strftime("rec_%Y%m%d_%H%M%S.mp4"))
        self.writer = cv2.VideoWriter(self.rec_path, cv2.VideoWriter_fourcc(*"mp4v"), 30.0, (w, h))
        self.rec_btn.configure(text="停止录像 (R)")

    # ---------------- 主循环 ----------------
    def _read_frame(self):
        if self.still is not None:
            return self.still.copy()
        if self.cap is None:
            return None
        ok, frame = self.cap.read()
        if not ok:
            self.cap.set(cv2.CAP_PROP_POS_FRAMES, 0)
            ok, frame = self.cap.read()
            if not ok:
                return None
        return frame

    def _tick(self):
        now = time.time()
        dt = max(1e-3, min(0.1, now - self.last))
        self.last = now
        t = now - self.t0

        frame = self._read_frame()
        if frame is not None:
            h, w = frame.shape[:2]
            if w > MAX_PROC_W:
                scale = MAX_PROC_W / float(w)
                frame = cv2.resize(frame, (MAX_PROC_W, int(round(h * scale))), interpolation=cv2.INTER_AREA)

            face = self.tracker.process(frame, t, self.params.face_width_m)
            self.effect.step(dt)
            out = self.effect.render(frame, face) if self.effect_on else frame
            out = apply_postfx(out, self.params, t)

            if self.show_box and face.found:
                half_w = face.width_px * 0.5
                half_h = face.height_px * 0.5
                cv2.rectangle(out,
                              (int(face.cx - half_w), int(face.cy - half_h)),
                              (int(face.cx + half_w), int(face.cy + half_h)),
                              (0, 255, 0), 1)

            self.last_out = out
            if self.writer is not None:
                self.writer.write(out)

            self._show(out)
            self.fps = 0.9 * self.fps + 0.1 * (1.0 / dt) if self.fps > 0 else 1.0 / dt
            region = self.effect.region
            self.status.configure(
                text="源: %s | %dx%d | %.1f fps | 人脸: %s | 粒子: %d + %d | 遮蔽范围: %s | 遮蔽: %s" % (
                    self.source_name, out.shape[1], out.shape[0], self.fps,
                    "已跟踪" if face.found else "未检测到",
                    len(self.effect.e0.particles), len(self.effect.e1.particles),
                    ("%dx%d" % (region[2] - region[0], region[3] - region[1])) if region else "-",
                    "开" if self.effect_on else "关"))

        self.root.after(10, self._tick)

    def _show(self, frame_bgr):
        h, w = frame_bgr.shape[:2]
        scale = min(PREVIEW_W / float(w), PREVIEW_H / float(h))
        nw, nh = max(1, int(w * scale)), max(1, int(h * scale))
        small = cv2.resize(frame_bgr, (nw, nh), interpolation=cv2.INTER_AREA)
        rgb = cv2.cvtColor(small, cv2.COLOR_BGR2RGB)
        img = ImageTk.PhotoImage(Image.fromarray(rgb))
        self.canvas.configure(width=nw, height=nh)
        self.canvas.create_image(0, 0, anchor=tk.NW, image=img)
        self.canvas.image = img


def main():
    if not os.path.isfile(MODEL_PATH):
        raise SystemExit("缺少模型文件: " + MODEL_PATH)
    if not os.path.isfile(NOISE_PATH):
        raise SystemExit("缺少噪声纹理: " + NOISE_PATH)
    root = tk.Tk()
    ViewerApp(root)
    root.mainloop()


if __name__ == "__main__":
    main()
