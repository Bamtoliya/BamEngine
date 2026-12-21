"""통합 물 파이프라인 다채널 유기적 거품 텍스처를 굽는다(UnifiedWaterLiquidPipelinePlan U1-4).

출력 형식(waterSurface.hlsli·postProcessAtmospherePS.hlsl과 동일한 약속, 머티리얼 슬롯 1, 선형 RGBA8, 512x512 이음매 없는 주기 타일):
  R = 도메인 워프된 유기적 매크로 기포 군집·레이스 밀도 순위(0~1 균등 분포, 직선 보로노이 그물망 제거).
      덮임 비율 c를 주면 R > 1 - c인 면적이 정확히 c가 되어 기존 덮임 공식을 보존한다.
  G = 외곽 분산용 미세 포말·기포 알갱이(Micro Froth & Flecks, 0~1).
  B = 3D 거품 쿠션 높이장(0~1, 부드러운 기포 돔 높이 — 화면 공간 미분 깜빡임 없는 마이크로 노멀·틈새 AO용).
  A = 1 (255 고정, 밉 축소 시 알파 가중 손실 방지 및 텍스처 바인딩 유효 플래그).

사용: python Tools/Scripts/generate_water_foam_caustics.py [출력 경로]
"""
import sys
from pathlib import Path

import numpy as np
from PIL import Image

SIZE = 512
SEED = 20261221

DEFAULT_OUTPUT = Path(__file__).resolve().parents[2] / "Engine/Resources/Texture/Water/WaterFoamCaustics.png"


def periodic_spectral_field(size: int, rng: np.random.Generator, low_k: float, high_k: float, power: float = -1.2) -> np.ndarray:
    """주기 경계가 완벽히 이어지는 대역 제한 스펙트럼 노이즈(평균 0, 표준편차 1)."""
    white = np.fft.fft2(rng.standard_normal((size, size)))
    freq = np.fft.fftfreq(size) * size
    kv, ku = np.meshgrid(freq, freq, indexing="ij")
    k = np.hypot(ku, kv)
    envelope = np.where(
        k > 0.0,
        np.exp(-((k / high_k) ** 2)) * (1.0 - np.exp(-((k / max(low_k, 0.5)) ** 2))) * (np.maximum(k, 1.0) ** power),
        0.0,
    )
    field = np.fft.ifft2(white * envelope).real
    std = float(field.std())
    return (field - float(field.mean())) / (std if std > 1e-8 else 1.0)


def periodic_gaussian_blur(field: np.ndarray, sigma_texels: float) -> np.ndarray:
    """FFT 가우시안 저역통과 필터(주기 이음매 100% 보존)."""
    size = field.shape[0]
    freq = np.fft.fftfreq(size)
    kv, ku = np.meshgrid(freq, freq, indexing="ij")
    k2 = ku * ku + kv * kv
    kernel = np.exp(-2.0 * (np.pi ** 2) * (sigma_texels ** 2) * k2)
    return np.fft.ifft2(np.fft.fft2(field) * kernel).real


def periodic_curl_warp(size: int, rng: np.random.Generator, amp_cells_a: float, amp_cells_b: float) -> tuple[np.ndarray, np.ndarray]:
    """발산 없는(Divergence-free) 2단 컬 노이즈 변위장(와류 형태로 직선 격자와 보로노이 능선을 휘게 함)."""
    psi_macro = periodic_spectral_field(size, rng, low_k=1.5, high_k=7.5, power=-1.4)
    psi_mid = periodic_spectral_field(size, rng, low_k=5.0, high_k=18.0, power=-1.1)

    freq = np.fft.fftfreq(size) * size * (2.0 * np.pi / size)
    kv, ku = np.meshgrid(freq, freq, indexing="ij")

    def curl_from_psi(psi: np.ndarray) -> tuple[np.ndarray, np.ndarray]:
        hat = np.fft.fft2(psi)
        dpsi_dy = np.fft.ifft2(1j * kv * hat).real
        dpsi_dx = np.fft.ifft2(1j * ku * hat).real
        rms = float(np.sqrt(np.mean(dpsi_dx ** 2 + dpsi_dy ** 2))) + 1e-8
        return dpsi_dy / rms, -dpsi_dx / rms

    wx0, wy0 = curl_from_psi(psi_macro)
    wx1, wy1 = curl_from_psi(psi_mid)
    return wx0 * amp_cells_a + wx1 * amp_cells_b, wy0 * amp_cells_a + wy1 * amp_cells_b


