"""
BamEngine Track B3 (Upgraded) — MediaPipe Face + Pose + Hand -> VMC Protocol (OSC over UDP) Bridge

엔진 코어 C++ 의존성 0개 원칙을 유지하면서, 외부 Python 워커가 웹캠(또는 --synthetic / --self-test)에서:
  1) 공식 MediaPipe .task 모델 3종(Face / Pose / Hand) 자동 다운로드 준비 (Saved/Models/MediaPipe/)
  2) 중립 포즈 캘리브레이션 (웹캠 설치 각도에 따른 고개·상체 초기 기울기 정면 영점 보정, 단축키 'C' 재보정 / 'R' 초기화)
  3) 상반신(Spine, Chest, Neck, Head) + 양팔(UpperArm, LowerArm) + 양손/손가락(Hand + 30 Finger Bones) + 52 ARKit 표정 VMC 송신
  4) VmcTrackingReceiver 4096바이트 UDP 버퍼 절단 방지를 위한 자동 다중 OSC #bundle 분할(< 3200B) 송신

사용 예:
  1) 실제 웹캠 구동 (최초 실행 시 모델 자동 다운로드, 프리뷰 창 단축키 C=정면보정, M=거울반전, Q=종료):
     python Tools/Avatar/mediapipe_vmc_bridge.py --port 39539 --preview
  2) 웹캠 없이 상반신·팔 흔들기·손·표정 VMC 통합 스트림 시연:
     python Tools/Avatar/mediapipe_vmc_bridge.py --synthetic --port 39539 --seconds 10
  3) 오프라인 수식·캘리브레이션·OSC 분할 패킷 자체 검증:
     python Tools/Avatar/mediapipe_vmc_bridge.py --self-test
"""

from __future__ import annotations

import argparse
import concurrent.futures
import math
import os
import socket
import struct
import sys
import threading
import time
import urllib.request
from typing import Dict, List, Optional, Tuple

QuatXYZW = Tuple[float, float, float, float]
Vec3 = Tuple[float, float, float]

MODEL_URLS: Dict[str, str] = {
    "face": "https://storage.googleapis.com/mediapipe-models/face_landmarker/face_landmarker/float16/1/face_landmarker.task",
    "pose": "https://storage.googleapis.com/mediapipe-models/pose_landmarker/pose_landmarker_lite/float16/1/pose_landmarker_lite.task",
    "hand": "https://storage.googleapis.com/mediapipe-models/hand_landmarker/hand_landmarker/float16/1/hand_landmarker.task",
}

MODEL_FILENAMES: Dict[str, str] = {
    "face": "face_landmarker.task",
    "pose": "pose_landmarker_lite.task",
    "hand": "hand_landmarker.task",
}

MAX_UDP_BUNDLE_BYTES = 3200


# ==============================================================================
# 1. OSC 1.0 / VMC Protocol Encoder & Safe Multi-Bundle Splitter
# ==============================================================================
def _pad4(data: bytes) -> bytes:
    rem = len(data) % 4
    return data if rem == 0 else data + (b"\x00" * (4 - rem))


def _osc_str(s: str) -> bytes:
    return _pad4(s.encode("utf-8") + b"\x00")


def encode_osc_message(address: str, args: list) -> bytes:
    tags = [","]
    payload = bytearray()
    for a in args:
        if isinstance(a, bool):
            tags.append("T" if a else "F")
        elif isinstance(a, int):
            tags.append("i")
            payload.extend(struct.pack(">i", a))
        elif isinstance(a, float):
            tags.append("f")
            payload.extend(struct.pack(">f", a if math.isfinite(a) else 0.0))
        elif isinstance(a, str):
            tags.append("s")
            payload.extend(_osc_str(a))
        else:
            raise TypeError(f"Unsupported OSC arg type: {type(a)}")
    return _osc_str(address) + _osc_str("".join(tags)) + bytes(payload)


def encode_osc_bundle(messages: List[bytes], timetag: int = 1) -> bytes:
    out = bytearray(b"#bundle\x00")
    out.extend(struct.pack(">Q", timetag))
    for msg in messages:
        out.extend(struct.pack(">I", len(msg)))
        out.extend(msg)
    return bytes(out)


def build_vmc_datagrams(bone_quats: Dict[str, QuatXYZW], blendshapes: Dict[str, float], ok_flag: int = 1) -> List[bytes]:
    """VmcTrackingReceiver의 4096B UDP 수신 버퍼를 초과하지 않도록 안전하게 <3200B 다중 번들로 분할한다."""
    timetag = int(time.time() * 1_000_000)
    datagrams: List[bytes] = []
    cur_msgs: List[bytes] = []
    cur_bytes = 16  # "#bundle\0" + uint64 timetag

    def flush() -> None:
        nonlocal cur_msgs, cur_bytes
        if cur_msgs:
            datagrams.append(encode_osc_bundle(cur_msgs, timetag))
            cur_msgs = []
            cur_bytes = 16

    def push(msg: bytes) -> None:
        nonlocal cur_bytes
        entry_len = 4 + len(msg)
        if cur_msgs and (cur_bytes + entry_len) > MAX_UDP_BUNDLE_BYTES:
            flush()
        cur_msgs.append(msg)
        cur_bytes += entry_len

    push(encode_osc_message("/VMC/Ext/OK", [int(ok_flag)]))
    for bone_name, (qx, qy, qz, qw) in bone_quats.items():
        push(encode_osc_message("/VMC/Ext/Bone/Pos", [str(bone_name), 0.0, 0.0, 0.0, float(qx), float(qy), float(qz), float(qw)]))

    if blendshapes:
        for blend_name, val in blendshapes.items():
            push(encode_osc_message("/VMC/Ext/Blend/Val", [str(blend_name), float(val)]))
        push(encode_osc_message("/VMC/Ext/Blend/Apply", []))

    flush()
    return datagrams


# ==============================================================================
# 2. Vector & Quaternion Math (BamEngine / Unity VMC Left-Handed Y-Up Compatible)
# ==============================================================================
def quat_identity() -> QuatXYZW:
    return (0.0, 0.0, 0.0, 1.0)


def quat_normalize(q: QuatXYZW) -> QuatXYZW:
    x, y, z, w = q
    n = math.sqrt(x * x + y * y + z * z + w * w)
    if not math.isfinite(n) or n < 1e-8:
        return (0.0, 0.0, 0.0, 1.0)
    return (x / n, y / n, z / n, w / n)


def quat_conjugate(q: QuatXYZW) -> QuatXYZW:
    x, y, z, w = quat_normalize(q)
    return (-x, -y, -z, w)


def quat_mul(a: QuatXYZW, b: QuatXYZW) -> QuatXYZW:
    ax, ay, az, aw = a
    bx, by, bz, bw = b
    return quat_normalize((
        aw * bx + ax * bw + ay * bz - az * by,
        aw * by - ax * bz + ay * bw + az * bx,
        aw * bz + ax * by - ay * bx + az * bw,
        aw * bw - ax * bx - ay * by - az * bz,
    ))


def quat_axis_angle(axis: Vec3, angle_rad: float) -> QuatXYZW:
    u = vec_normalize(axis, (0.0, 1.0, 0.0))
    half = 0.5 * angle_rad
    s = math.sin(half)
    return quat_normalize((u[0] * s, u[1] * s, u[2] * s, math.cos(half)))


def quat_slerp(a: QuatXYZW, b: QuatXYZW, t: float) -> QuatXYZW:
    t = max(0.0, min(1.0, t))
    ax, ay, az, aw = quat_normalize(a)
    bx, by, bz, bw = quat_normalize(b)
    dot = ax * bx + ay * by + az * bz + aw * bw
    if dot < 0.0:
        bx, by, bz, bw = -bx, -by, -bz, -bw
        dot = -dot
    if dot > 0.9995:
        return quat_normalize((ax + (bx - ax) * t, ay + (by - ay) * t, az + (bz - az) * t, aw + (bw - aw) * t))
    theta_0 = math.acos(max(-1.0, min(1.0, dot)))
    sin_0 = math.sin(theta_0)
    theta = theta_0 * t
    s0 = math.cos(theta) - dot * math.sin(theta) / sin_0
    s1 = math.sin(theta) / sin_0
    return quat_normalize((ax * s0 + bx * s1, ay * s0 + by * s1, az * s0 + bz * s1, aw * s0 + bw * s1))


def quat_rotate_vec(q: QuatXYZW, v: Vec3) -> Vec3:
    qx, qy, qz, qw = q
    vx, vy, vz = v
    tx = 2.0 * (qy * vz - qz * vy)
    ty = 2.0 * (qz * vx - qx * vz)
    tz = 2.0 * (qx * vy - qy * vx)
    return (
        vx + qw * tx + (qy * tz - qz * ty),
        vy + qw * ty + (qz * tx - qx * tz),
        vz + qw * tz + (qx * ty - qy * tx),
    )


def vec_sub(a: Vec3, b: Vec3) -> Vec3:
    return (a[0] - b[0], a[1] - b[1], a[2] - b[2])


def vec_dot(a: Vec3, b: Vec3) -> float:
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]


def vec_cross(a: Vec3, b: Vec3) -> Vec3:
    return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])


