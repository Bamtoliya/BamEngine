"""
BamEngine Track 1-C — bam_rl_mlp_v1 JSON 정책 -> ONNX (opset 13) 내보내기 브리지
A3(train_articulated_rl.py)에서 학습한 JSON 정책을 C++ OnnxRLPolicy(-DBAMENGINE_ENABLE_ONNX=ON)가
직접 읽을 수 있는 표준 .onnx 모델로 변환하고 선택적으로 onnxruntime 수치 동등성을 검증한다.

사용 예:
  python Tools/RL/export_policy_onnx.py --in Saved/RL/articulated_track_policy.json --out Saved/RL/articulated_track_policy.onnx --verify
"""

import argparse
import json
import os
import numpy as np


def load_bam_mlp_json(path: str) -> dict:
    with open(path, "r", encoding="utf-8") as f:
        data = json.load(f)
    if data.get("format") != "bam_rl_mlp_v1":
        raise ValueError(f"Unsupported format: {data.get('format')} (expected bam_rl_mlp_v1)")
    return data


def numpy_forward(data: dict, x: np.ndarray) -> np.ndarray:
    w = data["weights"]
    w1 = np.asarray(w["w1"], dtype=np.float32)
    b1 = np.asarray(w["b1"], dtype=np.float32)
    w2 = np.asarray(w["w2"], dtype=np.float32)
    b2 = np.asarray(w["b2"], dtype=np.float32)
    h = np.tanh(x @ w1 + b1)
    y = np.tanh(h @ w2 + b2)
    scale = float(data.get("action_scale", 1.0))
    return y * scale


def export_via_onnx(data: dict, out_path: str):
    import onnx
    from onnx import TensorProto, helper, numpy_helper

    obs_dim = int(data["obs_dim"])
    act_dim = int(data["act_dim"])
    scale = float(data.get("action_scale", 1.0))
    w = data["weights"]

    w1 = np.asarray(w["w1"], dtype=np.float32)
    b1 = np.asarray(w["b1"], dtype=np.float32)
    w2 = np.asarray(w["w2"], dtype=np.float32)
    b2 = np.asarray(w["b2"], dtype=np.float32)

    initializers = [
        numpy_helper.from_array(w1, name="w1"),
        numpy_helper.from_array(b1, name="b1"),
        numpy_helper.from_array(w2, name="w2"),
        numpy_helper.from_array(b2, name="b2"),
    ]
    nodes = [
        helper.make_node("MatMul", ["obs", "w1"], ["mm1"]),
        helper.make_node("Add", ["mm1", "b1"], ["lin1"]),
        helper.make_node("Tanh", ["lin1"], ["h1"]),
        helper.make_node("MatMul", ["h1", "w2"], ["mm2"]),
        helper.make_node("Add", ["mm2", "b2"], ["lin2"]),
    ]

    if abs(scale - 1.0) > 1e-6:
        initializers.append(numpy_helper.from_array(np.array([scale], dtype=np.float32), name="action_scale"))
        nodes.append(helper.make_node("Tanh", ["lin2"], ["raw_act"]))
        nodes.append(helper.make_node("Mul", ["raw_act", "action_scale"], ["action"]))
    else:
        nodes.append(helper.make_node("Tanh", ["lin2"], ["action"]))

    graph = helper.make_graph(
        nodes,
        "BamEngineMlpPolicy",
        [helper.make_tensor_value_info("obs", TensorProto.FLOAT, [1, obs_dim])],
        [helper.make_tensor_value_info("action", TensorProto.FLOAT, [1, act_dim])],
        initializer=initializers,
    )
    model = helper.make_model(graph, opset_imports=[helper.make_opsetid("", 13)])
    onnx.checker.check_model(model)
    os.makedirs(os.path.dirname(out_path) or ".", exist_ok=True)
    onnx.save(model, out_path)


def verify_onnx(data: dict, onnx_path: str):
    import onnxruntime as ort

    sess = ort.InferenceSession(onnx_path, providers=["CPUExecutionProvider"])
    obs_dim = int(data["obs_dim"])
    rng = np.random.default_rng(2026)
    sample = rng.normal(0.0, 1.0, size=(1, obs_dim)).astype(np.float32)
    ref = numpy_forward(data, sample)
    got = sess.run(None, {"obs": sample})[0]
    max_diff = float(np.max(np.abs(ref - got)))
    print(f"[Verify ONNX] max_abs_diff={max_diff:.2e} ({'PASSED' if max_diff < 1e-5 else 'FAILED'})")
    if max_diff >= 1e-5:
        raise RuntimeError(f"ONNX numerical mismatch: max_abs_diff={max_diff}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description="Export bam_rl_mlp_v1 JSON policy to ONNX opset 13")
    parser.add_argument("--in", dest="in_path", required=True)
    parser.add_argument("--out", dest="out_path", required=True)
    parser.add_argument("--verify", action="store_true", help="Verify output against NumPy via onnxruntime")
    args = parser.parse_args()

    policy_data = load_bam_mlp_json(args.in_path)
    try:
        export_via_onnx(policy_data, args.out_path)
    except ImportError as exc:
        raise RuntimeError("ONNX export requires the 'onnx' Python package: pip install onnx") from exc

    print(f"[Exported] ONNX policy written to {args.out_path} (obs_dim={policy_data['obs_dim']}, act_dim={policy_data['act_dim']})")
    if args.verify:
        try:
            verify_onnx(policy_data, args.out_path)
        except ImportError as exc:
            raise RuntimeError("Verification requires 'onnxruntime': pip install onnxruntime") from exc