def worley_warped(size: int, cells: int, rng: np.random.Generator, warp_uv_x: np.ndarray, warp_uv_y: np.ndarray) -> tuple[np.ndarray, np.ndarray]:
    """도메인 워프가 적용된 주기적 Worley 거리 F1, F2 (단위: 셀)."""
    points = rng.random((cells, cells, 2))
    base = (np.arange(size, dtype=np.float64) + 0.5) / size
    uy, ux = np.meshgrid(base, base, indexing="ij")
    gx = ((ux + warp_uv_x) % 1.0) * cells
    gy = ((uy + warp_uv_y) % 1.0) * cells
    cx = np.floor(gx).astype(np.int64)
    cy = np.floor(gy).astype(np.int64)

    d1 = np.full((size, size), 1e9, dtype=np.float64)
    d2 = np.full((size, size), 1e9, dtype=np.float64)
    for oy in (-1, 0, 1):
        for ox in (-1, 0, 1):
            ny = (cy + oy) % cells
            nx = (cx + ox) % cells
            pt = points[ny, nx]
            dx = (cx + ox + pt[..., 0]) - gx
            dy = (cy + oy + pt[..., 1]) - gy
            dist = np.hypot(dx, dy)
            swap1 = dist < d1
            d2 = np.where(swap1, d1, np.minimum(d2, dist))
            d1 = np.where(swap1, dist, d1)
    return d1, d2


def rank_uniform(field: np.ndarray) -> np.ndarray:
    """임의 분포를 [0, 1] 균등 순위 분포로 정규화한다."""
    ranks = np.empty(field.size, dtype=np.float64)
    ranks[np.argsort(field, axis=None)] = np.arange(field.size, dtype=np.float64)
    return (ranks / (field.size - 1)).reshape(field.shape)


def normalize_01(field: np.ndarray, lo_pct: float = 1.0, hi_pct: float = 99.5) -> np.ndarray:
    lo = float(np.percentile(field, lo_pct))
    hi = float(np.percentile(field, hi_pct))
    return np.clip((field - lo) / max(hi - lo, 1e-6), 0.0, 1.0)