def vec_len(v: Vec3) -> float:
    return math.sqrt(vec_dot(v, v))


def vec_normalize(v: Vec3, fallback: Vec3 = (0.0, 1.0, 0.0)) -> Vec3:
    n = vec_len(v)
    if not math.isfinite(n) or n < 1e-7:
        return fallback
    return (v[0] / n, v[1] / n, v[2] / n)


def quat_from_two_vectors(from_dir: Vec3, to_dir: Vec3) -> QuatXYZW:
    u = vec_normalize(from_dir, (1.0, 0.0, 0.0))
    v = vec_normalize(to_dir, u)
    d = max(-1.0, min(1.0, vec_dot(u, v)))
    if d > 0.99999:
        return quat_identity()
    if d < -0.99999:
        ortho = (0.0, 1.0, 0.0) if abs(u[1]) < 0.8 else (0.0, 0.0, 1.0)
        axis = vec_normalize(vec_cross(u, ortho), (0.0, 1.0, 0.0))
        return (axis[0], axis[1], axis[2], 0.0)
    cx, cy, cz = vec_cross(u, v)
    return quat_normalize((cx, cy, cz, 1.0 + d))


def rot_matrix_to_quat_xyzw(m) -> QuatXYZW:
    """3x3(또는 4x4 좌상단) 회전 행렬 -> 정규화된 쿼터니언 (x, y, z, w)"""
    m00, m01, m02 = float(m[0][0]), float(m[0][1]), float(m[0][2])
    m10, m11, m12 = float(m[1][0]), float(m[1][1]), float(m[1][2])
    m20, m21, m22 = float(m[2][0]), float(m[2][1]), float(m[2][2])
    tr = m00 + m11 + m22
    if tr > 0.0:
        s = math.sqrt(tr + 1.0) * 2.0
        w, x, y, z = 0.25 * s, (m21 - m12) / s, (m02 - m20) / s, (m10 - m01) / s
    elif m00 > m11 and m00 > m22:
        s = math.sqrt(1.0 + m00 - m11 - m22) * 2.0
        w, x, y, z = (m21 - m12) / s, 0.25 * s, (m01 + m10) / s, (m02 + m20) / s
    elif m11 > m22:
        s = math.sqrt(1.0 + m11 - m00 - m22) * 2.0
        w, x, y, z = (m02 - m20) / s, (m01 + m10) / s, 0.25 * s, (m12 + m21) / s
    else:
        s = math.sqrt(1.0 + m22 - m00 - m11) * 2.0
        w, x, y, z = (m10 - m01) / s, (m02 + m20) / s, (m12 + m21) / s, 0.25 * s
    return quat_normalize((x, y, z, w))


def quat_from_basis(col_x: Vec3, col_y: Vec3, col_z: Vec3) -> QuatXYZW:
    m = (
        (col_x[0], col_y[0], col_z[0]),
        (col_x[1], col_y[1], col_z[1]),
        (col_x[2], col_y[2], col_z[2]),
    )
    return rot_matrix_to_quat_xyzw(m)


# ==============================================================================
# 3. Neutral Pose Calibrator & Temporal Bone Smoother
# ==============================================================================
class NeutralPoseCalibrator:
    """웹캠 설치 각도(모니터 상단/하단)에 의한 상시 고개·상체 기울기를 제거하는 정면 영점 보정기."""

    def __init__(self, target_samples: int = 20):
        self.target_samples = max(0, int(target_samples))
        self.head_neutral: QuatXYZW = quat_identity()
        self.torso_neutral: QuatXYZW = quat_identity()
        self._collecting = self.target_samples > 0
        self._head_acc = [0.0, 0.0, 0.0, 0.0]
        self._torso_acc = [0.0, 0.0, 0.0, 0.0]
        self._head_count = 0
        self._torso_count = 0
        self.calibrated = False

    def request_calibration(self, samples: int = 12) -> None:
        self.target_samples = max(1, int(samples))
        self._collecting = True
        self._head_acc = [0.0, 0.0, 0.0, 0.0]
        self._torso_acc = [0.0, 0.0, 0.0, 0.0]
        self._head_count = 0
        self._torso_count = 0

    def reset_to_identity(self) -> None:
        self._collecting = False
        self.head_neutral = quat_identity()
        self.torso_neutral = quat_identity()
        self.calibrated = False

    @staticmethod
    def _accumulate(acc: List[float], q: QuatXYZW) -> None:
        qn = quat_normalize(q)
        if acc[0] * qn[0] + acc[1] * qn[1] + acc[2] * qn[2] + acc[3] * qn[3] < 0.0:
            qn = (-qn[0], -qn[1], -qn[2], -qn[3])
        for i in range(4):
            acc[i] += qn[i]

    def observe_and_apply(self, raw_head: Optional[QuatXYZW], raw_torso: Optional[QuatXYZW]) -> Tuple[Optional[QuatXYZW], Optional[QuatXYZW]]:
        if self._collecting:
            if raw_head is not None:
                self._accumulate(self._head_acc, raw_head)
                self._head_count += 1
            if raw_torso is not None:
                self._accumulate(self._torso_acc, raw_torso)
                self._torso_count += 1

            if self._head_count >= self.target_samples or (raw_head is None and self._torso_count >= self.target_samples):
                if self._head_count > 0:
                    self.head_neutral = quat_normalize(tuple(self._head_acc))  # type: ignore[arg-type]
                if self._torso_count > 0:
                    self.torso_neutral = quat_normalize(tuple(self._torso_acc))  # type: ignore[arg-type]
                self._collecting = False
                self.calibrated = True
                print("[MediaPipeVMC] Neutral pose calibrated (front zero-point locked).")

        cal_head = quat_mul(quat_conjugate(self.head_neutral), raw_head) if raw_head is not None else None
        cal_torso = quat_mul(quat_conjugate(self.torso_neutral), raw_torso) if raw_torso is not None else None
        return cal_head, cal_torso

    @property
    def is_calibrating(self) -> bool:
        return self._collecting


def quat_angle_rad(a: QuatXYZW, b: QuatXYZW) -> float:
    an = quat_normalize(a)
    bn = quat_normalize(b)
    dot = abs(an[0] * bn[0] + an[1] * bn[1] + an[2] * bn[2] + an[3] * bn[3])
    return 2.0 * math.acos(max(-1.0, min(1.0, dot)))


def _one_euro_alpha(dt: float, cutoff_hz: float) -> float:
    dt = max(1.0e-4, float(dt))
    cutoff_hz = max(1.0e-3, float(cutoff_hz))
    tau = 1.0 / (2.0 * math.pi * cutoff_hz)
    return 1.0 / (1.0 + tau / dt)


class OneEuroScalarFilter:
    """속도 적응형 1-Euro 스칼라 필터: 정지 시 미세 떨림을 억제하고 빠른 표정 변화 시 지연을 즉시 제거한다."""

    def __init__(self, min_cutoff: float = 2.4, beta: float = 0.65, d_cutoff: float = 1.5):
        self.min_cutoff = min_cutoff
        self.beta = beta
        self.d_cutoff = d_cutoff
        self._x: Optional[float] = None
        self._dx: float = 0.0

    def filter(self, value: float, dt: float) -> float:
        v = float(value)
        if self._x is None or dt <= 0.0:
            self._x = v
            self._dx = 0.0
            return v
        raw_dx = (v - self._x) / max(dt, 1.0e-4)
        a_d = _one_euro_alpha(dt, self.d_cutoff)
        self._dx = self._dx + a_d * (raw_dx - self._dx)
        cutoff = self.min_cutoff + self.beta * abs(self._dx)
        a = _one_euro_alpha(dt, cutoff)
        self._x = self._x + a * (v - self._x)
        return self._x


class OneEuroQuatFilter:
    """각속도(rad/s) 적응형 1-Euro 쿼터니언 회전 필터 (Casiez et al. CHI 2012 기반 회전 확장)."""

    def __init__(self, min_cutoff: float = 1.7, beta: float = 0.42, d_cutoff: float = 1.5):
        self.min_cutoff = min_cutoff
        self.beta = beta
        self.d_cutoff = d_cutoff
        self._q: Optional[QuatXYZW] = None
        self._omega: float = 0.0

    def filter(self, target: QuatXYZW, dt: float) -> QuatXYZW:
        qn = quat_normalize(target)
        if self._q is None or dt <= 0.0:
            self._q = qn
            self._omega = 0.0
            return qn
        ang_vel = quat_angle_rad(self._q, qn) / max(dt, 1.0e-4)
        a_d = _one_euro_alpha(dt, self.d_cutoff)
        self._omega = self._omega + a_d * (ang_vel - self._omega)
        cutoff = self.min_cutoff + self.beta * abs(self._omega)
        a = _one_euro_alpha(dt, cutoff)
        self._q = quat_slerp(self._q, qn, a)
        return self._q


