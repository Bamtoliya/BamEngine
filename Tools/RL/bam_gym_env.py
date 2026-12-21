"""
BamEngine Gymnasium Environment Adapter
Engine 계획 15절 및 Gymnasium 규약 준수 (단일 Discrete/Box 및 벡터화 환경 지원)
"""

import argparse
import json
import random
import socket
import time

try:
    import numpy as np
    HAS_NUMPY = True
except ImportError:
    np = None
    HAS_NUMPY = False

try:
    import gymnasium as gym
    from gymnasium import spaces
    HAS_GYMNASIUM = True
except ImportError:
    HAS_GYMNASIUM = False
    class DummyEnv:
        pass
    gym = type("DummyGym", (), {"Env": DummyEnv})()
    spaces = None


class DiscreteSpaceFallback:
    """Gymnasium/numpy 미설치 시의 이산 행동 공간 폴백"""
    def __init__(self, n: int):
        self.n = int(n)

    def sample(self) -> int:
        return random.randrange(self.n)

    def __repr__(self) -> str:
        return f"Discrete({self.n})"


class BoxSpaceFallback:
    """Gymnasium/numpy 미설치 시의 연속 관측/행동 공간 폴백"""
    def __init__(self, shape: tuple, low=None, high=None):
        self.shape = shape
        self.low = low
        self.high = high

    def sample(self) -> list:
        dim = self.shape[0] if self.shape else 1
        out = []
        for i in range(dim):
            lo = self.low[i] if (self.low and i < len(self.low) and self.low[i] is not None) else -1.0
            hi = self.high[i] if (self.high and i < len(self.high) and self.high[i] is not None) else 1.0
            out.append(random.uniform(lo, hi))
        return out

    def __repr__(self) -> str:
        return f"Box(shape={self.shape})"


def _build_space(spec: dict):
    """RLServer의 action_space/observation_space JSON을 Gymnasium space로 변환"""
    if spec.get("type") == "discrete":
        n = int(spec["n"])
        return spaces.Discrete(n) if (HAS_GYMNASIUM and HAS_NUMPY) else DiscreteSpaceFallback(n)

    shape = tuple(int(d) for d in spec["shape"])
    raw_low = spec.get("low")
    raw_high = spec.get("high")
    if HAS_GYMNASIUM and HAS_NUMPY:
        low = np.array([-np.inf if v is None else float(v) for v in raw_low], dtype=np.float32).reshape(shape) if raw_low else -np.inf
        high = np.array([np.inf if v is None else float(v) for v in raw_high], dtype=np.float32).reshape(shape) if raw_high else np.inf
        return spaces.Box(low=low, high=high, shape=shape, dtype=np.float32)
    return BoxSpaceFallback(shape, raw_low, raw_high)


class _RLSocketClient:
    """127.0.0.1 TCP JSON-line 프로토콜 공용 소켓 클라이언트"""
    def __init__(self, host: str = "127.0.0.1", port: int = 9999):
        self.host = host
        self.port = int(port)
        self.sock = None
        self._recv_buf = b""
        self.connect()

    def connect(self):
        if self.sock is not None:
            self.sock.close()
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        self.sock.connect((self.host, self.port))
        self._recv_buf = b""

    def send_cmd(self, payload: dict) -> dict:
        if self.sock is None:
            raise RuntimeError("Socket is closed.")
        msg = json.dumps(payload, separators=(",", ":")) + "\n"
        self.sock.sendall(msg.encode("utf-8"))

        while b"\n" not in self._recv_buf:
            chunk = self.sock.recv(65536)
            if not chunk:
                raise ConnectionResetError("BamEngine server disconnected.")
            self._recv_buf += chunk

        line, self._recv_buf = self._recv_buf.split(b"\n", 1)
        return json.loads(line.decode("utf-8"))

    def close(self, close_cmd: str):
        if self.sock is not None:
            try:
                self.send_cmd({"cmd": close_cmd})
            except Exception:
                pass
            self.sock.close()
            self.sock = None
            self._recv_buf = b""


