"""面部跟踪：MediaPipe Face Landmarker + One Euro 滤波。

只输出效果需要的量：头部中心（像素）、头部尺度（像素/米）、头部欧拉角。
"""

from dataclasses import dataclass
import math
import numpy as np
import mediapipe as mp
from mediapipe.tasks import python as mp_python
from mediapipe.tasks.python import vision


LEFT_CHEEK = 234
RIGHT_CHEEK = 454
TOP = 10
CHIN = 152


class OneEuro:
    def __init__(self, min_cutoff=1.2, beta=0.02, d_cutoff=1.0):
        self.min_cutoff = min_cutoff
        self.beta = beta
        self.d_cutoff = d_cutoff
        self.x_prev = None
        self.dx_prev = 0.0
        self.t_prev = None

    @staticmethod
    def _alpha(cutoff, dt):
        tau = 1.0 / (2.0 * math.pi * cutoff)
        return 1.0 / (1.0 + tau / max(dt, 1e-6))

    def __call__(self, x, t):
        if self.x_prev is None:
            self.x_prev = x
            self.t_prev = t
            return x
        dt = max(t - self.t_prev, 1e-6)
        self.t_prev = t
        dx = (x - self.x_prev) / dt
        a_d = self._alpha(self.d_cutoff, dt)
        dx_hat = a_d * dx + (1.0 - a_d) * self.dx_prev
        cutoff = self.min_cutoff + self.beta * abs(dx_hat)
        a = self._alpha(cutoff, dt)
        x_hat = a * x + (1.0 - a) * self.x_prev
        self.x_prev = x_hat
        self.dx_prev = dx_hat
        return x_hat

    def reset(self):
        self.x_prev = None
        self.dx_prev = 0.0
        self.t_prev = None


@dataclass
class FaceState:
    found: bool = False
    cx: float = 0.0
    cy: float = 0.0
    width_px: float = 0.0
    height_px: float = 0.0
    yaw: float = 0.0
    pitch: float = 0.0
    roll: float = 0.0
    px_per_m: float = 0.0


class FaceTracker:
    def __init__(self, model_path, video_mode=True, num_faces=1):
        # 用字节缓冲加载，避免 Windows 下非 ASCII 路径导致底层打不开文件
        with open(model_path, "rb") as f:
            model_bytes = f.read()
        options = vision.FaceLandmarkerOptions(
            base_options=mp_python.BaseOptions(model_asset_buffer=model_bytes),
            running_mode=vision.RunningMode.VIDEO if video_mode else vision.RunningMode.IMAGE,
            num_faces=num_faces,
            output_facial_transformation_matrixes=True,
        )
        self.landmarker = vision.FaceLandmarker.create_from_options(options)
        self.video_mode = video_mode
        self._filters = {
            "cx": OneEuro(1.5, 0.02),
            "cy": OneEuro(1.5, 0.02),
            "w": OneEuro(1.0, 0.01),
            "yaw": OneEuro(1.0, 0.02),
            "pitch": OneEuro(1.0, 0.02),
            "roll": OneEuro(1.0, 0.02),
        }
        self._last_ts = 0

    def reset(self):
        for f in self._filters.values():
            f.reset()

    def process(self, frame_bgr, timestamp_s, face_width_m=0.15):
        h, w = frame_bgr.shape[:2]
        rgb = np.ascontiguousarray(frame_bgr[:, :, ::-1])
        image = mp.Image(image_format=mp.ImageFormat.SRGB, data=rgb)

        if self.video_mode:
            ts_ms = int(timestamp_s * 1000)
            if ts_ms <= self._last_ts:
                ts_ms = self._last_ts + 1
            self._last_ts = ts_ms
            result = self.landmarker.detect_for_video(image, ts_ms)
        else:
            result = self.landmarker.detect(image)

        state = FaceState()
        if not result.face_landmarks:
            return state

        lm = result.face_landmarks[0]
        pts = np.array([[p.x * w, p.y * h] for p in lm], dtype=np.float32)

        left, right = pts[LEFT_CHEEK], pts[RIGHT_CHEEK]
        top, chin = pts[TOP], pts[CHIN]

        width_px = float(np.hypot(*(right - left)))
        height_px = float(np.hypot(*(chin - top)))
        cx = float((left[0] + right[0]) * 0.5)
        cy = float((top[1] + chin[1]) * 0.5)

        yaw = pitch = roll = 0.0
        if result.facial_transformation_matrixes:
            m = np.array(result.facial_transformation_matrixes[0], dtype=np.float64)
            r = m[:3, :3]
            yaw = math.atan2(r[0, 2], r[2, 2])
            pitch = -math.asin(max(-1.0, min(1.0, r[1, 2])))
            roll = math.atan2(r[1, 0], r[1, 1])

        t = timestamp_s
        f = self._filters
        state.found = True
        state.cx = f["cx"](cx, t)
        state.cy = f["cy"](cy, t)
        state.width_px = f["w"](width_px, t)
        state.height_px = height_px
        state.yaw = f["yaw"](yaw, t)
        state.pitch = f["pitch"](pitch, t)
        state.roll = f["roll"](roll, t)
        state.px_per_m = state.width_px / max(face_width_m, 1e-6)
        return state
