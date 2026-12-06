"""camera_mask 效果复刻 v3：v1 的粒子观感 + 只覆盖头部。

结构对应游戏内资产：
  emitter 0  black_artifacts  -> 块状遮挡（按色调着色，alpha 由噪声决定）
  emitter 1  v6_local         -> 屏幕空间失真 + 色调覆盖

着色器源码不可得，cyberspace_teleport_glitch 的内部算法按参数语义推断：
  位移 = (噪声 - 0.5) * 2 * DistortionMultiplier * SampledDistortSize * 画面尺寸
  并按粒子透明度（UseRevealMask）揭示。
"""

import math
import numpy as np
import cv2

from params import EffectParams


def curve_value(points, t):
    if not points:
        return 1.0
    if t <= points[0][0]:
        return float(points[0][1])
    for i in range(1, len(points)):
        t0, v0 = points[i - 1]
        t1, v1 = points[i]
        if t <= t1:
            if t1 <= t0:
                return float(v1)
            k = (t - t0) / (t1 - t0)
            return float(v0 + (v1 - v0) * k)
    return float(points[-1][1])


class Particle:
    __slots__ = ("x", "y", "z", "birth", "life", "sx", "sy", "frame", "seed")

    def __init__(self, x, y, z, birth, life, sx, sy, frame, seed):
        self.x = x
        self.y = y
        self.z = z
        self.birth = birth
        self.life = life
        self.sx = sx
        self.sy = sy
        self.frame = frame
        self.seed = seed


class Emitter:
    def __init__(self, kind):
        self.kind = kind
        self.particles = []
        self.acc = 0.0
        self.rng = np.random.default_rng(20261205 + kind)

    def clear(self):
        self.particles.clear()
        self.acc = 0.0

    def update(self, t, dt, p: EffectParams):
        if self.kind == 0:
            if not p.e0_enabled:
                self.clear()
                return
            phase = (t % max(p.e0_emitter_duration, 1e-6)) / max(p.e0_emitter_duration, 1e-6)
            rate = curve_value(p.e0_birth_curve, phase)
            max_particles = p.e0_max_particles
        else:
            if not p.e1_enabled:
                self.clear()
                return
            rate = p.e1_birth_rate
            max_particles = p.e1_max_particles

        self.acc += rate * dt
        rng = self.rng
        while self.acc >= 1.0:
            self.acc -= 1.0
            if len(self.particles) >= max_particles:
                continue
            if self.kind == 0:
                size = rng.uniform(p.e0_size_min, p.e0_size_max) * p.e0_size_scale
                frame = int(rng.integers(0, p.e0_frame_max + 1))
                self.particles.append(Particle(
                    rng.uniform(-0.5, 0.5) * p.e0_box_x,
                    rng.uniform(-0.5, 0.5) * p.e0_box_y,
                    rng.uniform(-0.5, 0.5) * p.e0_box_z,
                    t,
                    rng.uniform(p.e0_life_min, p.e0_life_max),
                    size, size, frame, float(rng.uniform(-1.0, 1.0)),
                ))
            else:
                self.particles.append(Particle(
                    rng.uniform(-0.5, 0.5) * p.e1_box_x,
                    rng.uniform(-0.5, 0.5) * p.e1_box_y,
                    rng.uniform(-0.5, 0.5) * p.e1_box_z,
                    t,
                    rng.uniform(p.e1_life_min, p.e1_life_max),
                    rng.uniform(p.e1_size_min_x, p.e1_size_max_x) * p.e1_size_scale,
                    rng.uniform(p.e1_size_min_y, p.e1_size_max_y) * p.e1_size_scale,
                    0, float(rng.uniform(-1.0, 1.0)),
                ))

        self.particles = [q for q in self.particles if (t - q.birth) < q.life]


