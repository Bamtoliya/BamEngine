"""물 거품 무늬를 굽는다(WaterRenderingRebuildPlan 3.9절, R5).

출력 형식(waterSurface.hlsli의 WaterFoamMask와 같은 약속, 머티리얼 슬롯 1, 선형 RGBA8, 이음매 없이 반복):
  R = 거품 밀도 순위(0~1 균등 분포). 덮임 비율 c를 주면 R > 1 - c인 곳이 거품이라 c가 그대로 거품 면적이 된다.
  G, B = 예약(0), A = 1.
커스틱은 더 이상 굽지 않는다. 셰이더가 잔물결 기울기 맵의 곡률로 매 프레임 계산한다(계획 3.10절).

사용: python Tools/Scripts/generate_water_foam_caustics.py [출력 경로]
"""
import sys
from pathlib import Path

import numpy as np
from PIL import Image

SIZE = 512
SEED = 20261216
FOAM_CELLS = (20, 48)      # 거품 방울 크기(타일당 셀 수)

DEFAULT_OUTPUT = Path(__file__).resolve().parents[2] / "Engine/Resources/Texture/Water/WaterFoamCaustics.png"


def worley(size, cells, rng):
    """주기적 Worley 노이즈의 가장 가까운 두 점까지 거리(셀 단위) F1, F2."""
    points = rng.random((cells, cells, 2))
    coords = (np.arange(size) + 0.5) * cells / size
    gy, gx = np.meshgrid(coords, coords, indexing="ij")
    cy, cx = np.floor(gy).astype(np.int64), np.floor(gx).astype(np.int64)
    distances = []
    for oy in (-1, 0, 1):
        for ox in (-1, 0, 1):
            ny, nx = cy + oy, cx + ox
            point = points[ny % cells, nx % cells]
            distances.append(np.hypot(nx + point[..., 0] - gx, ny + point[..., 1] - gy))
    distances = np.sort(np.stack(distances), axis=0)
    return distances[0], distances[1]


def foam_density(size, rng):
    """덩어리(저주파 잡음) + 방울 사이 막(Worley F2 − F1이 작은 곳) + 방울 속 구멍을 섞고 순위로 바꿔 0~1 균등 분포로 만든다."""
    noise = np.fft.fft2(rng.standard_normal((size, size)))
    freq = np.fft.fftfreq(size) * size
    kv, ku = np.meshgrid(freq, freq, indexing="ij")
    k = np.hypot(ku, kv)
    patch = np.fft.ifft2(noise * np.where(k > 0.0, np.exp(-(k / 6.0) ** 2) * np.where(k > 0, k, 1.0) ** -0.5, 0.0)).real
    patch = (patch - patch.mean()) / patch.std()
    lace = np.zeros((size, size))
    holes = np.zeros((size, size))
    for weight, cells in zip((1.0, 0.6), FOAM_CELLS):
        f1, f2 = worley(size, cells, rng)
        lace += weight * (1.0 - np.clip((f2 - f1) / 0.15, 0.0, 1.0))
        holes += weight * np.clip((f1 - 0.1) / 0.35, 0.0, 1.0)
    density = 0.55 * patch + 0.3 * lace + 0.15 * holes
    ranks = np.empty(density.size)
    ranks[np.argsort(density, axis=None)] = np.arange(density.size)
    return (ranks / (density.size - 1)).reshape(size, size)


def bake(size=SIZE, seed=SEED):
    return foam_density(size, np.random.default_rng(seed))


def encode(foam):
    rgba = np.stack([foam, np.zeros_like(foam), np.zeros_like(foam), np.ones_like(foam)], axis=-1)
    return np.round(np.clip(rgba, 0.0, 1.0) * 255.0).astype(np.uint8)


def self_check(foam, pixels):
    assert abs(foam.mean() - 0.5) < 1e-3 and abs((foam > 0.9).mean() - 0.1) < 0.01, "거품 밀도는 0~1 균등 분포여야 한다(덮임 비율 = 면적)"
    assert np.all(pixels[..., 3] == 255), "A는 모두 1이어야 한다(밉 축소 시 알파 가중 방지)"
    # 반복 이음매: 가장자리 두 줄의 차이가 안쪽 이웃 줄 차이와 같은 크기여야 한다.
    seam = np.abs(foam[:, 0] - foam[:, -1]).mean()
    inner = np.abs(foam[:, 1] - foam[:, 0]).mean()
    assert seam < inner * 1.5, "거품 무늬가 가장자리에서 이어져야 한다"
    return (foam > 0.7).mean()


def main():
    output = Path(sys.argv[1]) if len(sys.argv) > 1 else DEFAULT_OUTPUT
    foam = bake()
    pixels = encode(foam)
    coverage = self_check(foam, pixels)
    output.parent.mkdir(parents=True, exist_ok=True)
    Image.fromarray(pixels, "RGBA").save(output)
    print(f"[PASS] {output} {SIZE}x{SIZE}, 덮임 0.3일 때 한 층 면적 {coverage:.3f}")


if __name__ == "__main__":
    main()
