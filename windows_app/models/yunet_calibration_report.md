# YuNet -> MediaPipe 标定报告

- 图像：599 张（YuNet 有人脸 465，MediaPipe 有人脸 141）
- 配对样本：163 个（门限剔除 102，过小剔除 0）
- 标定文件：`windows_app/models/yunet_calibration.json`

## 标定常数

| 常数 | 值 |
| --- | --- |
| width_from_bbox | 0.9424468218928195 |
| width_from_iod | 0.0 |
| center_x_offset | -0.008798703795634744 |
| center_y_offset | 0.056739577953755074 |
| height_from_bbox | 0.87739658972132 |
| yaw_sign | 1.0 |
| yaw_gain | 1.795790489843529 |
| pitch_sign | 1.0 |
| pitch_gain | 0.3051315039391316 |
| roll_sign | -1.0 |
| roll_gain | 1.54307153029096 |
| pitch_ratio_neutral | 0.7248847034446643 |
| yaw_iod_scale | 1.0 |
| _samples | 163 |
| _images | 599 |

## 残差（平均绝对 / 最大绝对，仅统计保留样本）

| 量 | 平均 | 最大 | 保留样本 |
| --- | --- | --- | --- |
| width_px | 4.8910 | 12.8051 | 135 |
| height_px | 5.6608 | 16.0122 | 147 |
| cx_px | 8.0643 | 158.1384 | - |
| cy_px | 4.0504 | 41.4609 | - |
| roll_rad | 0.1083 | 0.3206 | 153 |
| yaw_rad | 0.1086 | 0.3058 | 142 |
| pitch_rad | 0.1427 | 0.4345 | 161 |
| width_rel | 0.0578 | 0.1991 | 135 |

## 相关系数（5 点特征 vs MediaPipe 姿态）

| 姿态 | 相关系数 |
| --- | --- |
| roll | -0.665 |
| yaw | 0.884 |
| pitch | 0.583 |