class BonePoseSmoother:
    """본·표정 통합 1-Euro 적응형 필터 (기존 smooth 파라미터를 기준 컷오프 배율로 매핑)."""

    def __init__(self, alpha: float = 0.55, beta: float = 0.42):
        responsiveness = max(0.1, min(2.0, float(alpha) / 0.55))
        self.bone_min_cutoff = 1.65 * responsiveness
        self.bone_beta = max(0.05, float(beta))
        self.blend_min_cutoff = 2.6 * responsiveness
        self.blend_beta = max(0.1, float(beta) * 1.45)
        self._bone_filters: Dict[str, OneEuroQuatFilter] = {}
        self._blend_filters: Dict[str, OneEuroScalarFilter] = {}

    def smooth_map(self, incoming: Dict[str, QuatXYZW], dt: float = 1.0 / 60.0) -> Dict[str, QuatXYZW]:
        out: Dict[str, QuatXYZW] = {}
        for name, target in incoming.items():
            flt = self._bone_filters.get(name)
            if flt is None:
                # 손가락/머리는 몸통보다 미세 반응성이 높도록 기본 컷오프를 소폭 높인다.
                scale = 1.25 if ("Head" in name or "Neck" in name or "Thumb" in name or "Index" in name or "Middle" in name or "Ring" in name or "Little" in name) else 1.0
                flt = OneEuroQuatFilter(self.bone_min_cutoff * scale, self.bone_beta)
                self._bone_filters[name] = flt
            out[name] = flt.filter(target, dt)
        return out

    def smooth_blends(self, incoming: Dict[str, float], dt: float = 1.0 / 60.0) -> Dict[str, float]:
        out: Dict[str, float] = {}
        for name, val in incoming.items():
            flt = self._blend_filters.get(name)
            if flt is None:
                # 눈 깜빡임·입 개폐는 지각 지연에 가장 민감하므로 빠른 컷오프를 부여한다.
                fast = 1.35 if ("Blink" in name or "jaw" in name or "mouth" in name) else 1.0
                flt = OneEuroScalarFilter(self.blend_min_cutoff * fast, self.blend_beta * fast)
                self._blend_filters[name] = flt
            out[name] = flt.filter(val, dt)
        return out


# ==============================================================================
# 4. Upper-Body, Arm, Hand & 30-Finger 3D Kinematics Solver
# ==============================================================================
def mp_point_to_avatar_space(x_mp: float, y_mp: float, z_mp: float, mirror: bool) -> Vec3:
    """
    MediaPipe world_landmarks (+X image-right, +Y down, +Z away-from-camera) ->
    BamEngine +Z-facing Avatar Space (+X avatar-right/screen-left, +Y up, +Z toward-camera).
    mirror=True(기본 거울 모드)에서는 사용자의 오른팔(x_mp < 0, 화면 우측)이 아바타의 화면 우측 팔(LeftUpperArm, -X)로 매핑된다.
    """
    ax = float(x_mp) if mirror else -float(x_mp)
    return (ax, -float(y_mp), -float(z_mp))


def convert_face_quat_to_avatar(raw_mp_quat: QuatXYZW, mirror: bool) -> QuatXYZW:
    qx, qy, qz, qw = quat_normalize(raw_mp_quat)
    if not mirror:
        return quat_normalize((qx, -qy, -qz, qw))
    return (qx, qy, qz, qw)


def split_head_to_neck_and_head(calibrated_head: QuatXYZW, neck_ratio: float = 0.35) -> Tuple[QuatXYZW, QuatXYZW]:
    neck_q = quat_slerp(quat_identity(), calibrated_head, neck_ratio)
    head_local_q = quat_mul(quat_conjugate(neck_q), calibrated_head)
    return neck_q, head_local_q


def make_idle_relaxed_arm_quats(down_deg: float = 68.0) -> Tuple[QuatXYZW, QuatXYZW]:
    """팔이 웹캠 프레임 밖일 때 수평 T-포즈 대신 자연스럽게 차렷/A-포즈로 내려가도록 하는 휴식 회전."""
    rad = math.radians(max(0.0, min(85.0, down_deg)))
    # LeftUpperArm(-X -> -Y): +Z 회전 / RightUpperArm(+X -> -Y): -Z 회전
    left_idle = quat_axis_angle((0.0, 0.0, 1.0), rad)
    right_idle = quat_axis_angle((0.0, 0.0, 1.0), -rad)
    return left_idle, right_idle


def solve_pose_upper_body_and_arms(
    world_landmarks,
    mirror: bool,
    calibrator: NeutralPoseCalibrator,
    idle_arm_down_deg: float = 68.0,
    vis_threshold: float = 0.45,
    prev_arm_state: Optional[Dict[str, QuatXYZW]] = None,
) -> Tuple[Dict[str, QuatXYZW], Dict[str, QuatXYZW]]:
    """
    MediaPipe Pose world_landmarks(33점)에서:
      - Spine, Chest 로컬 회전
      - LeftUpperArm, LeftLowerArm, RightUpperArm, RightLowerArm 로컬 회전
    및 손목 연결을 위한 양측 LowerArm의 캐릭터 공간 누적 회전(world_arm_quats)을 반환한다.
    """
    bones: Dict[str, QuatXYZW] = {}
    world_quats: Dict[str, QuatXYZW] = {}

    def pt(idx: int) -> Vec3:
        lm = world_landmarks[idx]
        return mp_point_to_avatar_space(lm.x, lm.y, lm.z, mirror)

    def vis(idx: int) -> float:
        lm = world_landmarks[idx]
        v = getattr(lm, "visibility", 1.0)
        return float(v) if v is not None else 1.0

    # MediaPipe Pose 인덱스: 11=LeftShoulder, 12=RightShoulder, 13=LeftElbow, 14=RightElbow, 15=LeftWrist, 16=RightWrist, 23=LeftHip, 24=RightHip
    # mirror=True 시 사용자 우측(12,14,16, 화면 우측) -> 아바타 LeftArm(-X) / 사용자 좌측(11,13,15, 화면 좌측) -> 아바타 RightArm(+X)
    if mirror:
        av_left_idx = (12, 14, 16)
        av_right_idx = (11, 13, 15)
        sh_av_left, sh_av_right = pt(12), pt(11)
        hip_av_left, hip_av_right = pt(24), pt(23)
    else:
        av_left_idx = (11, 13, 15)
        av_right_idx = (12, 14, 16)
        sh_av_left, sh_av_right = pt(11), pt(12)
        hip_av_left, hip_av_right = pt(23), pt(24)

    # 1) 상체(Spine + Chest) 기울기 및 어깨 비틀림 계산
    torso_world_q = quat_identity()
    if vis(11) >= 0.35 and vis(12) >= 0.35:
        sh_mid = (0.5 * (sh_av_left[0] + sh_av_right[0]), 0.5 * (sh_av_left[1] + sh_av_right[1]), 0.5 * (sh_av_left[2] + sh_av_right[2]))
        if vis(23) >= 0.25 and vis(24) >= 0.25:
            hip_mid = (0.5 * (hip_av_left[0] + hip_av_right[0]), 0.5 * (hip_av_left[1] + hip_av_right[1]), 0.5 * (hip_av_left[2] + hip_av_right[2]))
            up_axis = vec_normalize(vec_sub(sh_mid, hip_mid), (0.0, 1.0, 0.0))
        else:
            up_axis = (0.0, 1.0, 0.0)

        right_raw = vec_normalize(vec_sub(sh_av_right, sh_av_left), (1.0, 0.0, 0.0))
        fwd_axis = vec_normalize(vec_cross(right_raw, up_axis), (0.0, 0.0, 1.0))
        right_axis = vec_normalize(vec_cross(up_axis, fwd_axis), (1.0, 0.0, 0.0))
        raw_torso_q = quat_from_basis(right_axis, up_axis, fwd_axis)
        _, cal_torso = calibrator.observe_and_apply(None, raw_torso_q)
        # 과도한 깊이 노이즈 억제를 위해 상체 회전량을 65%로 감쇠한 뒤 Spine/Chest에 절반씩 분배
        damped_torso = quat_slerp(quat_identity(), cal_torso or quat_identity(), 0.65)
        spine_q = quat_slerp(quat_identity(), damped_torso, 0.5)
        chest_q = quat_mul(quat_conjugate(spine_q), damped_torso)
        bones["Spine"] = spine_q
        bones["Chest"] = chest_q
        torso_world_q = damped_torso

    world_quats["Chest"] = torso_world_q
    inv_torso_q = quat_conjugate(torso_world_q)
    left_idle_q, right_idle_q = make_idle_relaxed_arm_quats(idle_arm_down_deg)

    # 2) 양팔 (UpperArm, LowerArm) 계층형 Swing 계산 + 몸통 침투 클램핑 + 손목 가림 시 직전 회전 유지
    def clamp_upper_arm_local_dir(dir_local: Vec3, is_left_side: bool, min_out_x: float = 0.22) -> Vec3:
        dx, dy, dz = dir_local
        # 팔이 아래로 내려가 있고 앞으로 크게 뻗지 않은 상태에서 몸통 안쪽으로 파고들면 최소 외전 각도로 밀어낸다.
        if dy < 0.25 and dz < 0.45:
            if is_left_side and dx > -min_out_x:
                dx = -min_out_x
            elif (not is_left_side) and dx < min_out_x:
                dx = min_out_x
        return vec_normalize((dx, dy, dz), (-1.0, 0.0, 0.0) if is_left_side else (1.0, 0.0, 0.0))

    def clamp_lower_arm_local_dir(dir_local: Vec3, is_left_side: bool) -> Vec3:
        dx, dy, dz = dir_local
        # 전완이 등/갈비뼈 안쪽으로 깊이 접히는 현상 완화
        if dz < -0.15 and abs(dx) < 0.25:
            dz = -0.15
            dx = -0.25 if is_left_side else 0.25
        return vec_normalize((dx, dy, dz), (-1.0, 0.0, 0.0) if is_left_side else (1.0, 0.0, 0.0))

    def solve_arm(indices: Tuple[int, int, int], rest_axis: Vec3, idle_upper_local: QuatXYZW, prefix: str) -> None:
        s_i, e_i, w_i = indices
        is_left_side = prefix == "Left"
        if vis(s_i) >= vis_threshold and vis(e_i) >= vis_threshold:
            upper_dir_raw = vec_normalize(vec_sub(pt(e_i), pt(s_i)), rest_axis)
            upper_dir_local = clamp_upper_arm_local_dir(quat_rotate_vec(inv_torso_q, upper_dir_raw), is_left_side)
            upper_dir = vec_normalize(quat_rotate_vec(torso_world_q, upper_dir_local), rest_axis)
            upper_world_q = quat_from_two_vectors(rest_axis, upper_dir)
            upper_local_q = quat_mul(inv_torso_q, upper_world_q)
            bones[f"{prefix}UpperArm"] = upper_local_q
            world_quats[f"{prefix}UpperArm"] = upper_world_q
            if prev_arm_state is not None:
                prev_arm_state[f"{prefix}UpperArm"] = upper_local_q

            if vis(w_i) >= vis_threshold:
                lower_dir_raw = vec_normalize(vec_sub(pt(w_i), pt(e_i)), upper_dir)
                lower_dir_local = clamp_lower_arm_local_dir(quat_rotate_vec(inv_torso_q, lower_dir_raw), is_left_side)
                lower_dir = vec_normalize(quat_rotate_vec(torso_world_q, lower_dir_local), upper_dir)
                lower_world_q = quat_from_two_vectors(rest_axis, lower_dir)
                lower_local_q = quat_mul(quat_conjugate(upper_world_q), lower_world_q)
                bones[f"{prefix}LowerArm"] = lower_local_q
                world_quats[f"{prefix}LowerArm"] = lower_world_q
                if prev_arm_state is not None:
                    prev_arm_state[f"{prefix}LowerArm"] = lower_local_q
            else:
                held_lower_local = prev_arm_state.get(f"{prefix}LowerArm", quat_identity()) if prev_arm_state is not None else quat_identity()
                bones[f"{prefix}LowerArm"] = held_lower_local
                world_quats[f"{prefix}LowerArm"] = quat_mul(upper_world_q, held_lower_local)
        else:
            bones[f"{prefix}UpperArm"] = idle_upper_local
            bones[f"{prefix}LowerArm"] = quat_identity()
            world_quats[f"{prefix}LowerArm"] = quat_mul(torso_world_q, idle_upper_local)
            if prev_arm_state is not None:
                prev_arm_state[f"{prefix}LowerArm"] = quat_identity()

    solve_arm(av_left_idx, (-1.0, 0.0, 0.0), left_idle_q, "Left")
    solve_arm(av_right_idx, (1.0, 0.0, 0.0), right_idle_q, "Right")
    return bones, world_quats


