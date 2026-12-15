"""물 잔물결 기울기 맵을 굽는다(WaterRenderingRebuildPlan 3.5절, R2b C안).

바다 스펙트럼의 꼬리(2D 파수 스펙트럼 F(k) ∝ k^-4, 대역마다 기울기 분산이 같음)에 방향 분포를 곱해
백색 잡음을 거르고, 기울기 i·k·h를 역 FFT해 이음매 없이 반복되는 기울기 장을 만든다.

출력 형식(waterSurface.hlsli의 EvaluateWaterSurface와 같은 약속):
  R, G = 정규화 기울기(∂h/∂u, ∂h/∂v)를 ±SLOPE_RANGE에서 0~1로, B = 평균 제곱 기울기 ÷ MEAN_SQUARE_RANGE, A = 1.
  전체 평균 제곱 기울기는 1로 정규화한다. 바람은 +u 방향이다.
  커스틱(waterSurface.hlsli WaterCaustics)이 이 맵의 밉별 곡률 RMS 표(WATER_RIPPLE_CURVATURE_LOG2)를 쓰므로 스펙트럼·시드를 바꾸면 표도 다시 잰다.

사용: python Tools/Scripts/generate_water_ripple_slope.py [출력 경로]
"""
import sys
from pathlib import Path

import numpy as np
from PIL import Image

SIZE = 512
SEED = 20261215
SLOPE_RANGE = 3.0         # 셰이더: (rg * 2 - 1) * 3
MEAN_SQUARE_RANGE = 9.0   # 셰이더: b * 9
LOW_CUT_CYCLES = 4.0      # 타일당 4주기보다 긴 파장은 정점 대역 몫이라 자른다
ISOTROPIC_FLOOR = 0.1     # 방향 분포 0.1 + 0.9·cos²θ (바람과 수직인 잔물결도 조금 남긴다)

DEFAULT_OUTPUT = Path(__file__).resolve().parents[2] / "Engine/Resources/Texture/Water/WaterRippleSlope.png"


def bake(size=SIZE, seed=SEED):
    rng = np.random.default_rng(seed)
    noise = np.fft.fft2(rng.standard_normal((size, size)))

    # 파수는 타일당 주기 수(cycles) 단위. 축 0 = v(행), 축 1 = u(열).
    freq = np.fft.fftfreq(size) * size
    kv, ku = np.meshgrid(freq, freq, indexing="ij")
    k = np.hypot(ku, kv)
    k_safe = np.where(k > 0.0, k, 1.0)

    spectrum = k_safe ** -4.0
    direction = ISOTROPIC_FLOOR + (1.0 - ISOTROPIC_FLOOR) * (ku / k_safe) ** 2
    nyquist = size * 0.5
    low_cut = np.clip((k - LOW_CUT_CYCLES * 0.5) / (LOW_CUT_CYCLES * 0.5), 0.0, 1.0)  # 2~4주기에서 부드럽게 켬
    high_cut = np.clip((nyquist - k) / (nyquist * 0.25), 0.0, 1.0)                   # 나이퀴스트의 3/4부터 줄임
    amplitude = np.sqrt(spectrum * direction) * low_cut * high_cut
    amplitude[0, 0] = 0.0

    height = noise * amplitude
    slope_u = np.fft.ifft2(height * 1j * ku).real
    slope_v = np.fft.ifft2(height * 1j * kv).real

    mean_square = np.mean(slope_u ** 2 + slope_v ** 2)
    scale = 1.0 / np.sqrt(mean_square)
    return slope_u * scale, slope_v * scale


def encode(slope_u, slope_v):
    rg = np.clip(np.stack([slope_u, slope_v], axis=-1) / SLOPE_RANGE * 0.5 + 0.5, 0.0, 1.0)
    b = np.clip((slope_u ** 2 + slope_v ** 2) / MEAN_SQUARE_RANGE, 0.0, 1.0)
    rgba = np.concatenate([rg, b[..., None], np.ones_like(b)[..., None]], axis=-1)
    return np.round(rgba * 255.0).astype(np.uint8)


def self_check(slope_u, slope_v, pixels):
    total = slope_u ** 2 + slope_v ** 2
    assert abs(total.mean() - 1.0) < 1e-6, "평균 제곱 기울기가 1로 정규화돼야 한다"
    assert abs(slope_u.mean()) < 1e-6 and abs(slope_v.mean()) < 1e-6, "기울기 평균은 0이어야 한다"
    # 바람(+u) 방향 기울기가 수직 방향보다 커야 한다(방향 분포).
    assert (slope_u ** 2).mean() > 2.0 * (slope_v ** 2).mean(), "바람 방향 기울기가 우세해야 한다"
    clipped = np.mean((np.abs(slope_u) > SLOPE_RANGE) | (np.abs(slope_v) > SLOPE_RANGE) | (total > MEAN_SQUARE_RANGE))
    assert clipped < 0.005, f"범위 밖으로 잘린 텍셀이 너무 많다({clipped:.4%})"
    decoded = pixels[..., :3].astype(np.float64) / 255.0
    decoded_square = decoded[..., 2] * MEAN_SQUARE_RANGE
    assert abs(decoded_square.mean() - 1.0) < 0.03, "B 채널의 평균 제곱 기울기가 1 근처여야 한다"
    assert np.all(pixels[..., 3] == 255), "A는 모두 1이어야 한다(밉 축소 시 알파 가중 방지)"
    return clipped, (slope_u ** 2).mean(), (slope_v ** 2).mean()


def main():
    output = Path(sys.argv[1]) if len(sys.argv) > 1 else DEFAULT_OUTPUT
    slope_u, slope_v = bake()
    pixels = encode(slope_u, slope_v)
    clipped, along, across = self_check(slope_u, slope_v, pixels)
    output.parent.mkdir(parents=True, exist_ok=True)
    Image.fromarray(pixels, "RGBA").save(output)
    print(f"[PASS] {output} {SIZE}x{SIZE}, 잘림 {clipped:.4%}, 바람 방향/수직 기울기 분산 {along:.3f}/{across:.3f}")


if __name__ == "__main__":
    main()
