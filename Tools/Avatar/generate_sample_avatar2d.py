"""
BamEngine — 실행 가능한 샘플 2D 아바타(.bamavatar2d.json) 및 파츠 텍스처(.png) 생성기
- 외부 패키지(Pillow/NumPy) 없이 Python 표준 라이브러리(struct/zlib/json)만으로 동작한다.
- 생성된 .bamavatar2d.json을 에디터 엔티티의 Avatar2DComponent::assetPath에 지정하면
  인스펙터 파라미터 슬라이더 및 mediapipe_vmc_bridge.py(VMC UDP)로 즉시 구동할 수 있다.
- 눈 흰자(EyeWhiteL/R) 다각형에 클리핑되는 눈동자(IrisL/R) 파츠를 포함해 실시간 2D 클리핑 마스크를 즉시 검증할 수 있다.

사용 예:
  python Tools/Avatar/generate_sample_avatar2d.py --out Assets/Avatar2D/SampleAvatar2D
"""

import argparse
import json
import math
import os
import struct
import zlib


def _write_png_rgba(path: str, width: int, height: int, rgba_bytes: bytes):
    os.makedirs(os.path.dirname(path) or ".", exist_ok=True)

    def chunk(tag: bytes, data: bytes) -> bytes:
        crc = zlib.crc32(tag + data) & 0xFFFFFFFF
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", crc)

    raw = bytearray()
    stride = width * 4
    for y in range(height):
        raw.append(0)  # filter type 0
        raw.extend(rgba_bytes[y * stride : (y + 1) * stride])

    ihdr = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", zlib.compress(bytes(raw), 6)) + chunk(b"IEND", b"")
    with open(path, "wb") as f:
        f.write(png)


def _make_circle_rgba(size: int, r: int, g: int, b: int, border_rgb: tuple[int, int, int] = None) -> bytes:
    buf = bytearray(size * size * 4)
    cx = (size - 1) * 0.5
    cy = (size - 1) * 0.5
    rad = size * 0.46
    for y in range(size):
        for x in range(size):
            dx = x - cx
            dy = y - cy
            d = math.hypot(dx, dy)
            idx = (y * size + x) * 4
            if d <= rad:
                alpha = int(max(0.0, min(1.0, (rad - d) * 1.5)) * 255)
                if border_rgb and d > rad - max(2.0, size * 0.05):
                    cr, cg, cb = border_rgb
                else:
                    cr, cg, cb = r, g, b
                buf[idx : idx + 4] = bytes((cr, cg, cb, alpha))
    return bytes(buf)


def _quad_mesh(cx: float, cy: float, hw: float, hh: float):
    verts = [
        {"x": cx - hw, "y": cy - hh},
        {"x": cx + hw, "y": cy - hh},
        {"x": cx + hw, "y": cy + hh},
        {"x": cx - hw, "y": cy + hh},
    ]
    uvs = [
        {"x": 0.0, "y": 1.0},
        {"x": 1.0, "y": 1.0},
        {"x": 1.0, "y": 0.0},
        {"x": 0.0, "y": 0.0},
    ]
    indices = [0, 1, 2, 0, 2, 3]
    return verts, uvs, indices


def _disc_mesh(cx: float, cy: float, rx: float, ry: float, segments: int = 20):
    verts = [{"x": cx, "y": cy}]
    uvs = [{"x": 0.5, "y": 0.5}]
    indices = []
    for i in range(segments):
        ang = (2.0 * math.pi * i) / segments
        cs, sn = math.cos(ang), math.sin(ang)
        verts.append({"x": cx + cs * rx, "y": cy + sn * ry})
        uvs.append({"x": 0.5 + cs * 0.46, "y": 0.5 - sn * 0.46})
        nxt = 1 + ((i + 1) % segments)
        indices.extend([0, 1 + i, nxt])
    return verts, uvs, indices