def solve_hand_and_fingers(
    hand_world_landmarks,
    avatar_side: str,
    lower_arm_world_q: QuatXYZW,
    mirror: bool,
    enable_fingers: bool = True,
) -> Dict[str, QuatXYZW]:
    """
    MediaPipe Hand world_landmarks(21점)에서 손목(LeftHand/RightHand) 3D 회전과
    5개 손가락(Thumb/Index/Middle/Ring/Little x Proximal/Intermediate/Distal) 굽힘 회전을 계산한다.
    """
    out: Dict[str, QuatXYZW] = {}
    pts = [mp_point_to_avatar_space(lm.x, lm.y, lm.z, mirror) for lm in hand_world_landmarks]
    is_left = avatar_side == "Left"
    rest_out = (-1.0, 0.0, 0.0) if is_left else (1.0, 0.0, 0.0)

    # 손바닥 기저: 0=Wrist, 5=IndexMCP, 9=MiddleMCP, 17=PinkyMCP
    hand_out = vec_normalize(vec_sub(pts[9], pts[0]), rest_out)
    across = vec_normalize(vec_sub(pts[5], pts[17]), (0.0, 0.0, 1.0))
    # T-포즈(손바닥 아래 -Y, 엄지/검지 앞 +Z) 기준 오른손 법칙 기저:
    # LeftHand:  hand_out=(-1,0,0), across=(0,0,+1) -> cross(hand_out, across)=(0,+1,0) [손등 위]
    # RightHand: hand_out=(+1,0,0), across=(0,0,+1) -> cross(across, hand_out)=(0,+1,0) [손등 위]
    if is_left:
        palm_up = vec_normalize(vec_cross(hand_out, across), (0.0, 1.0, 0.0))
        col_x = (-hand_out[0], -hand_out[1], -hand_out[2])
        palm_fwd = vec_normalize(vec_cross(col_x, palm_up), (0.0, 0.0, 1.0))
    else:
        palm_up = vec_normalize(vec_cross(across, hand_out), (0.0, 1.0, 0.0))
        col_x = hand_out
        palm_fwd = vec_normalize(vec_cross(col_x, palm_up), (0.0, 0.0, 1.0))

    palm_up = vec_normalize(vec_cross(palm_fwd, col_x), (0.0, 1.0, 0.0))
    hand_world_q = quat_from_basis(col_x, palm_up, palm_fwd)
    out[f"{avatar_side}Hand"] = quat_mul(quat_conjugate(lower_arm_world_q), hand_world_q)

    if not enable_fingers:
        return out

    # 손가락 굽힘 각도(인접 마디 벡터 사이 각도) -> T-포즈 기준 손바닥 방향 Z/Y 축 컬 회전
    curl_sign = 1.0 if is_left else -1.0
    thumb_axis = vec_normalize((0.0, -curl_sign * 0.35, curl_sign * 0.94), (0.0, 0.0, curl_sign))
    finger_chains = [
        ("Index", (0, 5, 6, 7, 8), (0.0, 0.0, curl_sign)),
        ("Middle", (0, 9, 10, 11, 12), (0.0, 0.0, curl_sign)),
        ("Ring", (0, 13, 14, 15, 16), (0.0, 0.0, curl_sign)),
        ("Little", (0, 17, 18, 19, 20), (0.0, 0.0, curl_sign)),
        ("Thumb", (0, 1, 2, 3, 4), thumb_axis),
    ]
    joint_suffixes = ("Proximal", "Intermediate", "Distal")

    # 엄지는 관절 사이 각도 변화가 작으므로 손바닥 너비 대비 엄지 끝(4)-소지 MCP(17) 접근 비율을 보조 신호로 합산한다.
    palm_span_vec = vec_sub(pts[5], pts[17])
    palm_width = max(math.sqrt(vec_dot(palm_span_vec, palm_span_vec)), 1.0e-4)
    thumb_to_pinky = vec_sub(pts[4], pts[17])
    thumb_pinky_dist = math.sqrt(vec_dot(thumb_to_pinky, thumb_to_pinky))
    thumb_close_ratio = max(0.0, min(1.0, 1.0 - ((thumb_pinky_dist / palm_width) - 0.55) / 1.15))

    for fname, chain, curl_axis in finger_chains:
        for seg_idx, suffix in enumerate(joint_suffixes):
            p_prev = pts[chain[seg_idx]]
            p_cur = pts[chain[seg_idx + 1]]
            p_next = pts[chain[seg_idx + 2]]
            v1 = vec_normalize(vec_sub(p_cur, p_prev), rest_out)
            v2 = vec_normalize(vec_sub(p_next, p_cur), v1)
            bend = math.acos(max(-1.0, min(1.0, vec_dot(v1, v2))))
            if fname == "Thumb":
                assist = thumb_close_ratio * (0.85 if seg_idx < 2 else 0.65)
                bend = max(bend * 1.55, assist)
            bend = max(0.0, min(1.45, bend))
            out[f"{avatar_side}{fname}{suffix}"] = quat_axis_angle(curl_axis, bend)

    return out


# ==============================================================================
# 5. Model Auto-Downloader, Synthetic Stream, Self-Test & Webcam Runner
# ==============================================================================
def ensure_mediapipe_model(key: str, model_dir: str, custom_override: str = "", allow_download: bool = True) -> str:
    if custom_override:
        if os.path.isfile(custom_override):
            return custom_override
        candidate_in_dir = os.path.join(model_dir, custom_override)
        if os.path.isfile(candidate_in_dir):
            return candidate_in_dir

    os.makedirs(model_dir, exist_ok=True)
    target_path = os.path.join(model_dir, MODEL_FILENAMES[key])
    if os.path.isfile(target_path) and os.path.getsize(target_path) > 1024:
        return target_path

    if not allow_download:
        raise FileNotFoundError(f"Required MediaPipe model missing (auto-download disabled): {target_path}")

    url = MODEL_URLS[key]
    part_path = target_path + ".part"
    print(f"[MediaPipeVMC] Downloading '{MODEL_FILENAMES[key]}' -> {target_path} ...")
    urllib.request.urlretrieve(url, part_path)
    os.replace(part_path, target_path)
    size_mb = os.path.getsize(target_path) / (1024.0 * 1024.0)
    print(f"[MediaPipeVMC] Ready: {MODEL_FILENAMES[key]} ({size_mb:.1f} MB)")
    return target_path