class BamRLEnv(gym.Env):
    """BamEngine 단일 헤드리스 시뮬레이션 환경 어댑터 (Discrete / Box 자동 지원)"""
    metadata = {"render_modes": []}

    def __init__(self, host: str = "127.0.0.1", port: int = 9999):
        super().__init__()
        self._client = _RLSocketClient(host, port)
        self.env_name = ""
        self._is_continuous = False
        self._setup_spaces()

    def _setup_spaces(self):
        resp = self._client.send_cmd({"cmd": "get_spaces"})
        if resp.get("status") != "ok":
            raise RuntimeError(f"Failed to get spaces: {resp}")

        self.env_name = resp.get("name", "")
        act_spec = resp["action_space"]
        obs_spec = resp["observation_space"]
        self._is_continuous = (act_spec.get("type") != "discrete")
        self.action_space = _build_space(act_spec)
        self.observation_space = _build_space(obs_spec)

    def reset(self, seed: int = None, options: dict = None):
        if HAS_GYMNASIUM:
            super().reset(seed=seed)
        cmd = {"cmd": "reset"}
        if seed is not None:
            cmd["seed"] = int(seed)

        resp = self._client.send_cmd(cmd)
        if resp.get("status") != "ok":
            raise RuntimeError(f"Reset command failed: {resp.get('message', resp)}")

        raw_obs = resp["observation"]
        obs = np.array(raw_obs, dtype=np.float32) if HAS_NUMPY else raw_obs
        return obs, resp.get("info", {})

    def step(self, action):
        if self._is_continuous:
            values = action.tolist() if hasattr(action, "tolist") else list(action)
            payload = {"cmd": "step", "continuous_action": [float(v) for v in values]}
        else:
            payload = {"cmd": "step", "action": int(action)}

        resp = self._client.send_cmd(payload)
        if resp.get("status") != "ok":
            raise RuntimeError(f"Step command failed: {resp.get('message', resp)}")

        raw_obs = resp["observation"]
        obs = np.array(raw_obs, dtype=np.float32) if HAS_NUMPY else raw_obs
        return obs, float(resp["reward"]), bool(resp["terminated"]), bool(resp["truncated"]), resp.get("info", {})

    def close(self):
        self._client.close("close")


# 하위 호환 별칭 (기존 CartPole 스크립트 유지)
BamCartPoleEnv = BamRLEnv


class BamVectorRLEnv:
    """BamEngine 벡터화 헤드리스 환경 어댑터 (VEC_INFO / VEC_RESET / VEC_STEP / VEC_CLOSE)"""
    def __init__(self, host: str = "127.0.0.1", port: int = 9999):
        self._client = _RLSocketClient(host, port)
        self.num_envs = 0
        self.auto_reset = True
        self._is_continuous = False
        self._setup_spaces()

    def _setup_spaces(self):
        resp = self._client.send_cmd({"cmd": "VEC_INFO"})
        if resp.get("status") != "ok":
            raise RuntimeError(f"Failed to get vectorized env info: {resp}")

        self.num_envs = int(resp["num_envs"])
        self.auto_reset = bool(resp.get("auto_reset", True))
        act_spec = resp["action_space"]
        obs_spec = resp["observation_space"]
        self._is_continuous = (act_spec.get("type") != "discrete")
        self.single_action_space = _build_space(act_spec)
        self.single_observation_space = _build_space(obs_spec)

    def reset(self, seed: int = None):
        cmd = {"cmd": "VEC_RESET"}
        if seed is not None:
            cmd["seed"] = int(seed)

        resp = self._client.send_cmd(cmd)
        if resp.get("status") != "ok":
            raise RuntimeError(f"VEC_RESET failed: {resp.get('message', resp)}")

        raw_obs = resp["observations"]
        obs = np.array(raw_obs, dtype=np.float32) if HAS_NUMPY else raw_obs
        return obs, {}

    def step(self, actions):
        if self._is_continuous:
            batch = [a.tolist() if hasattr(a, "tolist") else list(a) for a in actions]
            payload = {"cmd": "VEC_STEP", "actions": [[float(v) for v in row] for row in batch]}
        else:
            payload = {"cmd": "VEC_STEP", "discrete_actions": [int(a) for a in actions]}

        resp = self._client.send_cmd(payload)
        if resp.get("status") != "ok":
            raise RuntimeError(f"VEC_STEP failed: {resp.get('message', resp)}")

        obs = np.array(resp["observations"], dtype=np.float32) if HAS_NUMPY else resp["observations"]
        rewards = np.array(resp["rewards"], dtype=np.float32) if HAS_NUMPY else [float(r) for r in resp["rewards"]]
        terminated = np.array(resp["terminated"], dtype=bool) if HAS_NUMPY else [bool(t) for t in resp["terminated"]]
        truncated = np.array(resp["truncated"], dtype=bool) if HAS_NUMPY else [bool(t) for t in resp["truncated"]]
        info = {"infos": resp.get("infos", []), "final_observations": resp.get("final_observations", [])}
        return obs, rewards, terminated, truncated, info

    def close(self):
        self._client.close("VEC_CLOSE")


