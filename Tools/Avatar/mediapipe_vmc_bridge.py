"""
BamEngine Track B3 — MediaPipe Face Landmarker -> VMC Protocol (OSC over UDP) Bridge
RLR-05 결정에 따라 엔진 코어에 MediaPipe/OpenCV C++ 의존성을 추가하지 않고,
외부 Python 워커가 웹캠(또는 --synthetic 테스트 스트림)에서 52 ARKit 블렌드쉐이프 + Head 회전을
표준 VMC UDP 포트(기본 127.0.0.1:39539)로 송신한다.

사용 예:
  1) 웹캠 실환경 (pip install opencv-python mediapipe numpy):
     python Tools/Avatar/mediapipe_vmc_bridge.py --model face_landmarker.task --port 39539
  2) 웹캠/MediaPipe 없이 VMC 송신 스모크 테스트:
     python Tools/Avatar/mediapipe_vmc_bridge.py --synthetic --port 39539 --seconds 5
"""

import argparse
import math
import socket
import struct
import time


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
            payload.extend(struct.pack(">f", a))
        elif isinstance(a, str):
            tags.append("s")
            payload.extend(_osc_str(a))
        else:
            raise TypeError(f"Unsupported OSC arg type: {type(a)}")
    return _osc_str(address) + _osc_str("".join(tags)) + bytes(payload)


def encode_osc_bundle(messages: list[bytes], timetag: int = 1) -> bytes:
    out = bytearray(b"#bundle\x00")
    out.extend(struct.pack(">Q", timetag))
    for msg in messages:
        out.extend(struct.pack(">I", len(msg)))
        out.extend(msg)
    return bytes(out)


def rot_matrix_to_quat_xyzw(m) -> tuple[float, float, float, float]:
    """3x3 회전 행렬 -> 정규화된 쿼터니언 (x, y, z, w)"""
    tr = float(m[0][0] + m[1][1] + m[2][2])
    if tr > 0.0:
        s = math.sqrt(tr + 1.0) * 2.0
        w = 0.25 * s
        x = (float(m[2][1]) - float(m[1][2])) / s
        y = (float(m[0][2]) - float(m[2][0])) / s
        z = (float(m[1][0]) - float(m[0][1])) / s
    elif float(m[0][0]) > float(m[1][1]) and float(m[0][0]) > float(m[2][2]):
        s = math.sqrt(1.0 + float(m[0][0]) - float(m[1][1]) - float(m[2][2])) * 2.0
        w = (float(m[2][1]) - float(m[1][2])) / s
        x = 0.25 * s
        y = (float(m[0][1]) + float(m[1][0])) / s
        z = (float(m[0][2]) + float(m[2][0])) / s
    elif float(m[1][1]) > float(m[2][2]):
        s = math.sqrt(1.0 + float(m[1][1]) - float(m[0][0]) - float(m[2][2])) * 2.0
        w = (float(m[0][2]) - float(m[2][0])) / s
        x = (float(m[0][1]) + float(m[1][0])) / s
        y = 0.25 * s
        z = (float(m[1][2]) + float(m[2][1])) / s
    else:
        s = math.sqrt(1.0 + float(m[2][2]) - float(m[0][0]) - float(m[1][1])) * 2.0
        w = (float(m[1][0]) - float(m[0][1])) / s
        x = (float(m[0][2]) + float(m[2][0])) / s
        y = (float(m[1][2]) + float(m[2][1])) / s
        z = 0.25 * s
    norm = math.sqrt(x * x + y * y + z * z + w * w)
    if norm < 1e-8:
        return (0.0, 0.0, 0.0, 1.0)
    return (x / norm, y / norm, z / norm, w / norm)


def build_vmc_face_bundle(head_quat_xyzw: tuple[float, float, float, float], blendshapes: dict[str, float], ok_flag: int = 1) -> bytes:
    qx, qy, qz, qw = head_quat_xyzw
    msgs = [
        encode_osc_message("/VMC/Ext/OK", [int(ok_flag)]),
        encode_osc_message("/VMC/Ext/Bone/Pos", ["Head", 0.0, 0.0, 0.0, float(qx), float(qy), float(qz), float(qw)]),
    ]
    for name, val in blendshapes.items():
        msgs.append(encode_osc_message("/VMC/Ext/Blend/Val", [str(name), float(val)]))
    msgs.append(encode_osc_message("/VMC/Ext/Blend/Apply", []))
    return encode_osc_bundle(msgs, int(time.time() * 1_000_000))


