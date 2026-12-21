"""
BamEngine Track A3 — Articulated Motion RL 학습 및 고정 Seed 평가 스크립트
- 기본 내장: pure-NumPy 선형/MLP 정책 Evolutionary Strategies (외부 대형 ML 프레임워크 없이 즉시 검증 가능)
- 산출물: 무작위 정책 vs 학습 정책의 평균 보상·포즈 오차 비교 + 정책 가중치 JSON 저장(A4 추론 연결용)
"""

import argparse
import json
import os
import time
import numpy as np

from bam_gym_env import BamRLEnv, BamVectorRLEnv


class TanhMLPPolicy:
    """경량 2층 Tanh MLP 정책 (obs_dim -> hidden -> act_dim)"""
    def __init__(self, obs_dim: int, act_dim: int, hidden: int = 16, seed: int = 0):
        self.obs_dim = obs_dim
        self.act_dim = act_dim
        self.hidden = hidden
        rng = np.random.default_rng(seed)
        self.w1 = rng.normal(0.0, 0.2, size=(obs_dim, hidden)).astype(np.float32)
        self.b1 = np.zeros((hidden,), dtype=np.float32)
        self.w2 = rng.normal(0.0, 0.2, size=(hidden, act_dim)).astype(np.float32)
        self.b2 = np.zeros((act_dim,), dtype=np.float32)

    def act(self, obs: np.ndarray) -> np.ndarray:
        x = np.asarray(obs, dtype=np.float32)
        h = np.tanh(x @ self.w1 + self.b1)
        return np.tanh(h @ self.w2 + self.b2)

    def get_flat_params(self) -> np.ndarray:
        return np.concatenate([self.w1.ravel(), self.b1.ravel(), self.w2.ravel(), self.b2.ravel()])

    def set_flat_params(self, flat: np.ndarray):
        i0 = self.obs_dim * self.hidden
        i1 = i0 + self.hidden
        i2 = i1 + self.hidden * self.act_dim
        self.w1 = flat[:i0].reshape(self.obs_dim, self.hidden).astype(np.float32)
        self.b1 = flat[i0:i1].reshape(self.hidden).astype(np.float32)
        self.w2 = flat[i1:i2].reshape(self.hidden, self.act_dim).astype(np.float32)
        self.b2 = flat[i2:].reshape(self.act_dim).astype(np.float32)

    def save_json(self, path: str, metadata: dict):
        os.makedirs(os.path.dirname(path) or ".", exist_ok=True)
        payload = {
            "format": "bam_rl_mlp_v1",
            "obs_dim": self.obs_dim,
            "hidden_dim": self.hidden,
            "act_dim": self.act_dim,
            "activation": "tanh",
            "metadata": metadata,
            "weights": {
                "w1": self.w1.tolist(),
                "b1": self.b1.tolist(),
                "w2": self.w2.tolist(),
                "b2": self.b2.tolist(),
            },
        }
        with open(path, "w", encoding="utf-8") as f:
            json.dump(payload, f, indent=2)


def evaluate_single(env: BamRLEnv, policy, seeds: list[int], max_steps: int) -> tuple[float, float]:
    rewards = []
    pose_errs = []
    for s in seeds:
        obs, _ = env.reset(seed=s)
        ep_rew = 0.0
        ep_err = []
        for _ in range(max_steps):
            action = env.action_space.sample() if policy is None else policy.act(obs)
            obs, rew, term, trunc, info = env.step(action)
            ep_rew += rew
            if isinstance(info, dict) and "pose_error" in info:
                ep_err.append(float(info["pose_error"]))
            if term or trunc:
                break
        rewards.append(ep_rew)
        pose_errs.append(float(np.mean(ep_err)) if ep_err else 0.0)
    return float(np.mean(rewards)), float(np.mean(pose_errs))


def evaluate_batch_vec(venv: BamVectorRLEnv, policies: list[TanhMLPPolicy], seed: int, steps: int) -> tuple[np.ndarray, np.ndarray]:
    assert len(policies) == venv.num_envs
    obs, _ = venv.reset(seed=seed)
    total_rew = np.zeros((venv.num_envs,), dtype=np.float32)
    err_sum = np.zeros((venv.num_envs,), dtype=np.float32)
    alive = np.ones((venv.num_envs,), dtype=bool)
    step_counts = np.zeros((venv.num_envs,), dtype=np.int32)

    for _ in range(steps):
        actions = [policies[i].act(obs[i]) for i in range(venv.num_envs)]
        obs, rew, term, trunc, info = venv.step(actions)
        infos = info.get("infos", [])
        for i in range(venv.num_envs):
            if not alive[i]:
                continue
            total_rew[i] += rew[i]
            step_counts[i] += 1
            if i < len(infos) and isinstance(infos[i], dict) and "pose_error" in infos[i]:
                err_sum[i] += float(infos[i]["pose_error"])
            if term[i] or trunc[i]:
                alive[i] = False
        if not alive.any():
            break

    mean_err = err_sum / np.maximum(step_counts, 1)
    return total_rew, mean_err