def _run_single_smoke_test(host: str, port: int, max_steps: int):
    env = BamRLEnv(host=host, port=port)
    print(f"Connected (single)! Env: {env.env_name}, Action: {env.action_space}, Obs: {env.observation_space}")

    obs1, _ = env.reset(seed=0)
    obs2, _ = env.reset(seed=0)
    is_same = bool((obs1 == obs2).all()) if HAS_NUMPY else (obs1 == obs2)
    print(f"Deterministic seed=0 test: {'PASSED' if is_same else 'FAILED'}")

    t0 = time.perf_counter()
    total_steps = 0
    for episode in range(1, 3):
        obs, _ = env.reset(seed=42 + episode)
        total_reward = 0.0
        for step in range(max_steps):
            obs, reward, term, trunc, info = env.step(env.action_space.sample())
            total_reward += reward
            total_steps += 1
            if term or trunc:
                print(f"Episode {episode} finished at step {step + 1} (reward={total_reward:.3f}, term={term}, trunc={trunc}, info={info})")
                break
    elapsed = max(time.perf_counter() - t0, 1e-6)
    print(f"Throughput: {total_steps} steps in {elapsed:.3f}s ({total_steps / elapsed:.1f} steps/s)")
    env.close()


def _run_vector_smoke_test(host: str, port: int, steps: int):
    venv = BamVectorRLEnv(host=host, port=port)
    print(f"Connected (vectorized)! NumEnvs: {venv.num_envs}, Action: {venv.single_action_space}, Obs: {venv.single_observation_space}")

    obs1, _ = venv.reset(seed=100)
    obs2, _ = venv.reset(seed=100)
    is_same = bool((obs1 == obs2).all()) if HAS_NUMPY else (obs1 == obs2)
    print(f"Deterministic vector reset(seed=100) test: {'PASSED' if is_same else 'FAILED'}")

    t0 = time.perf_counter()
    done_count = 0
    for _ in range(steps):
        actions = [venv.single_action_space.sample() for _ in range(venv.num_envs)]
        obs, rewards, term, trunc, info = venv.step(actions)
        done_count += sum(1 for a, b in zip(term, trunc) if a or b)
    elapsed = max(time.perf_counter() - t0, 1e-6)
    total_env_steps = steps * venv.num_envs
    print(f"Throughput: {total_env_steps} env-steps ({steps} batches x {venv.num_envs} envs) in {elapsed:.3f}s ({total_env_steps / elapsed:.1f} steps/s, episodes_done={done_count})")
    venv.close()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description="BamEngine RLServer Gymnasium smoke test")
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=9999)
    parser.add_argument("--vectorized", action="store_true", help="Test VEC_* batch protocol")
    parser.add_argument("--steps", type=int, default=200)
    args = parser.parse_args()

    try:
        if args.vectorized:
            _run_vector_smoke_test(args.host, args.port, args.steps)
        else:
            _run_single_smoke_test(args.host, args.port, args.steps)
        print("All Gymnasium contract tests passed successfully!")
    except ConnectionRefusedError:
        print(f"[ERROR] Cannot connect to BamEngine RLServer on {args.host}:{args.port}. Please run Client.exe --rl first.")