def run_synthetic_stream(host: str, port: int, fps: float, seconds: float) -> None:
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    dt = 1.0 / max(fps, 1.0)
    t0 = time.perf_counter()
    frames = 0
    packets = 0
    print(f"[MediaPipeVMC] Sending synthetic Full Upper-Body + Arm Wave + Hand + Face VMC stream to {host}:{port} at {fps:.0f} Hz for {seconds:.1f}s...")
    try:
        while (time.perf_counter() - t0) < seconds:
            t = time.perf_counter() - t0
            spine_roll = 0.08 * math.sin(2.0 * math.pi * 0.35 * t)
            spine_pitch = 0.05 * math.sin(2.0 * math.pi * 0.25 * t)
            yaw = 0.38 * math.sin(2.0 * math.pi * 0.55 * t)
            pitch = 0.16 * math.sin(2.0 * math.pi * 0.40 * t)
            total_head = quat_mul(quat_axis_angle((0.0, 1.0, 0.0), yaw), quat_axis_angle((1.0, 0.0, 0.0), pitch))
            neck_q, head_q = split_head_to_neck_and_head(total_head, 0.35)

            # 오른팔은 차렷 휴식(-68deg), 왼팔(화면 우측)은 들어 올려 인사하듯 흔들기
            wave = 0.45 * math.sin(2.0 * math.pi * 1.4 * t)
            left_upper = quat_axis_angle((0.0, 0.0, 1.0), -0.35)
            left_lower = quat_axis_angle((0.0, 0.0, 1.0), -0.85 + wave)
            _, right_idle = make_idle_relaxed_arm_quats(68.0)
            finger_curl = 0.5 * (1.0 + math.sin(2.0 * math.pi * 0.9 * t)) * 0.9

            bones: Dict[str, QuatXYZW] = {
                "Spine": quat_mul(quat_axis_angle((0.0, 0.0, 1.0), spine_roll * 0.5), quat_axis_angle((1.0, 0.0, 0.0), spine_pitch * 0.5)),
                "Chest": quat_mul(quat_axis_angle((0.0, 0.0, 1.0), spine_roll * 0.5), quat_axis_angle((1.0, 0.0, 0.0), spine_pitch * 0.5)),
                "Neck": neck_q,
                "Head": head_q,
                "LeftUpperArm": left_upper,
                "LeftLowerArm": left_lower,
                "LeftHand": quat_axis_angle((0.0, 1.0, 0.0), 0.25 * math.sin(2.0 * math.pi * 1.4 * t)),
                "RightUpperArm": right_idle,
                "RightLowerArm": quat_axis_angle((0.0, 1.0, 0.0), 0.12),
                "RightHand": quat_identity(),
            }
            for fname in ("Index", "Middle", "Ring", "Little"):
                for seg in ("Proximal", "Intermediate", "Distal"):
                    bones[f"Left{fname}{seg}"] = quat_axis_angle((0.0, 0.0, 1.0), finger_curl * 0.3)
                    bones[f"Right{fname}{seg}"] = quat_axis_angle((0.0, 0.0, -1.0), 0.35)

            blink = max(0.0, math.sin(2.0 * math.pi * 0.32 * t)) ** 10
            jaw = 0.5 * (1.0 + math.sin(2.0 * math.pi * 1.25 * t))
            smile = 0.5 * (1.0 + math.cos(2.0 * math.pi * 0.45 * t))
            blends = {
                "eyeBlinkLeft": blink,
                "eyeBlinkRight": blink,
                "jawOpen": jaw * 0.65,
                "mouthSmileLeft": smile * 0.6,
                "mouthSmileRight": smile * 0.6,
                "browInnerUp": 0.3 * smile,
            }

            for dgram in build_vmc_datagrams(bones, blends, ok_flag=1):
                sock.sendto(dgram, (host, port))
                packets += 1
            frames += 1
            time.sleep(dt)
    finally:
        sock.close()
    print(f"[MediaPipeVMC] Sent {frames} frames ({packets} UDP bundles, all < {MAX_UDP_BUNDLE_BYTES}B).")