def generate_sample_avatar2d(out_dir: str, asset_name: str):
    os.makedirs(out_dir, exist_ok=True)
    face_tex = os.path.join(out_dir, "face.png")
    sclera_tex = os.path.join(out_dir, "sclera.png")
    eye_tex = os.path.join(out_dir, "eye.png")
    mouth_tex = os.path.join(out_dir, "mouth.png")

    _write_png_rgba(face_tex, 128, 128, _make_circle_rgba(128, 255, 224, 198, (215, 170, 145)))
    _write_png_rgba(sclera_tex, 64, 64, _make_circle_rgba(64, 248, 250, 255, (185, 172, 180)))
    _write_png_rgba(eye_tex, 64, 64, _make_circle_rgba(64, 52, 92, 180, (20, 28, 56)))
    _write_png_rgba(mouth_tex, 64, 64, _make_circle_rgba(64, 215, 92, 108, (150, 50, 68)))

    face_v, face_uv, face_i = _disc_mesh(0.0, 0.0, 0.92, 0.92, 24)
    sclera_l_v, sclera_l_uv, sclera_l_i = _quad_mesh(-0.35, 0.18, 0.19, 0.16)
    sclera_r_v, sclera_r_uv, sclera_r_i = _quad_mesh(0.35, 0.18, 0.19, 0.16)
    iris_l_v, iris_l_uv, iris_l_i = _quad_mesh(-0.35, 0.18, 0.13, 0.15)
    iris_r_v, iris_r_uv, iris_r_i = _quad_mesh(0.35, 0.18, 0.13, 0.15)
    mouth_v, mouth_uv, mouth_i = _quad_mesh(0.0, -0.35, 0.22, 0.10)

    def zero_offs(n: int = 4):
        return [{"x": 0.0, "y": 0.0} for _ in range(n)]

    blink_offs = [
        {"x": 0.0, "y": 0.152},
        {"x": 0.0, "y": 0.152},
        {"x": 0.0, "y": -0.152},
        {"x": 0.0, "y": -0.152},
    ]
    gaze_left_offs = [{"x": -0.12, "y": 0.0} for _ in range(4)]
    gaze_right_offs = [{"x": 0.12, "y": 0.0} for _ in range(4)]
    gaze_down_offs = [{"x": 0.0, "y": -0.10} for _ in range(4)]
    gaze_up_offs = [{"x": 0.0, "y": 0.10} for _ in range(4)]
    mouth_open_offs = [
        {"x": 0.0, "y": -0.18},
        {"x": 0.0, "y": -0.18},
        {"x": 0.0, "y": 0.06},
        {"x": 0.0, "y": 0.06},
    ]
    mouth_smile_offs = [
        {"x": -0.08, "y": 0.05},
        {"x": 0.08, "y": 0.05},
        {"x": 0.08, "y": 0.04},
        {"x": -0.08, "y": 0.04},
    ]

    asset = {
        "format": "bam_avatar2d_v1",
        "name": asset_name,
        "parameters": [
            {"id": "ParamHeadRoll", "min_val": -1.0, "max_val": 1.0, "default_val": 0.0},
            {"id": "ParamEyeX", "min_val": -1.0, "max_val": 1.0, "default_val": 0.0},
            {"id": "ParamEyeY", "min_val": -1.0, "max_val": 1.0, "default_val": 0.0},
            {"id": "ParamCheekSquish", "min_val": 0.0, "max_val": 1.0, "default_val": 0.0},
            {"id": "ParamEyeBlinkL", "min_val": 0.0, "max_val": 1.0, "default_val": 0.0},
            {"id": "ParamEyeBlinkR", "min_val": 0.0, "max_val": 1.0, "default_val": 0.0},
            {"id": "ParamMouthOpenY", "min_val": 0.0, "max_val": 1.0, "default_val": 0.0},
            {"id": "ParamMouthSmile", "min_val": 0.0, "max_val": 1.0, "default_val": 0.0},
        ],
        "rotation_deformers": [
            {
                "id": "RotHead",
                "parent_deformer_id": "",
                "pivot": {"x": 0.0, "y": -0.8},
                "driver_param_id": "ParamHeadRoll",
                "min_angle_rad": -0.45,
                "max_angle_rad": 0.45,
            }
        ],
        "warp_deformers": [
            {
                "id": "WarpCheek",
                "parent_deformer_id": "RotHead",
                "bounds_min": {"x": -1.0, "y": -1.0},
                "bounds_max": {"x": 1.0, "y": 1.0},
                "driver_param_id": "ParamCheekSquish",
                "corner_deltas": [
                    {"x": -0.08, "y": 0.04},
                    {"x": 0.08, "y": 0.04},
                    {"x": 0.0, "y": 0.0},
                    {"x": 0.0, "y": 0.0},
                ],
            }
        ],
        "parts": [
            {
                "id": "FaceBase",
                "texture_path": "face.png",
                "parent_deformer_id": "WarpCheek",
                "draw_order": 10,
                "opacity": 1.0,
                "clipping_mask_part_id": "",
                "visible": True,
                "base_vertices": face_v,
                "uvs": face_uv,
                "indices": face_i,
                "param_keyforms": {},
            },
            {
                "id": "EyeWhiteL",
                "texture_path": "sclera.png",
                "parent_deformer_id": "RotHead",
                "draw_order": 18,
                "opacity": 1.0,
                "clipping_mask_part_id": "FaceBase",
                "visible": True,
                "base_vertices": sclera_l_v,
                "uvs": sclera_l_uv,
                "indices": sclera_l_i,
                "param_keyforms": {
                    "ParamEyeBlinkL": [
                        {"param_value": 0.0, "vertex_offsets": zero_offs()},
                        {"param_value": 1.0, "vertex_offsets": blink_offs},
                    ]
                },
            },
            {
                "id": "EyeWhiteR",
                "texture_path": "sclera.png",
                "parent_deformer_id": "RotHead",
                "draw_order": 19,
                "opacity": 1.0,
                "clipping_mask_part_id": "FaceBase",
                "visible": True,
                "base_vertices": sclera_r_v,
                "uvs": sclera_r_uv,
                "indices": sclera_r_i,
                "param_keyforms": {
                    "ParamEyeBlinkR": [
                        {"param_value": 0.0, "vertex_offsets": zero_offs()},
                        {"param_value": 1.0, "vertex_offsets": blink_offs},
                    ]
                },
            },
            {
                "id": "IrisL",
                "texture_path": "eye.png",
                "parent_deformer_id": "RotHead",
                "draw_order": 20,
                "opacity": 1.0,
                "clipping_mask_part_id": "EyeWhiteL",
                "visible": True,
                "base_vertices": iris_l_v,
                "uvs": iris_l_uv,
                "indices": iris_l_i,
                "param_keyforms": {
                    "ParamEyeX": [
                        {"param_value": -1.0, "vertex_offsets": gaze_left_offs},
                        {"param_value": 0.0, "vertex_offsets": zero_offs()},
                        {"param_value": 1.0, "vertex_offsets": gaze_right_offs},
                    ],
                    "ParamEyeY": [
                        {"param_value": -1.0, "vertex_offsets": gaze_down_offs},
                        {"param_value": 0.0, "vertex_offsets": zero_offs()},
                        {"param_value": 1.0, "vertex_offsets": gaze_up_offs},
                    ],
                },
            },
            {
                "id": "IrisR",
                "texture_path": "eye.png",
                "parent_deformer_id": "RotHead",
                "draw_order": 21,
                "opacity": 1.0,
                "clipping_mask_part_id": "EyeWhiteR",
                "visible": True,
                "base_vertices": iris_r_v,
                "uvs": iris_r_uv,
                "indices": iris_r_i,
                "param_keyforms": {
                    "ParamEyeX": [
                        {"param_value": -1.0, "vertex_offsets": gaze_left_offs},
                        {"param_value": 0.0, "vertex_offsets": zero_offs()},
                        {"param_value": 1.0, "vertex_offsets": gaze_right_offs},
                    ],
                    "ParamEyeY": [
                        {"param_value": -1.0, "vertex_offsets": gaze_down_offs},
                        {"param_value": 0.0, "vertex_offsets": zero_offs()},
                        {"param_value": 1.0, "vertex_offsets": gaze_up_offs},
                    ],
                },
            },
            {
                "id": "Mouth",
                "texture_path": "mouth.png",
                "parent_deformer_id": "WarpCheek",
                "draw_order": 30,
                "opacity": 1.0,
                "clipping_mask_part_id": "FaceBase",
                "visible": True,
                "base_vertices": mouth_v,
                "uvs": mouth_uv,
                "indices": mouth_i,
                "param_keyforms": {
                    "ParamMouthOpenY": [
                        {"param_value": 0.0, "vertex_offsets": zero_offs()},
                        {"param_value": 1.0, "vertex_offsets": mouth_open_offs},
                    ],
                    "ParamMouthSmile": [
                        {"param_value": 0.0, "vertex_offsets": zero_offs()},
                        {"param_value": 1.0, "vertex_offsets": mouth_smile_offs},
                    ],
                },
            },
        ],
        "tracking_bindings": [
            {"source_key": "headRoll", "target_param_id": "ParamHeadRoll", "scale": 1.4, "offset": 0.0, "invert": False},
            {"source_key": "headYaw", "target_param_id": "ParamEyeX", "scale": 1.8, "offset": 0.0, "invert": False},
            {"source_key": "headPitch", "target_param_id": "ParamEyeY", "scale": 1.8, "offset": 0.0, "invert": True},
            {"source_key": "eyeBlinkLeft", "target_param_id": "ParamEyeBlinkL", "scale": 1.0, "offset": 0.0, "invert": False},
            {"source_key": "eyeBlinkRight", "target_param_id": "ParamEyeBlinkR", "scale": 1.0, "offset": 0.0, "invert": False},
            {"source_key": "jawOpen", "target_param_id": "ParamMouthOpenY", "scale": 1.0, "offset": 0.0, "invert": False},
            {"source_key": "mouthSmileLeft", "target_param_id": "ParamMouthSmile", "scale": 1.0, "offset": 0.0, "invert": False},
            {"source_key": "mouthSmileLeft", "target_param_id": "ParamCheekSquish", "scale": 0.8, "offset": 0.0, "invert": False},
        ],
    }

    asset_path = os.path.join(out_dir, f"{asset_name}.bamavatar2d.json")
    with open(asset_path, "w", encoding="utf-8") as f:
        json.dump(asset, f, indent=2)
    print(f"[Avatar2D] Sample 2D avatar generated: {asset_path}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description="Generate a ready-to-run BamEngine .bamavatar2d.json sample")
    parser.add_argument("--out", default="Assets/Avatar2D/SampleAvatar2D")
    parser.add_argument("--name", default="SampleAvatar2D")
    args = parser.parse_args()
    generate_sample_avatar2d(args.out, args.name)
