"""参数定义与预设（v3：恢复 v1 粒子观感 + 只遮头部 + 色调按录像采样调整）。

默认值来自 analysis/effect/camera_mask_parameters.json（游戏内 camera_mask 资产），
并按实机录像（analysis/effect/reference_measurements.md）调整了覆盖范围与色调。
"""

from dataclasses import dataclass, field, asdict
import json


@dataclass
class EffectParams:
    # ---------- 色调 ----------
    tint_color: str = "#C9973A"     # 遮蔽块颜色；游戏内粒子初始色为 #FF6F31
    tint_strength: float = 0.0      # 0 = 透明（块为黑色压暗 + 位移失真），1 = 完全着色

    # ---------- 发射器 0：块状遮挡（只覆盖头部） ----------
    e0_enabled: bool = True
    e0_max_particles: int = 20
    e0_emitter_duration: float = 1.0
    e0_birth_curve: list = field(default_factory=lambda: [
        [0.0, 78.8702393],
        [0.063228, 93.9698944],
        [0.182969, 34.9725494],
        [0.279478, 70.7804565],
        [0.477637, 64.7716522],
        [0.673765, 13.6929426],
        [0.789577, 81.7050323],
        [0.914637, 54.8233757],
    ])
    e0_life_min: float = 0.15
    e0_life_max: float = 0.30
    e0_size_min: float = 0.01
    e0_size_max: float = 0.12
    e0_size_scale: float = 0.30
    e0_box_x: float = 0.18          # 头部宽约 0.16 m
    e0_box_y: float = 0.20          # 只覆盖头部
    e0_box_z: float = 0.18
    e0_subuv: int = 13
    e0_frame_max: int = 15
    e0_max_alpha: float = 1.5
    e0_no_alpha_on_texture: float = 0.609272
    e0_alpha_exponent: float = 5.0

    # ---------- 发射器 1：屏幕空间失真（只覆盖头部） ----------
    e1_enabled: bool = True
    e1_max_particles: int = 210
    e1_birth_rate: float = 150.0
    e1_emitter_duration: float = 1.0
    e1_life_min: float = 1.0
    e1_life_max: float = 1.5
    e1_size_min_x: float = 0.01
    e1_size_max_x: float = 0.10
    e1_size_min_y: float = 0.01
    e1_size_max_y: float = 0.30
    e1_size_scale: float = 0.50
    e1_box_x: float = 0.16
    e1_box_y: float = 0.18
    e1_box_z: float = 0.18
    e1_alpha_curve: list = field(default_factory=lambda: [
        [0.0, 0.0],
        [0.039982, 1.0],
        [1.0, 0.0],
    ])

    # ---------- 材质 cyberspace_teleport_glitch 实例参数 ----------
    distortion_multiplier: float = 0.20
    distortion_size: float = 4.0
    sampled_distort_size_x: float = 0.10
    sampled_distort_size_y: float = 0.10
    lines_size: float = 500.0
    lines_distortion: float = 0.0
    use_reveal_mask: float = 1.0
    block_px: int = 0          # 额外参数：位移场块量化，0 = 关闭（游戏内无此项）

    # ---------- 挂载 ----------
    head_offset_x: float = 0.0
    head_offset_y: float = 0.02     # 正值向上：让遮蔽覆盖头顶、少压到脖子
    head_offset_z: float = 0.0
    face_width_m: float = 0.15   # 假设值：用于把米换算成像素

    # ---------- 监控后期 ----------
    scanline: float = 0.0
    chroma: float = 0.0
    noise: float = 0.0
    vignette: float = 0.0
    tear: float = 0.0
    hud: bool = False

    def to_json(self) -> str:
        return json.dumps(asdict(self), ensure_ascii=False, indent=2)

    @classmethod
    def from_json(cls, text: str) -> "EffectParams":
        data = json.loads(text)
        valid = {k: v for k, v in data.items() if k in cls.__dataclass_fields__}
        return cls(**valid)


def _preset(**overrides) -> EffectParams:
    p = EffectParams()
    for k, v in overrides.items():
        if not hasattr(p, k):
            raise KeyError(k)
        setattr(p, k, v)
    return p


PRESETS = {
    "透明（默认）": _preset(),
    "哑光琥珀": _preset(tint_color="#C9973A", tint_strength=0.85),
    "亮黄（v1 着色）": _preset(tint_color="#FFC247", tint_strength=0.85),
    "暖棕（录像采样）": _preset(tint_color="#906D4C", tint_strength=0.85),
    "提取橙 #FF6F31": _preset(tint_color="#FF6F31", tint_strength=0.85),
    "弱化": _preset(e0_max_particles=10, e1_max_particles=90,
                   distortion_multiplier=0.10),
    "强化": _preset(distortion_multiplier=0.32, e0_max_alpha=2.0),
    "监控画面": _preset(scanline=0.55, chroma=2.5, noise=0.10,
                       vignette=0.45, tear=0.20, hud=True),
}

DEFAULT_PRESET = "透明（默认）"
