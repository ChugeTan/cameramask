"""监控画面后期（示意实现，非游戏原版后处理链）。"""

import numpy as np
import cv2

_vignette_cache = {}
_noise_cache = {}


def _vignette_mask(h, w, strength):
    key = (h, w, round(strength, 3))
    if key not in _vignette_cache:
        yy, xx = np.mgrid[0:h, 0:w].astype(np.float32)
        nx = (xx - w * 0.5) / (w * 0.5)
        ny = (yy - h * 0.5) / (h * 0.5)
        r2 = np.clip(nx * nx + ny * ny, 0.0, 2.0) * 0.5
        _vignette_cache[key] = (1.0 - strength * r2).astype(np.float32)
    return _vignette_cache[key]


def apply_postfx(frame_bgr, p, t):
    out = frame_bgr
    h, w = out.shape[:2]

    if p.tear > 0.0:
        rng = np.random.default_rng(int(t * 8.0) + 17)
        bands = int(rng.integers(1, 4))
        out = out.copy()
        for _ in range(bands):
            y0 = int(rng.integers(0, max(1, h - 8)))
            bh = int(rng.integers(4, max(5, int(h * 0.08))))
            shift = int(rng.uniform(-1.0, 1.0) * p.tear * w * 0.06)
            if shift:
                out[y0:y0 + bh] = np.roll(out[y0:y0 + bh], shift, axis=1)

    if p.chroma > 0.0:
        k = max(1, int(round(p.chroma)))
        out = out.copy()
        out[:, :, 2] = np.roll(out[:, :, 2], -k, axis=1)
        out[:, :, 0] = np.roll(out[:, :, 0], k, axis=1)

    if p.scanline > 0.0:
        out = out.copy()
        factor = 1.0 - 0.55 * min(1.0, p.scanline)
        out[::2] = (out[::2].astype(np.float32) * factor).astype(np.uint8)
        band_y = int((t * 0.35 % 1.0) * h)
        y0, y1 = max(0, band_y - 12), min(h, band_y + 12)
        out[y0:y1] = (out[y0:y1].astype(np.float32) * (1.0 + 0.25 * p.scanline)).clip(0, 255).astype(np.uint8)

    if p.noise > 0.0:
        key = (h, w)
        if key not in _noise_cache:
            base_rng = np.random.default_rng(12345)
            _noise_cache[key] = base_rng.normal(0.0, 1.0, size=(h, w, 1)).astype(np.float32)
        rng = np.random.default_rng(int(t * 60.0) + 3)
        dy, dx = int(rng.integers(0, h)), int(rng.integers(0, w))
        noise = np.roll(_noise_cache[key], (dy, dx), axis=(0, 1)) * (p.noise * 26.0)
        out = np.clip(out.astype(np.float32) + noise, 0, 255).astype(np.uint8)

    if p.vignette > 0.0:
        mask = _vignette_mask(h, w, min(1.0, p.vignette))
        out = np.clip(out.astype(np.float32) * mask[:, :, None], 0, 255).astype(np.uint8)

    if p.hud:
        out = out.copy()
        red = (60, 60, 235)
        cyan = (235, 220, 90)
        cv2.putText(out, "CAMERA NETWORK SYSTEM", (24, h - 54), cv2.FONT_HERSHEY_SIMPLEX,
                    0.6, red, 1, cv2.LINE_AA)
        cv2.putText(out, "Camera 01: LIVE", (24, h - 30), cv2.FONT_HERSHEY_SIMPLEX,
                    0.45, cyan, 1, cv2.LINE_AA)
        cv2.circle(out, (w - 96, 30), 7, red, -1, cv2.LINE_AA)
        cv2.putText(out, "REC", (w - 80, 36), cv2.FONT_HERSHEY_SIMPLEX, 0.5, red, 1, cv2.LINE_AA)
        cv2.rectangle(out, (14, 14), (w - 14, h - 14), red, 1)

    return out