class CameraMaskEffect:
    def __init__(self, params: EffectParams, noise_path: str):
        self.p = params
        self.t = 0.0
        self.e0 = Emitter(0)
        self.e1 = Emitter(1)
        self.region = None

        raw = np.fromfile(noise_path, dtype=np.uint8)
        noise = cv2.imdecode(raw, cv2.IMREAD_GRAYSCALE)
        if noise is None:
            raise FileNotFoundError(noise_path)
        self.noise = noise.astype(np.float32) / 255.0
        self._cells = {}
        self._field_cache = {}
        self._grid_cache = {}
        self._tint_cache = {}

    # ---------- 生命周期 ----------
    def reset(self):
        self.t = 0.0
        self.e0.clear()
        self.e1.clear()

    def step(self, dt):
        self.t += dt
        self.e0.update(self.t, dt, self.p)
        self.e1.update(self.t, dt, self.p)

    # ---------- 资源 ----------
    def _tint_bgr(self):
        key = self.p.tint_color
        if key not in self._tint_cache:
            h = key.lstrip("#")
            if len(h) != 6:
                h = "C9973A"
            r, g, b = int(h[0:2], 16), int(h[2:4], 16), int(h[4:6], 16)
            self._tint_cache[key] = np.array([b, g, r], dtype=np.float32)
        return self._tint_cache[key]

    def _noise_cell(self, frame_index, subuv):
        key = (frame_index, subuv)
        if key not in self._cells:
            n = self.noise
            h, w = n.shape[:2]
            ch, cw = max(1, h // subuv), max(1, w // subuv)
            fy, fx = divmod(frame_index, subuv)
            y0, x0 = fy * ch, fx * cw
            cell = n[y0:y0 + ch, x0:x0 + cw]
            if cell.size == 0:
                cell = n[:ch, :cw]
            self._cells[key] = np.ascontiguousarray(cell)
        return self._cells[key]

    def _noise_fields(self, h, w, tile):
        key = (h, w, round(tile, 3))
        if key not in self._field_cache:
            tw = max(2, int(round(w / max(tile, 1e-3))))
            th = max(2, int(round(h / max(tile, 1e-3))))
            small = cv2.resize(self.noise, (tw, th), interpolation=cv2.INTER_AREA)
            small_t = cv2.resize(np.ascontiguousarray(self.noise.T), (tw, th), interpolation=cv2.INTER_AREA)
            reps = (int(math.ceil(h / th)), int(math.ceil(w / tw)))
            fx = np.tile(small, reps)[:h, :w]
            fy = np.tile(small_t, reps)[:h, :w]
            self._field_cache[key] = (np.ascontiguousarray(fx), np.ascontiguousarray(fy))
        return self._field_cache[key]

    def _grid(self, h, w):
        key = (h, w)
        if key not in self._grid_cache:
            gx, gy = np.meshgrid(np.arange(w, dtype=np.float32), np.arange(h, dtype=np.float32))
            self._grid_cache[key] = (gx, gy)
        return self._grid_cache[key]

    # ---------- 几何 ----------
    @staticmethod
    def _rotation(yaw, pitch, roll):
        cy, sy = math.cos(yaw), math.sin(yaw)
        cp, sp = math.cos(pitch), math.sin(pitch)
        cr, sr = math.cos(roll), math.sin(roll)
        ry = np.array([[cy, 0.0, sy], [0.0, 1.0, 0.0], [-sy, 0.0, cy]], dtype=np.float32)
        rx = np.array([[1.0, 0.0, 0.0], [0.0, cp, -sp], [0.0, sp, cp]], dtype=np.float32)
        rz = np.array([[cr, -sr, 0.0], [sr, cr, 0.0], [0.0, 0.0, 1.0]], dtype=np.float32)
        return rz @ rx @ ry

    def _project(self, q, rot, cx, cy, ppm):
        v = rot @ np.array([q.x + self.p.head_offset_x,
                            q.y + self.p.head_offset_y,
                            q.z + self.p.head_offset_z], dtype=np.float32)
        persp = 1.0 / max(0.35, 1.0 + float(v[2]) * 0.6)
        return cx + float(v[0]) * ppm * persp, cy - float(v[1]) * ppm * persp, persp

    # ---------- 渲染 ----------
    def render(self, frame_bgr, face):
        p = self.p
        self.region = None
        if not face.found or face.px_per_m <= 0:
            return frame_bgr

        out = frame_bgr.copy()
        h, w = out.shape[:2]
        ppm = face.px_per_m
        rot = self._rotation(face.yaw, face.pitch, face.roll)
        cx, cy = face.cx, face.cy
        color = self._tint_bgr()

        x_min, y_min, x_max, y_max = w, h, 0, 0

        # 1) 块状遮挡（按色调着色）
        if p.e0_enabled and self.e0.particles:
            thr = p.e0_no_alpha_on_texture
            for q in self.e0.particles:
                age = (self.t - q.birth) / max(q.life, 1e-6)
                if age < 0.0 or age > 1.0:
                    continue
                sx, sy, persp = self._project(q, rot, cx, cy, ppm)
                pw = max(1, int(round(q.sx * ppm * persp)))
                ph = max(1, int(round(q.sy * ppm * persp)))
                x0 = max(0, int(round(sx - pw * 0.5)))
                y0 = max(0, int(round(sy - ph * 0.5)))
                x1 = min(w, x0 + pw)
                y1 = min(h, y0 + ph)
                if x1 <= x0 or y1 <= y0:
                    continue
                cell = self._noise_cell(q.frame, p.e0_subuv)
                a = cv2.resize(cell, (x1 - x0, y1 - y0), interpolation=cv2.INTER_NEAREST)
                a = np.clip((a - thr) / max(1e-6, 1.0 - thr), 0.0, 1.0)
                if p.e0_alpha_exponent != 1.0:
                    a = a ** p.e0_alpha_exponent
                k = np.clip(a * p.e0_max_alpha, 0.0, 1.0)
                # 块颜色在黑色与色调之间插值：tint_strength = 0 时就是第一版的黑色压暗
                block_color = color * p.tint_strength
                region = out[y0:y1, x0:x1].astype(np.float32)
                region = region * (1.0 - k)[:, :, None] + block_color * k[:, :, None]
                out[y0:y1, x0:x1] = np.clip(region, 0, 255).astype(np.uint8)
                x_min, y_min = min(x_min, x0), min(y_min, y0)
                x_max, y_max = max(x_max, x1), max(y_max, y1)

        # 2) 屏幕空间失真 + 色调覆盖
        if p.e1_enabled and self.e1.particles:
            disp_x = np.zeros((h, w), dtype=np.float32)
            disp_y = np.zeros((h, w), dtype=np.float32)
            cover = np.zeros((h, w), dtype=np.float32)
            fx, fy = self._noise_fields(h, w, p.distortion_size)
            strength_x = p.distortion_multiplier * p.sampled_distort_size_x * w
            strength_y = p.distortion_multiplier * p.sampled_distort_size_y * h

            for q in self.e1.particles:
                age = (self.t - q.birth) / max(q.life, 1e-6)
                if age < 0.0 or age > 1.0:
                    continue
                alpha = curve_value(p.e1_alpha_curve, age) * p.use_reveal_mask
                if alpha <= 0.0:
                    continue
                sx, sy, persp = self._project(q, rot, cx, cy, ppm)
                pw = max(1, int(round(q.sx * ppm * persp)))
                ph = max(1, int(round(q.sy * ppm * persp)))
                x0 = max(0, int(round(sx - pw * 0.5)))
                y0 = max(0, int(round(sy - ph * 0.5)))
                x1 = min(w, x0 + pw)
                y1 = min(h, y0 + ph)
                if x1 <= x0 or y1 <= y0:
                    continue
                disp_x[y0:y1, x0:x1] = ((fx[y0:y1, x0:x1] - 0.5) * 2.0 + q.seed) * (strength_x * alpha)
                disp_y[y0:y1, x0:x1] = ((fy[y0:y1, x0:x1] - 0.5) * 2.0 + q.seed * 0.5) * (strength_y * alpha)
                cover[y0:y1, x0:x1] = np.maximum(cover[y0:y1, x0:x1], alpha)
                x_min, y_min = min(x_min, x0), min(y_min, y0)
                x_max, y_max = max(x_max, x1), max(y_max, y1)

            rows = np.any(cover > 0.0, axis=1)
            cols = np.any(cover > 0.0, axis=0)
            if rows.any():
                by0 = int(np.argmax(rows))
                by1 = int(len(rows) - np.argmax(rows[::-1]))
                bx0 = int(np.argmax(cols))
                bx1 = int(len(cols) - np.argmax(cols[::-1]))

                if p.block_px > 1:
                    k = int(p.block_px)
                    for arr in (disp_x, disp_y):
                        small = cv2.resize(arr[by0:by1, bx0:bx1],
                                           (max(1, (bx1 - bx0) // k), max(1, (by1 - by0) // k)),
                                           interpolation=cv2.INTER_AREA)
                        arr[by0:by1, bx0:bx1] = cv2.resize(small, (bx1 - bx0, by1 - by0),
                                                           interpolation=cv2.INTER_NEAREST)

                if p.lines_distortion > 0.0 and p.lines_size > 0.0:
                    band = max(1, int(p.lines_size))
                    rng = np.random.default_rng(7)
                    for y in range(by0, by1, band):
                        shift = float(rng.uniform(-1.0, 1.0)) * p.lines_distortion * strength_x * 0.5
                        disp_x[y:y + band, bx0:bx1] += shift * cover[y:y + band, bx0:bx1]

                gx, gy = self._grid(h, w)
                sub = cv2.remap(out,
                                gx[by0:by1, bx0:bx1] + disp_x[by0:by1, bx0:bx1],
                                gy[by0:by1, bx0:bx1] + disp_y[by0:by1, bx0:bx1],
                                interpolation=cv2.INTER_LINEAR, borderMode=cv2.BORDER_REFLECT)

                if p.tint_strength > 0.0:
                    mask = np.clip((fx[by0:by1, bx0:bx1] - 0.35) / 0.35, 0.0, 1.0)
                    tint = np.clip(cover[by0:by1, bx0:bx1] * mask * p.tint_strength * 0.85, 0.0, 1.0)
                    sub_f = sub.astype(np.float32)
                    sub_f = sub_f * (1.0 - tint)[:, :, None] + color * tint[:, :, None]
                    sub = np.clip(sub_f, 0, 255).astype(np.uint8)

                out[by0:by1, bx0:bx1] = sub

        if x_max > x_min and y_max > y_min:
            self.region = (x_min, y_min, x_max, y_max)
        return out