def smoothstep(edge0: float, edge1: float, x: np.ndarray) -> np.ndarray:
    t = np.clip((x - edge0) / max(edge1 - edge0, 1e-6), 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


def bake(size: int = SIZE, seed: int = SEED) -> tuple[np.ndarray, np.ndarray, np.ndarray]:
    rng = np.random.default_rng(seed)

    # 1. 직선 보로노이 다각형을 원천 해체하는 주기적 2단 와류(Curl) 워프
    wx, wy = periodic_curl_warp(size, rng, amp_cells_a=0.055, amp_cells_b=0.022)

    # 2. 매크로/중간 스케일 유기적 덩어리(크림 패치 + 와류 리본)
    macro_clump = periodic_spectral_field(size, rng, low_k=2.0, high_k=9.0, power=-1.15)
    mid_swirl = periodic_spectral_field(size, rng, low_k=7.0, high_k=22.0, power=-0.95)
    fine_grain = periodic_spectral_field(size, rng, low_k=18.0, high_k=56.0, power=-0.75)

    # 좌표 워프를 스펙트럼 필드에도 반영해 등방성 구름이 아니라 물결 따라 찢어지는 거품 결 형성
    grid = np.arange(size, dtype=np.float64)
    gy, gx = np.meshgrid(grid, grid, indexing="ij")
    iy = np.rint(gy + wy * size * 0.85).astype(np.int64) % size
    ix = np.rint(gx + wx * size * 0.85).astype(np.int64) % size
    warped_clump = 0.62 * macro_clump[iy, ix] + 0.38 * mid_swirl[iy, ix]

    # 3. 둥근 기포 돔(Round Bubble Domes) & 끊어진 세포막:
    #    직선 그물망이 되는 (F2 - F1) 좁은 능선 대신, 둥근 기포 알갱이(1 - F1)와
    #    서로 다른 두 스케일 세포막의 곱(교차점만 둥글게 남김)으로 자연 기포 군집을 만든다.
    f1_a, f2_a = worley_warped(size, 18, rng, wx, wy)
    f1_b, f2_b = worley_warped(size, 34, rng, -wy * 0.8, wx * 0.8)
    f1_c, f2_c = worley_warped(size, 64, rng, wx * 0.5, wy * 0.5)

    bubble_domes_a = 1.0 - smoothstep(0.06, 0.58, f1_a)
    bubble_domes_b = 1.0 - smoothstep(0.05, 0.54, f1_b)
    bubble_domes_c = 1.0 - smoothstep(0.04, 0.48, f1_c)

    # 두 층의 넓은 막을 곱해 직선 선분을 끊고 기포 사이 접합 포켓만 부드럽게 남김
    soft_web_a = 1.0 - smoothstep(0.0, 0.34, f2_a - f1_a)
    soft_web_b = 1.0 - smoothstep(0.0, 0.32, f2_b - f1_b)
    broken_junctions = np.sqrt(np.maximum(soft_web_a * soft_web_b, 0.0))

    # 큰 거품 구멍(물빛이 비치는 타원형 숨구멍)
    breath_holes = smoothstep(0.18, 0.68, f1_a) * (1.0 - bubble_domes_b * 0.45)

    raw_macro = (
        0.46 * warped_clump
        + 0.24 * (0.55 * bubble_domes_b + 0.45 * bubble_domes_c)
        + 0.16 * broken_junctions
        - 0.18 * breath_holes
        + 0.10 * fine_grain
    )
    r_macro_rank = rank_uniform(raw_macro)

    # 4. G 채널: 외곽 분산용 미세 포말·기포 알갱이(Micro Froth & Flecks)
    f1_m1, _ = worley_warped(size, 84, rng, wx * 0.35, -wy * 0.35)
    f1_m2, _ = worley_warped(size, 136, rng, -wx * 0.25, wy * 0.25)
    flecks_1 = 1.0 - smoothstep(0.04, 0.38, f1_m1)
    flecks_2 = 1.0 - smoothstep(0.03, 0.34, f1_m2)
    micro_mod = smoothstep(-0.35, 0.85, 0.55 * mid_swirl[iy, ix] + 0.45 * fine_grain)
    raw_micro = (0.52 * flecks_1 + 0.48 * flecks_2) * (0.35 + 0.65 * micro_mod) + 0.18 * normalize_01(fine_grain)
    g_micro_froth = rank_uniform(raw_micro)

    # 5. B 채널: 부드러운 3D 거품 쿠션 높이장(마이크로 노멀 및 기포 틈새 AO용)
    pillow_base = periodic_gaussian_blur(r_macro_rank, sigma_texels=2.4)
    dome_relief = 0.45 * bubble_domes_a + 0.35 * bubble_domes_b + 0.20 * flecks_1
    dome_smooth = periodic_gaussian_blur(dome_relief, sigma_texels=1.15)
    b_height = normalize_01(0.62 * pillow_base + 0.38 * dome_smooth, lo_pct=0.5, hi_pct=99.5)

    return r_macro_rank, g_micro_froth, b_height


def encode(r_macro: np.ndarray, g_micro: np.ndarray, b_height: np.ndarray) -> np.ndarray:
    rgba = np.stack([r_macro, g_micro, b_height, np.ones_like(r_macro)], axis=-1)
    return np.round(np.clip(rgba, 0.0, 1.0) * 255.0).astype(np.uint8)


def self_check(r_macro: np.ndarray, g_micro: np.ndarray, b_height: np.ndarray, pixels: np.ndarray) -> float:
    assert abs(r_macro.mean() - 0.5) < 1e-3 and abs((r_macro > 0.9).mean() - 0.1) < 0.01, (
        "R 거품 밀도는 0~1 균등 분포여야 한다(덮임 비율 = 면적)"
    )
    assert g_micro.std() > 0.20 and b_height.std() > 0.15, "G 미세 포말과 B 3D 높이 채널이 유효한 대비를 가져야 한다"
    assert np.all(pixels[..., 3] == 255), "A는 모두 1이어야 한다(밉 축소 시 알파 가중 방지)"

    for name, ch in (("R", r_macro), ("G", g_micro), ("B", b_height)):
        seam_x = float(np.abs(ch[:, 0] - ch[:, -1]).mean())
        inner_x = float(np.abs(ch[:, 1] - ch[:, 0]).mean())
        seam_y = float(np.abs(ch[0, :] - ch[-1, :]).mean())
        inner_y = float(np.abs(ch[1, :] - ch[0, :]).mean())
        assert seam_x < inner_x * 1.5 and seam_y < inner_y * 1.5, f"{name} 채널이 타일 경계에서 이음매 없이 이어져야 한다"
    return float((r_macro > 0.7).mean())


def main() -> None:
    output = Path(sys.argv[1]) if len(sys.argv) > 1 else DEFAULT_OUTPUT
    r_macro, g_micro, b_height = bake()
    pixels = encode(r_macro, g_micro, b_height)
    coverage = self_check(r_macro, g_micro, b_height, pixels)
    output.parent.mkdir(parents=True, exist_ok=True)
    Image.fromarray(pixels, "RGBA").save(output)
    print(
        f"[PASS] {output} {SIZE}x{SIZE} RGBA8 (R=MacroLace {coverage:.3f}, "
        f"G=MicroFroth mean={g_micro.mean():.3f}, B=FoamHeight std={b_height.std():.3f})"
    )


if __name__ == "__main__":
    main()