def run_synthetic_stream(host: str, port: int, fps: float, seconds: float):
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    dt = 1.0 / max(fps, 1.0)
    t0 = time.perf_counter()
    frames = 0
    print(f"[MediaPipeVMC] Sending synthetic ARKit/VMC stream to {host}:{port} at {fps:.0f} Hz for {seconds:.1f}s...")
    try:
        while (time.perf_counter() - t0) < seconds:
            t = time.perf_counter() - t0
            yaw = 0.35 * math.sin(2.0 * math.pi * 0.5 * t)
            q = (0.0, math.sin(yaw * 0.5), 0.0, math.cos(yaw * 0.5))
            blink = max(0.0, math.sin(2.0 * math.pi * 0.3 * t)) ** 8
            jaw = 0.5 * (1.0 + math.sin(2.0 * math.pi * 1.2 * t))
            smile = 0.5 * (1.0 + math.cos(2.0 * math.pi * 0.4 * t))
            blends = {
                "eyeBlinkLeft": blink,
                "eyeBlinkRight": blink,
                "jawOpen": jaw * 0.7,
                "mouthSmileLeft": smile * 0.6,
                "mouthSmileRight": smile * 0.6,
            }
            sock.sendto(build_vmc_face_bundle(q, blends, ok_flag=1), (host, port))
            frames += 1
            time.sleep(dt)
    finally:
        sock.close()
    print(f"[MediaPipeVMC] Sent {frames} VMC bundles.")


def run_webcam_mediapipe(host: str, port: int, camera_index: int, model_path: str):
    try:
        import cv2
        import mediapipe as mp
        from mediapipe.tasks import python as mp_python
        from mediapipe.tasks.python import vision as mp_vision
    except ImportError as exc:
        raise RuntimeError(
            "Webcam mode requires 'opencv-python' and 'mediapipe'. "
            "Install with: pip install opencv-python mediapipe numpy (or use --synthetic)."
        ) from exc

    base_opts = mp_python.BaseOptions(model_asset_path=model_path)
    opts = mp_vision.FaceLandmarkerOptions(
        base_options=base_opts,
        output_face_blendshapes=True,
        output_facial_transformation_matrixes=True,
        num_faces=1,
    )
    landmarker = mp_vision.FaceLandmarker.create_from_options(opts)
    cap = cv2.VideoCapture(camera_index)
    if not cap.isOpened():
        raise RuntimeError(f"Failed to open webcam index {camera_index}")

    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    print(f"[MediaPipeVMC] Streaming webcam #{camera_index} -> {host}:{port} (Ctrl+C to stop)")
    try:
        while True:
            ok, frame_bgr = cap.read()
            if not ok:
                time.sleep(0.01)
                continue
            frame_rgb = cv2.cvtColor(frame_bgr, cv2.COLOR_BGR2RGB)
            mp_image = mp.Image(image_format=mp.ImageFormat.SRGB, data=frame_rgb)
            res = landmarker.detect(mp_image)

            if res.face_blendshapes and len(res.face_blendshapes) > 0:
                blends = {cat.category_name: float(cat.score) for cat in res.face_blendshapes[0]}
                head_q = (0.0, 0.0, 0.0, 1.0)
                if res.facial_transformation_matrixes and len(res.facial_transformation_matrixes) > 0:
                    mat = res.facial_transformation_matrixes[0]
                    head_q = rot_matrix_to_quat_xyzw(mat)
                sock.sendto(build_vmc_face_bundle(head_q, blends, ok_flag=1), (host, port))
            else:
                sock.sendto(encode_osc_message("/VMC/Ext/OK", [0]), (host, port))
    except KeyboardInterrupt:
        pass
    finally:
        cap.release()
        sock.close()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description="MediaPipe Face Landmarker -> VMC UDP Bridge")
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=39539)
    parser.add_argument("--camera", type=int, default=0)
    parser.add_argument("--model", default="face_landmarker.task", help="Path to MediaPipe face_landmarker.task")
    parser.add_argument("--synthetic", action="store_true", help="Send synthetic ARKit/VMC test stream without webcam")
    parser.add_argument("--fps", type=float, default=30.0)
    parser.add_argument("--seconds", type=float, default=3.0)
    args = parser.parse_args()

    if args.synthetic:
        run_synthetic_stream(args.host, args.port, args.fps, args.seconds)
    else:
        run_webcam_mediapipe(args.host, args.port, args.camera, args.model)