def run_self_test() -> int:
    class _LM:
        def __init__(self, x: float, y: float, z: float, visibility: float = 1.0):
            self.x, self.y, self.z, self.visibility = x, y, z, visibility

    def expect(cond: bool, msg: str) -> None:
        if not cond:
            print(f"[MediaPipeVMC SelfTest] FAIL: {msg}", file=sys.stderr)
            raise AssertionError(msg)
        print(f"[MediaPipeVMC SelfTest] PASS: {msg}")

    # 1. 중립 캘리브레이션 영점 상쇄 검증 (카메라가 18도 아래에서 올려다보는 상황 시뮬레이션)
    tilted_head = quat_mul(quat_axis_angle((1.0, 0.0, 0.0), math.radians(18.0)), quat_axis_angle((0.0, 1.0, 0.0), math.radians(-7.0)))
    cal = NeutralPoseCalibrator(target_samples=4)
    for _ in range(4):
        cal_h, _ = cal.observe_and_apply(tilted_head, None)
    expect(cal.calibrated and cal_h is not None and abs(cal_h[3]) > 0.9999, "NeutralPoseCalibrator cancels initial webcam mount tilt to Identity")

    # 보정 이후 고개를 좌로 25도 돌리면 Neck(35%) + Head(65%)로 정확히 분배·복원되는지 확인
    turned_raw = quat_mul(tilted_head, quat_axis_angle((0.0, 1.0, 0.0), math.radians(25.0)))
    cal_turned, _ = cal.observe_and_apply(turned_raw, None)
    assert cal_turned is not None
    neck_q, head_q = split_head_to_neck_and_head(cal_turned, 0.35)
    recombined = quat_mul(neck_q, head_q)
    dot = abs(sum(recombined[i] * cal_turned[i] for i in range(4)))
    expect(dot > 0.9999, "Neck(35%) * Head(65%) split recombines accurately to calibrated head rotation")

    # 2. 상반신 및 양팔 키네마틱스 검증 (사용자 오른팔=화면 우측 앞으로 뻗기, 사용자 왼팔=아래로 내리기)
    lms = [_LM(0.0, 0.0, 0.0) for _ in range(33)]
    lms[23], lms[24] = _LM(0.12, 0.30, 0.0), _LM(-0.12, 0.30, 0.0)   # Hips
    lms[11], lms[12] = _LM(0.16, -0.20, 0.0), _LM(-0.16, -0.20, 0.0) # Shoulders (12=User Right, x<0)
    lms[14], lms[16] = _LM(-0.16, -0.20, -0.28), _LM(-0.16, -0.20, -0.54)  # User Right arm reaching forward (-z_mp -> +Z_av)
    lms[13], lms[15] = _LM(0.16, 0.08, 0.0), _LM(0.16, 0.34, 0.0)          # User Left arm hanging down (+y_mp -> -Y_av)

    pose_cal = NeutralPoseCalibrator(target_samples=1)
    bones, world_quats = solve_pose_upper_body_and_arms(lms, mirror=True, calibrator=pose_cal)
    left_arm_dir = quat_rotate_vec(world_quats["LeftUpperArm"], (-1.0, 0.0, 0.0))
    right_arm_dir = quat_rotate_vec(world_quats["RightUpperArm"], (1.0, 0.0, 0.0))
    expect(left_arm_dir[2] > 0.95, "Mirror mode maps user's forward-reaching right arm to avatar LeftUpperArm (+Z forward)")
    expect(right_arm_dir[1] < -0.95, "Mirror mode maps user's downward left arm to avatar RightUpperArm (-Y down)")
    expect(right_arm_dir[0] >= 0.20, "Torso clamp keeps downward RightUpperArm out of the torso (+X >= 0.20)")

    # 2b. 손목 가려짐 시 직전 LowerArm 회전 유지 검증
    arm_state: Dict[str, QuatXYZW] = {}
    lms_bent = [_LM(p.x, p.y, p.z, p.visibility) for p in lms]
    lms_bent[13] = _LM(0.24, 0.08, 0.0, 1.0)
    lms_bent[15] = _LM(0.24, 0.08, -0.26, 1.0)  # bent forward
    bones_bent, _ = solve_pose_upper_body_and_arms(lms_bent, mirror=True, calibrator=pose_cal, prev_arm_state=arm_state)
    bent_lower = bones_bent["RightLowerArm"]
    lms_occ = [_LM(p.x, p.y, p.z, p.visibility) for p in lms_bent]
    lms_occ[15].visibility = 0.1  # occluded wrist
    bones_occ, _ = solve_pose_upper_body_and_arms(lms_occ, mirror=True, calibrator=pose_cal, prev_arm_state=arm_state)
    expect(quat_angle_rad(bones_occ["RightLowerArm"], bent_lower) < 1e-4 and quat_angle_rad(bent_lower, quat_identity()) > 0.5,
           "Occluded wrist holds previous LowerArm rotation instead of resetting to Identity")

    # 2c. 엄지 굽힘 민감도/보조 신호 검증 (엄지 끝이 소지 MCP 쪽으로 접히면 유의미한 굽힘 각도 생성)
    thumb_flat_mp = [_LM(0.0, 0.0, 0.0) for _ in range(21)]
    thumb_flat_mp[5] = _LM(0.08, 0.0, -0.04)
    thumb_flat_mp[17] = _LM(0.08, 0.0, 0.04)
    thumb_flat_mp[1] = _LM(0.02, 0.0, -0.03)
    thumb_flat_mp[2] = _LM(0.04, 0.0, -0.06)
    thumb_flat_mp[3] = _LM(0.06, 0.0, -0.08)
    thumb_flat_mp[4] = _LM(0.08, 0.0, -0.10)
    flat_thumb_out = solve_hand_and_fingers(thumb_flat_mp, "Right", quat_identity(), mirror=True, enable_fingers=True)

    thumb_curled_mp = [_LM(p.x, p.y, p.z) for p in thumb_flat_mp]
    thumb_curled_mp[3] = _LM(0.06, 0.02, -0.03)
    thumb_curled_mp[4] = _LM(0.075, 0.03, 0.02)
    curled_thumb_out = solve_hand_and_fingers(thumb_curled_mp, "Right", quat_identity(), mirror=True, enable_fingers=True)
    expect(quat_angle_rad(curled_thumb_out["RightThumbProximal"], quat_identity()) > 0.65 and
           quat_angle_rad(curled_thumb_out["RightThumbProximal"], flat_thumb_out["RightThumbProximal"]) > 0.5,
           "Thumb opposition assist produces strong proximal bend when thumb folds toward palm")

    # 3. T-포즈 손바닥 법선 방향 검증 (180도 뒤집힘 방지: 손바닥이 아래(-Y), 검지가 앞(+Z)일 때 항등 회전)
    tpose_left_mp = [_LM(0.0, 0.0, 0.0) for _ in range(21)]
    tpose_left_mp[9] = _LM(-0.08, 0.0, 0.0)
    tpose_left_mp[5] = _LM(-0.08, 0.0, -0.04)
    tpose_left_mp[17] = _LM(-0.08, 0.0, 0.04)
    tpose_left_out = solve_hand_and_fingers(tpose_left_mp, "Left", quat_identity(), mirror=True, enable_fingers=False)
    expect(quat_angle_rad(tpose_left_out["LeftHand"], quat_identity()) < 1e-3,
           "T-pose palm-down LeftHand yields Identity rotation (no 180-deg palm flip)")

    tpose_right_mp = [_LM(0.0, 0.0, 0.0) for _ in range(21)]
    tpose_right_mp[9] = _LM(0.08, 0.0, 0.0)
    tpose_right_mp[5] = _LM(0.08, 0.0, -0.04)
    tpose_right_mp[17] = _LM(0.08, 0.0, 0.04)
    tpose_right_out = solve_hand_and_fingers(tpose_right_mp, "Right", quat_identity(), mirror=True, enable_fingers=False)
    expect(quat_angle_rad(tpose_right_out["RightHand"], quat_identity()) < 1e-3,
           "T-pose palm-down RightHand yields Identity rotation (no 180-deg palm flip)")

    # 4. 52개 블렌드쉐이프 + 40개 본(상반신+팔+손+30손가락) 전송 시 4096B 미만 다중 번들 자동 분할 검증
    hand_lms = [_LM(-0.16, -0.20 - 0.01 * i, -0.54 - 0.01 * i) for i in range(21)]
    bones.update(solve_hand_and_fingers(hand_lms, "Left", world_quats["LeftLowerArm"], mirror=True, enable_fingers=True))
    bones.update(solve_hand_and_fingers(hand_lms, "Right", world_quats["RightLowerArm"], mirror=True, enable_fingers=True))
    blends_52 = {f"arkitBlendshape_{i:02d}": float(i) / 52.0 for i in range(52)}
    dgrams = build_vmc_datagrams(bones, blends_52, ok_flag=1)
    expect(len(dgrams) >= 2 and all(len(d) <= MAX_UDP_BUNDLE_BYTES < 4096 for d in dgrams),
           f"Full upper-body + 30-finger + 52-blendshape stream splits into {len(dgrams)} safe UDP bundles (< {MAX_UDP_BUNDLE_BYTES}B each)")
    # 4. 1-Euro 속도 적응형 필터: 정지 미세 떨림 억제 vs 급격한 고개 회전 즉시 추종 검증
    q_filter = OneEuroQuatFilter(min_cutoff=1.5, beta=0.45)
    for step in range(10):
        jitter = math.radians(0.6 * (1.0 if step % 2 == 0 else -1.0))
        q_still = q_filter.filter(quat_axis_angle((0.0, 1.0, 0.0), jitter), 1.0 / 60.0)
    still_err_deg = math.degrees(quat_angle_rad(q_still, quat_identity()))
    expect(still_err_deg < 0.35, f"OneEuroQuatFilter suppresses stationary +-0.6 deg jitter to {still_err_deg:.3f} deg")
    fast_target = quat_axis_angle((0.0, 1.0, 0.0), math.radians(40.0))
    for _ in range(3):
        q_fast = q_filter.filter(fast_target, 1.0 / 60.0)
    fast_err_deg = math.degrees(quat_angle_rad(q_fast, fast_target))
    expect(fast_err_deg < 8.0, f"OneEuroQuatFilter tracks 40 deg fast head turn within 3 frames (err={fast_err_deg:.2f} deg)")

    print("[VMC-Bridge] SELF-TEST ALL PASSED")
    return 0


def _load_model_bytes(path: str) -> bytes:
    with open(path, "rb") as f:
        return f.read()


class LatestFrameGrabber:
    """웹캠 USB I/O 블로킹을 추론 루프에서 완전히 분리하는 최신 프레임 비동기 캡처 스레드."""

    def __init__(self, cap):
        self._cap = cap
        self._lock = threading.Lock()
        self._event = threading.Event()
        self._running = True
        self._frame = None
        self._seq = 0
        self._capture_fps = 30.0
        self._prev_t = time.perf_counter()
        self._thread = threading.Thread(target=self._loop, name="BamWebcamGrabber", daemon=True)
        self._thread.start()

    def _loop(self) -> None:
        while self._running:
            ok, frame = self._cap.read()
            if not ok:
                time.sleep(0.002)
                continue
            now_t = time.perf_counter()
            dt = max(now_t - self._prev_t, 1.0e-4)
            self._prev_t = now_t
            with self._lock:
                self._frame = frame
                self._seq += 1
                self._capture_fps = self._capture_fps * 0.9 + (1.0 / dt) * 0.1
            self._event.set()

    def wait_latest(self, last_seq: int, timeout: float = 0.05):
        if self._seq == last_seq:
            self._event.wait(timeout=timeout)
        with self._lock:
            self._event.clear()
            return self._seq, self._frame, self._capture_fps

    def stop(self) -> None:
        self._running = False
        self._event.set()
        self._thread.join(timeout=1.0)


class HighRateVmcSender:
    """웹캠 하드웨어가 30 FPS로 제한된 환경에서도 120 Hz 등 고주사율 보간 VMC 패킷을 송신해 계단 현상을 제거한다."""

    def __init__(self, sock: socket.socket, host: str, port: int, send_fps: float = 120.0):
        self._sock = sock
        self._addr = (host, port)
        self.send_fps = max(0.0, float(send_fps))
        self._lock = threading.Lock()
        self._target_bones: Dict[str, QuatXYZW] = {}
        self._cur_bones: Dict[str, QuatXYZW] = {}
        self._target_blends: Dict[str, float] = {}
        self._cur_blends: Dict[str, float] = {}
        self._active = False
        self._has_any = False
        self._running = self.send_fps > 0.0
        self.actual_send_fps = self.send_fps
        self._thread: Optional[threading.Thread] = None
        if self._running:
            self._thread = threading.Thread(target=self._loop, name="BamVmc120HzSender", daemon=True)
            self._thread.start()

    def publish(self, bones: Dict[str, QuatXYZW], blends: Dict[str, float], active: bool) -> None:
        if not self._running:
            if active:
                for dgram in build_vmc_datagrams(bones, blends, ok_flag=1):
                    self._sock.sendto(dgram, self._addr)
            else:
                self._sock.sendto(encode_osc_message("/VMC/Ext/OK", [0]), self._addr)
            return
        with self._lock:
            self._active = active
            if active:
                self._target_bones = dict(bones)
                self._target_blends = dict(blends)
                if not self._has_any:
                    self._cur_bones = dict(bones)
                    self._cur_blends = dict(blends)
                    self._has_any = True

    def _loop(self) -> None:
        period = 1.0 / max(self.send_fps, 15.0)
        next_t = time.perf_counter()
        prev_t = next_t
        tau = 0.011  # ~11ms 시정수로 30/60 FPS 웹캠 샘플 사이를 매끄럽게 메움
        while self._running:
            now_t = time.perf_counter()
            dt = max(now_t - prev_t, 1.0e-4)
            prev_t = now_t
            self.actual_send_fps = self.actual_send_fps * 0.95 + (1.0 / dt) * 0.05
            alpha = 1.0 - math.exp(-dt / tau)

            send_bones: Optional[Dict[str, QuatXYZW]] = None
            send_blends: Optional[Dict[str, float]] = None
            is_active = False
            with self._lock:
                is_active = self._active and self._has_any
                if is_active:
                    for k, tq in self._target_bones.items():
                        cq = self._cur_bones.get(k)
                        self._cur_bones[k] = tq if cq is None else quat_slerp(cq, tq, alpha)
                    for k, tv in self._target_blends.items():
                        cv = self._cur_blends.get(k)
                        self._cur_blends[k] = tv if cv is None else (cv + (tv - cv) * alpha)
                    send_bones = dict(self._cur_bones)
                    send_blends = dict(self._cur_blends)

            try:
                if is_active and send_bones is not None and send_blends is not None:
                    for dgram in build_vmc_datagrams(send_bones, send_blends, ok_flag=1):
                        self._sock.sendto(dgram, self._addr)
                elif self._has_any:
                    self._sock.sendto(encode_osc_message("/VMC/Ext/OK", [0]), self._addr)
            except OSError:
                pass

            next_t += period
            sleep_s = next_t - time.perf_counter()
            if sleep_s > 0.0:
                time.sleep(sleep_s)
            else:
                next_t = time.perf_counter()

    def stop(self) -> None:
        self._running = False
        if self._thread is not None:
            self._thread.join(timeout=1.0)