def train_es_vectorized(host: str, port: int, generations: int, episode_steps: int, sigma: float, lr: float, hidden: int, out_path: str):
    venv = BamVectorRLEnv(host=host, port=port)
    obs_dim = int(venv.single_observation_space.shape[0])
    act_dim = int(venv.single_action_space.shape[0])
    pop_size = venv.num_envs
    print(f"[Train] Connected vectorized env: num_envs={pop_size}, obs_dim={obs_dim}, act_dim={act_dim}")

    policy = TanhMLPPolicy(obs_dim, act_dim, hidden=hidden, seed=42)
    theta = policy.get_flat_params()
    rng = np.random.default_rng(2026)

    # 기준선: 무작위 정책
    obs, _ = venv.reset(seed=9000)
    rand_rew = np.zeros((pop_size,), dtype=np.float32)
    rand_err = np.zeros((pop_size,), dtype=np.float32)
    for _ in range(episode_steps):
        actions = [venv.single_action_space.sample() for _ in range(pop_size)]
        obs, rew, _, _, info = venv.step(actions)
        rand_rew += rew
        infos = info.get("infos", [])
        for i in range(pop_size):
            if i < len(infos) and isinstance(infos[i], dict) and "pose_error" in infos[i]:
                rand_err[i] += float(infos[i]["pose_error"])
    rand_mean_rew = float(np.mean(rand_rew))
    rand_mean_err = float(np.mean(rand_err / episode_steps))
    print(f"[Baseline Random] mean_reward={rand_mean_rew:.2f}, mean_pose_error={rand_mean_err:.4f} rad")

    t0 = time.perf_counter()
    best_rew = -1e9
    best_theta = theta.copy()

    for gen in range(1, generations + 1):
        eps = rng.normal(0.0, 1.0, size=(pop_size, theta.size)).astype(np.float32)
        if pop_size >= 2:
            half = pop_size // 2
            eps[half:2 * half] = -eps[:half]  # Antithetic sampling for lower variance

        candidates = []
        for i in range(pop_size):
            cand = TanhMLPPolicy(obs_dim, act_dim, hidden=hidden)
            cand.set_flat_params(theta + sigma * eps[i])
            candidates.append(cand)

        fit, errs = evaluate_batch_vec(venv, candidates, seed=1000 + gen, steps=episode_steps)
        best_idx = int(np.argmax(fit))
        if float(fit[best_idx]) > best_rew:
            best_rew = float(fit[best_idx])
            best_theta = (theta + sigma * eps[best_idx]).copy()

        std = float(np.std(fit))
        if std > 1e-6:
            adv = (fit - float(np.mean(fit))) / std
            grad = (eps.T @ adv) / (pop_size * sigma)
            theta = theta + lr * grad

        if gen == 1 or gen % max(1, generations // 10) == 0 or gen == generations:
            print(f"[Gen {gen:3d}/{generations}] mean_rew={float(np.mean(fit)):.2f}, max_rew={float(np.max(fit)):.2f}, mean_pose_err={float(np.mean(errs)):.4f} rad")

    elapsed = time.perf_counter() - t0
    policy.set_flat_params(best_theta)

    # 고정 seed 최종 평가
    eval_policies = [policy for _ in range(pop_size)]
    eval_rew, eval_err = evaluate_batch_vec(venv, eval_policies, seed=9000, steps=episode_steps)
    eval_mean_rew = float(np.mean(eval_rew))
    eval_mean_err = float(np.mean(eval_err))
    print(f"[Trained Policy] mean_reward={eval_mean_rew:.2f} (vs random {rand_mean_rew:.2f}), mean_pose_error={eval_mean_err:.4f} rad (vs random {rand_mean_err:.4f} rad) in {elapsed:.1f}s")

    policy.save_json(out_path, {
        "env": "articulated_track",
        "generations": generations,
        "pop_size": pop_size,
        "episode_steps": episode_steps,
        "baseline_random_reward": rand_mean_rew,
        "baseline_random_pose_error": rand_mean_err,
        "trained_eval_reward": eval_mean_rew,
        "trained_eval_pose_error": eval_mean_err,
    })
    print(f"[Saved] Policy weights written to {out_path}")
    venv.close()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description="Train ArticulatedMotionRLEnvironment with pure-NumPy ES")
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=9999)
    parser.add_argument("--generations", type=int, default=40)
    parser.add_argument("--steps", type=int, default=120)
    parser.add_argument("--sigma", type=float, default=0.15)
    parser.add_argument("--lr", type=float, default=0.04)
    parser.add_argument("--hidden", type=int, default=16)
    parser.add_argument("--out", default="Saved/RL/articulated_track_policy.json")
    args = parser.parse_args()

    train_es_vectorized(args.host, args.port, args.generations, args.steps, args.sigma, args.lr, args.hidden, args.out)