def run_webcam_mediapipe(args: argparse.Namespace) -> None:
    try:
        import cv2
        import mediapipe as mp
        from mediapipe.tasks import python as mp_python
        from mediapipe.tasks.python import vision as mp_vision
    except ImportError as exc:
        raise RuntimeError(
            "Webcam mode requires 'opencv-python' and 'mediapipe'. "
            "Install with: python -m pip install -r Tools/Avatar/requirements.txt "
            "(or: python -m pip install opencv-python mediapipe numpy). "
            "To test without a webcam/packages, run with --synthetic or --self-test."
        ) from exc

    face_model = ensure_mediapipe_model("face", args.model_dir, args.model, allow_download=not args.no_download)
    pose_model = None if args.face_only else ensure_mediapipe_model("pose", args.model_dir, allow_download=not args.no_download)
    hand_model = None if (args.face_only or args.no_hands) else ensure_mediapipe_model("hand", args.model_dir, allow_download=not args.no_download)

    # Windows 한글 경로에서도 C++ TFLite narrow-path 오류 없이 로드되도록 model_asset_buffer로 전달
    running_mode = mp_vision.RunningMode.VIDEO
    face_landmarker = mp_vision.FaceLandmarker.create_from_options(mp_vision.FaceLandmarkerOptions(
        base_options=mp_python.BaseOptions(model_asset_buffer=_load_model_bytes(face_model)),
        running_mode=running_mode,
        output_face_blendshapes=True,
        output_facial_transformation_matrixes=True,
        num_faces=1,
    ))
    pose_landmarker = None
    if pose_model:
        pose_landmarker = mp_vision.PoseLandmarker.create_from_options(mp_vision.PoseLandmarkerOptions(
            base_options=mp_python.BaseOptions(model_asset_buffer=_load_model_bytes(pose_model)),
            running_mode=running_mode,
            num_poses=1,
        ))
    hand_landmarker = None
    if hand_model:
        hand_landmarker = mp_vision.HandLandmarker.create_from_options(mp_vision.HandLandmarkerOptions(
            base_options=mp_python.BaseOptions(model_asset_buffer=_load_model_bytes(hand_model)),
            running_mode=running_mode,
            num_hands=2,
        ))

    if os.name == "nt" and hasattr(cv2, "CAP_DSHOW"):
        cap = cv2.VideoCapture(args.camera, cv2.CAP_DSHOW)
        if not cap.isOpened():
            cap.release()
            cap = cv2.VideoCapture(args.camera)
    else:
        cap = cv2.VideoCapture(args.camera)
    if not cap.isOpened():
        raise RuntimeError(f"Failed to open webcam index {args.camera}")

    # USB 웹캠 고주사율(60 FPS) 언락: MJPG 압축 포맷 + 640x480 + 버퍼 크기 1 설정
    if hasattr(cv2, "VideoWriter_fourcc"):
        cap.set(cv2.CAP_PROP_FOURCC, cv2.VideoWriter_fourcc(*"MJPG"))
    if hasattr(cv2, "CAP_PROP_BUFFERSIZE"):
        cap.set(cv2.CAP_PROP_BUFFERSIZE, 1)
    if args.camera_width > 0:
        cap.set(cv2.CAP_PROP_FRAME_WIDTH, float(args.camera_width))
    if args.camera_height > 0:
        cap.set(cv2.CAP_PROP_FRAME_HEIGHT, float(args.camera_height))
    if args.camera_fps > 0:
        cap.set(cv2.CAP_PROP_FPS, float(args.camera_fps))

    calibrator = NeutralPoseCalibrator(target_samples=args.auto_calibrate_frames)
    smoother = BonePoseSmoother(alpha=args.smooth, beta=args.euro_beta)
    mirror = not args.no_mirror
    hand_stride = max(1, int(args.hand_stride))

    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    grabber = LatestFrameGrabber(cap)
    vmc_sender = HighRateVmcSender(sock, args.host, args.port, send_fps=args.send_fps)
    executor = concurrent.futures.ThreadPoolExecutor(max_workers=3, thread_name_prefix="BamMPWorker")

    start_ns = time.monotonic_ns()
    last_ts_ms = -1
    infer_fps_ema = 30.0
    prev_frame_t = time.perf_counter()
    last_seq = 0
    frame_counter = 0
    cached_hand_res = None
    prev_arm_state: Dict[str, QuatXYZW] = {}

    actual_w = int(cap.get(cv2.CAP_PROP_FRAME_WIDTH))
    actual_h = int(cap.get(cv2.CAP_PROP_FRAME_HEIGHT))
    req_cam_fps = cap.get(cv2.CAP_PROP_FPS)
    mode_desc = "Face" + ("+Pose" if pose_landmarker else "") + ("+Hands" if hand_landmarker else "")
    print(
        f"[MediaPipeVMC] Streaming webcam #{args.camera} ({actual_w}x{actual_h}@{req_cam_fps:.0f}fps, "
        f"{mode_desc}, parallel=3T, VMC={args.send_fps:.0f}Hz, mirror={mirror}) -> {args.host}:{args.port}"
    )
    if args.preview:
        print("[MediaPipeVMC] Preview keys: [C] Calibrate | [R] Reset | [M] Mirror | [F] HandStride(1x/2x) | [Q/Esc] Quit")

    try:
        while True:
            seq, frame_bgr, cam_fps = grabber.wait_latest(last_seq, timeout=0.05)
            if frame_bgr is None or seq == last_seq:
                continue
            last_seq = seq
            frame_counter += 1

            now_t = time.perf_counter()
            frame_dt = max(now_t - prev_frame_t, 1.0e-4)
            prev_frame_t = now_t
            infer_fps_ema = infer_fps_ema * 0.9 + (1.0 / frame_dt) * 0.1

            ts_ms = (time.monotonic_ns() - start_ns) // 1_000_000
            if ts_ms <= last_ts_ms:
                ts_ms = last_ts_ms + 1
            last_ts_ms = ts_ms

            frame_rgb = cv2.cvtColor(frame_bgr, cv2.COLOR_BGR2RGB)
            mp_image = mp.Image(image_format=mp.ImageFormat.SRGB, data=frame_rgb)

            # Face / Pose / Hand C++ 그래프가 GIL을 해제하므로 3개 모델을 병렬 추론하여 지연시간을 max(T_f, T_p, T_h)로 단축
            fut_face = executor.submit(face_landmarker.detect_for_video, mp_image, ts_ms)
            fut_pose = executor.submit(pose_landmarker.detect_for_video, mp_image, ts_ms) if pose_landmarker else None
            run_hand_this_tick = (hand_landmarker is not None) and ((frame_counter % hand_stride) == 0)
            fut_hand = executor.submit(hand_landmarker.detect_for_video, mp_image, ts_ms) if run_hand_this_tick else None

            face_res = fut_face.result()
            pose_res = fut_pose.result() if fut_pose is not None else None
            if fut_hand is not None:
                cached_hand_res = fut_hand.result()
            hand_res = cached_hand_res if (hand_landmarker is not None) else None

            bones: Dict[str, QuatXYZW] = {}
            world_quats: Dict[str, QuatXYZW] = {}
            blends: Dict[str, float] = {}
            has_face = bool(face_res.face_blendshapes and len(face_res.face_blendshapes) > 0)
            has_pose = bool(pose_res and pose_res.pose_world_landmarks and len(pose_res.pose_world_landmarks) > 0)
            tracked_hands: List[str] = []

            # 1) 상반신 & 팔 (PoseLandmarker)
            pose_norm_lms = pose_res.pose_landmarks[0] if (pose_res and pose_res.pose_landmarks) else None
            if has_pose:
                pose_bones, world_quats = solve_pose_upper_body_and_arms(
                    pose_res.pose_world_landmarks[0],
                    mirror=mirror,
                    calibrator=calibrator,
                    idle_arm_down_deg=args.idle_arm_down_deg,
                    prev_arm_state=prev_arm_state,
                )
                bones.update(pose_bones)

            # 2) 얼굴 52 표정 & 중립 보정된 Neck/Head 회전 (FaceLandmarker)
            if has_face:
                blends = {cat.category_name: float(cat.score) for cat in face_res.face_blendshapes[0]}
                raw_head_q = quat_identity()
                if face_res.facial_transformation_matrixes and len(face_res.facial_transformation_matrixes) > 0:
                    raw_mp_q = rot_matrix_to_quat_xyzw(face_res.facial_transformation_matrixes[0])
                    raw_head_q = convert_face_quat_to_avatar(raw_mp_q, mirror=mirror)
                cal_head_q, _ = calibrator.observe_and_apply(raw_head_q, None)
                chest_world_q = world_quats.get("Chest", quat_identity())
                rel_head_total = quat_mul(quat_conjugate(chest_world_q), cal_head_q or quat_identity())
                neck_q, head_q = split_head_to_neck_and_head(rel_head_total, 0.35)
                bones["Neck"] = neck_q
                bones["Head"] = head_q

            # 3) 양손 & 30 손가락 (HandLandmarker, 2D 손목 근접도 우선 매칭으로 좌/우 교차 오인식 방지)
            if hand_res and hand_res.hand_world_landmarks and hand_res.hand_landmarks:
                for h_idx, hw_lms in enumerate(hand_res.hand_world_landmarks):
                    hn_lms = hand_res.hand_landmarks[h_idx]
                    wrist_2d = (hn_lms[0].x, hn_lms[0].y)
                    avatar_side: Optional[str] = None

                    if pose_norm_lms is not None:
                        av_l_wrist = pose_norm_lms[16] if mirror else pose_norm_lms[15]
                        av_r_wrist = pose_norm_lms[15] if mirror else pose_norm_lms[16]
                        d_left = math.hypot(wrist_2d[0] - av_l_wrist.x, wrist_2d[1] - av_l_wrist.y)
                        d_right = math.hypot(wrist_2d[0] - av_r_wrist.x, wrist_2d[1] - av_r_wrist.y)
                        avatar_side = "Left" if d_left <= d_right else "Right"
                    elif hand_res.handedness and h_idx < len(hand_res.handedness) and hand_res.handedness[h_idx]:
                        # MediaPipe HandLandmarker는 미러(셀카) 입력을 기본 가정하므로 비반전 원본 frame_bgr에서는 라벨이 실제 좌/우와 반대다.
                        mp_label = hand_res.handedness[h_idx][0].category_name
                        avatar_side = mp_label if mirror else ("Left" if mp_label == "Right" else "Right")

                    if avatar_side and avatar_side not in tracked_hands:
                        tracked_hands.append(avatar_side)
                        lower_world_q = world_quats.get(f"{avatar_side}LowerArm", quat_identity())
                        hand_bones = solve_hand_and_fingers(
                            hw_lms,
                            avatar_side=avatar_side,
                            lower_arm_world_q=lower_world_q,
                            mirror=mirror,
                            enable_fingers=not args.no_fingers,
                        )
                        bones.update(hand_bones)

            if has_face or has_pose:
                smoothed_bones = smoother.smooth_map(bones, frame_dt)
                smoothed_blends = smoother.smooth_blends(blends, frame_dt)
                vmc_sender.publish(smoothed_bones, smoothed_blends, active=True)
            else:
                vmc_sender.publish({}, {}, active=False)

            if args.preview:
                disp = cv2.flip(frame_bgr, 1) if mirror else frame_bgr.copy()
                cal_tag = "CALIBRATING..." if calibrator.is_calibrating else ("CALIBRATED" if calibrator.calibrated else "RAW")
                active_tags = ("FACE " if has_face else "") + ("POSE " if has_pose else "") + " ".join(f"{s[0]}-HAND" for s in tracked_hands)
                send_hz = vmc_sender.actual_send_fps if args.send_fps > 0 else infer_fps_ema
                hud1 = f"VMC {args.host}:{args.port} | Cam {cam_fps:4.1f} / Infer {infer_fps_ema:4.1f} / Send {send_hz:4.0f}Hz | {cal_tag}"
                hud2 = f"Active: {active_tags or 'NONE'} (Hand 1/{hand_stride}) | [C]Cal [R]Rst [M]Mir [F]FastHand [Q]Quit"
                cv2.rectangle(disp, (0, 0), (disp.shape[1], 56), (18, 20, 26), -1)
                cv2.putText(disp, hud1, (10, 22), cv2.FONT_HERSHEY_SIMPLEX, 0.50, (110, 235, 160), 1, cv2.LINE_AA)
                cv2.putText(disp, hud2, (10, 46), cv2.FONT_HERSHEY_SIMPLEX, 0.47, (210, 220, 235), 1, cv2.LINE_AA)
                cv2.imshow("BamEngine MediaPipe VMC Bridge", disp)
                key = cv2.waitKey(1) & 0xFF
                if key in (27, ord("q"), ord("Q")):
                    break
                if key in (ord("c"), ord("C")):
                    calibrator.request_calibration(samples=12)
                elif key in (ord("r"), ord("R")):
                    calibrator.reset_to_identity()
                    print("[MediaPipeVMC] Neutral pose calibration reset to Identity.")
                elif key in (ord("m"), ord("M")):
                    mirror = not mirror
                    prev_arm_state.clear()
                    calibrator.request_calibration(samples=12)
                    print(f"[MediaPipeVMC] Mirror mode -> {mirror} (re-calibrating neutral pose)")
                elif key in (ord("f"), ord("F")):
                    hand_stride = 2 if hand_stride == 1 else 1
                    print(f"[MediaPipeVMC] Hand inference stride -> 1/{hand_stride}")
    except KeyboardInterrupt:
        pass
    finally:
        vmc_sender.stop()
        grabber.stop()
        executor.shutdown(wait=True)
        face_landmarker.close()
        if pose_landmarker:
            pose_landmarker.close()
        if hand_landmarker:
            hand_landmarker.close()
        cap.release()
        if args.preview:
            try:
                import cv2
                cv2.destroyAllWindows()
            except Exception:
                pass
        sock.close()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description="BamEngine MediaPipe (Face + Pose + Hand) -> VMC UDP Bridge")
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=39539)
    parser.add_argument("--camera", type=int, default=0)
    parser.add_argument("--camera-width", type=int, default=640, help="Requested webcam capture width (default 640 for 60 FPS)")
    parser.add_argument("--camera-height", type=int, default=480, help="Requested webcam capture height (default 480 for 60 FPS)")
    parser.add_argument("--camera-fps", type=float, default=60.0, help="Requested webcam hardware FPS (default 60)")
    parser.add_argument("--send-fps", type=float, default=120.0, help="Interpolated VMC UDP output rate in Hz (0=lock to camera FPS)")
    parser.add_argument("--hand-stride", type=int, default=1, help="Run HandLandmarker every Nth frame (set 2 for extra FPS on laptops)")
    parser.add_argument("--model-dir", default="Saved/Models/MediaPipe", help="Directory for auto-downloaded MediaPipe .task models")
    parser.add_argument("--model", default="", help="Optional custom face_landmarker.task path")
    parser.add_argument("--no-download", action="store_true", help="Disable automatic .task model download")
    parser.add_argument("--face-only", action="store_true", help="Disable Pose/Hand tracking and run Face/Head only")
    parser.add_argument("--no-hands", action="store_true", help="Disable Hand/Finger landmarker while keeping Pose upper-body/arms")
    parser.add_argument("--no-fingers", action="store_true", help="Track wrist rotation only without 30 finger curl bones")
    parser.add_argument("--no-mirror", action="store_true", help="Disable mirror mode (use anatomical left/right instead of mirror)")
    parser.add_argument("--preview", action="store_true", help="Show OpenCV HUD window with C=Calibrate, M=Mirror, F=FastHand, Q=Quit")
    parser.add_argument("--auto-calibrate-frames", type=int, default=20, help="Initial frames to lock neutral head/spine pose (0=off)")
    parser.add_argument("--idle-arm-down-deg", type=float, default=68.0, help="Relaxed downward arm angle when arms leave camera view")
    parser.add_argument("--smooth", type=float, default=0.55, help="Base 1-Euro responsiveness factor (0.1..1.5, default 0.55)")
    parser.add_argument("--euro-beta", type=float, default=0.42, help="1-Euro velocity cutoff gain (higher = less lag on fast moves)")
    parser.add_argument("--synthetic", action="store_true", help="Send synthetic Upper-Body + Arm Wave + Hand + Face VMC stream")
    parser.add_argument("--fps", type=float, default=60.0)
    parser.add_argument("--seconds", type=float, default=6.0)
    parser.add_argument("--self-test", action="store_true", help="Run deterministic offline math, calibration, 1-Euro, and OSC tests")
    args = parser.parse_args()

    if args.self_test:
        sys.exit(run_self_test())
    elif args.synthetic:
        run_synthetic_stream(args.host, args.port, args.fps, args.seconds)
    else:
        run_webcam_mediapipe(args)
