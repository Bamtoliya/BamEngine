"""폭포 착수부 Whitewater(Splash 물보라 / Mist 물안개) 4x4 Sub-UV 애니메이션 플립북 텍스처를 굽는다 (Phase Q5).

출력 형식 (선형 RGBA8, 1024x1024 = 4x4 셀 × 256x256, 셀 경계 알파 0으로 블리딩 방지):
  WaterSplashFlipbook.png:
    R = 물보라/방울 밀도, G = 미세 물방울 하이라이트, B = 상단 반구 산란(0~1), A = 소프트 알파
  WaterMistFlipbook.png:
    R = 물안개 구름 밀도, G = 와류 에지 디테일, B = 상단 반구 음영(0~1), A = 소프트 알파

사용: python Tools/Scripts/generate_whitewater_flipbook.py
"""
from pathlib import Path
import numpy as np
from PIL import Image

CELL_SIZE = 256
GRID = 4
ATLAS_SIZE = CELL_SIZE * GRID
SEED_SPLASH = 20261218
SEED_MIST = 20261219

OUTPUT_DIR = Path(__file__).resolve().parents[2] / "Engine/Resources/Texture/Water"


def tileable_fbm(size, octaves, rng, base_freq=3.0):
    """FFT 기반 부드러운 주기적 다중 옥타브 FBM (0..1 정규화)."""
    freq = np.fft.fftfreq(size) * size
    kv, ku = np.meshgrid(freq, freq, indexing="ij")
    k = np.hypot(ku, kv)
    acc = np.zeros((size, size), dtype=np.float64)
    amp = 1.0
    for o in range(octaves):
        cutoff = base_freq * (2.0 ** o)
        noise = np.fft.fft2(rng.standard_normal((size, size)))
        spectrum = np.where(k > 0.0, np.exp(-0.5 * (k / cutoff) ** 2) * (k ** -0.35), 0.0)
        layer = np.fft.ifft2(noise * spectrum).real
        layer = (layer - layer.mean()) / (layer.std() + 1e-8)
        acc += layer * amp
        amp *= 0.52
    acc = (acc - acc.min()) / (acc.max() - acc.min() + 1e-8)
    return acc


def sample_bilinear(img, u, v):
    h, w = img.shape
    x = np.mod(u, 1.0) * w
    y = np.mod(v, 1.0) * h
    x0 = np.floor(x).astype(np.int64) % w
    y0 = np.floor(y).astype(np.int64) % h
    x1 = (x0 + 1) % w
    y1 = (y0 + 1) % h
    fx = x - np.floor(x)
    fy = y - np.floor(y)
    a = img[y0, x0]
    b = img[y0, x1]
    c = img[y1, x0]
    d = img[y1, x1]
    return (a * (1.0 - fx) + b * fx) * (1.0 - fy) + (c * (1.0 - fx) + d * fx) * fy


def generate_splash_flipbook():
    rng = np.random.default_rng(SEED_SPLASH)
    noise_a = tileable_fbm(CELL_SIZE, 4, rng, base_freq=4.0)
    noise_b = tileable_fbm(CELL_SIZE, 5, rng, base_freq=9.0)
    warp_x = tileable_fbm(CELL_SIZE, 3, rng, base_freq=3.0) - 0.5
    warp_y = tileable_fbm(CELL_SIZE, 3, rng, base_freq=3.0) - 0.5

    # 개별 미세 물방울 궤적 시드 (방사형으로 폭발하며 퍼져 나가는 방울 군집)
    num_droplets = 42
    drop_angle = rng.uniform(0.0, 2.0 * np.pi, num_droplets)
    drop_speed = rng.uniform(0.32, 0.88, num_droplets)
    drop_rad0 = rng.uniform(0.025, 0.068, num_droplets)
    drop_delay = rng.uniform(0.0, 0.18, num_droplets)

    coords = np.linspace(-1.0, 1.0, CELL_SIZE, endpoint=False) + (1.0 / CELL_SIZE)
    gy, gx = np.meshgrid(coords, coords, indexing="ij")
    u0 = gx * 0.5 + 0.5
    v0 = gy * 0.5 + 0.5

    atlas = np.zeros((ATLAS_SIZE, ATLAS_SIZE, 4), dtype=np.uint8)
    total_frames = GRID * GRID

    for frame in range(total_frames):
        t = frame / float(total_frames - 1)  # 0..1
        # 중심에서 바깥으로 팽창하는 좌표
        expand = 0.28 + 0.68 * (t ** 0.72)
        wx = sample_bilinear(warp_x, u0 + t * 0.18, v0 - t * 0.14)
        wy = sample_bilinear(warp_y, u0 - t * 0.12, v0 + t * 0.21)
        px = gx / max(expand, 0.2) + wx * (0.45 + 0.45 * t)
        py = gy / max(expand, 0.2) + wy * (0.45 + 0.45 * t)
        r = np.hypot(px, py)

        n_macro = sample_bilinear(noise_a, u0 * 1.1 + wx * 0.25, v0 * 1.1 - t * 0.35 + wy * 0.25)
        n_fine = sample_bilinear(noise_b, u0 * 2.2 - t * 0.25, v0 * 2.2 - t * 0.55)

        # 초기(t=0.1~0.4)는 뭉친 물보라 코어 → 후기(t=0.5~1.0)는 구멍이 커지며 날카로운 방울 군집으로 분열
        core_mask = np.clip(1.0 - r, 0.0, 1.0) ** 1.45
        breakup_thresh = 0.28 + 0.42 * t
        shred = np.clip((n_macro * 0.58 + n_fine * 0.42 - breakup_thresh) / 0.34, 0.0, 1.0)
        sheet = core_mask * shred

        # 방사형으로 튀어 나가는 미세 물방울 추가
        droplets = np.zeros((CELL_SIZE, CELL_SIZE), dtype=np.float64)
        for i in range(num_droplets):
            lt = max(t - drop_delay[i], 0.0)
            cx = np.cos(drop_angle[i]) * drop_speed[i] * (lt ** 0.78)
            cy = np.sin(drop_angle[i]) * drop_speed[i] * (lt ** 0.78) + 0.18 * lt * lt
            rad = drop_rad0[i] * (1.0 - 0.45 * t)
            d = np.hypot(gx - cx, gy - cy)
            droplets = np.maximum(droplets, np.clip(1.0 - d / max(rad, 1e-3), 0.0, 1.0) ** 2.0)

        # 셀 가장자리 블리딩 방지 소프트 클립
        cell_edge = np.clip(1.0 - np.clip((np.hypot(gx, gy) - 0.76) / 0.20, 0.0, 1.0), 0.0, 1.0)
        life_env = np.clip(t / 0.12, 0.0, 1.0) * np.clip((1.0 - t) / 0.32, 0.0, 1.0)

        density = np.clip(np.maximum(sheet, droplets * 0.92), 0.0, 1.0) * cell_edge
        alpha = np.clip(density * (0.55 + 0.45 * life_env), 0.0, 1.0)
        highlight = np.clip(droplets * 0.85 + (n_fine ** 2.2) * sheet, 0.0, 1.0) * cell_edge
        # 상단 반구 산란 높이(Y 위쪽이 밝고 아래쪽이 어두움, + 밀도 두께)
        top_lit = np.clip(0.55 - gy * 0.38 + density * 0.28, 0.0, 1.0)

        row, col = divmod(frame, GRID)
        y0, x0 = row * CELL_SIZE, col * CELL_SIZE
        atlas[y0:y0 + CELL_SIZE, x0:x0 + CELL_SIZE, 0] = np.round(density * 255.0).astype(np.uint8)
        atlas[y0:y0 + CELL_SIZE, x0:x0 + CELL_SIZE, 1] = np.round(highlight * 255.0).astype(np.uint8)
        atlas[y0:y0 + CELL_SIZE, x0:x0 + CELL_SIZE, 2] = np.round(top_lit * 255.0).astype(np.uint8)
        atlas[y0:y0 + CELL_SIZE, x0:x0 + CELL_SIZE, 3] = np.round(alpha * 255.0).astype(np.uint8)

    return atlas


def generate_mist_flipbook():
    rng = np.random.default_rng(SEED_MIST)
    cloud_a = tileable_fbm(CELL_SIZE, 4, rng, base_freq=3.0)
    cloud_b = tileable_fbm(CELL_SIZE, 5, rng, base_freq=6.0)
    curl_x = tileable_fbm(CELL_SIZE, 3, rng, base_freq=2.5) - 0.5
    curl_y = tileable_fbm(CELL_SIZE, 3, rng, base_freq=2.5) - 0.5

    coords = np.linspace(-1.0, 1.0, CELL_SIZE, endpoint=False) + (1.0 / CELL_SIZE)
    gy, gx = np.meshgrid(coords, coords, indexing="ij")
    u0 = gx * 0.5 + 0.5
    v0 = gy * 0.5 + 0.5

    atlas = np.zeros((ATLAS_SIZE, ATLAS_SIZE, 4), dtype=np.uint8)
    total_frames = GRID * GRID

    for frame in range(total_frames):
        t = frame / float(total_frames - 1)
        expand = 0.48 + 0.48 * (t ** 0.8)
        wx = sample_bilinear(curl_x, u0 + t * 0.14, v0 + t * 0.18)
        wy = sample_bilinear(curl_y, u0 - t * 0.16, v0 + t * 0.12)

        px = gx / expand + wx * (0.42 + 0.35 * t)
        py = gy / expand + wy * (0.42 + 0.35 * t)
        r2 = px * px + py * py

        n0 = sample_bilinear(cloud_a, u0 * 1.05 + wx * 0.25, v0 * 1.05 + t * 0.24 + wy * 0.25)
        n1 = sample_bilinear(cloud_b, u0 * 1.9 - t * 0.18, v0 * 1.9 + t * 0.32)

        soft_billow = np.exp(-r2 * 2.4)
        wisp = np.clip((n0 * 0.62 + n1 * 0.38 - (0.20 + 0.26 * t)) / 0.55, 0.0, 1.0)
        cell_edge = np.clip(1.0 - np.clip((np.hypot(gx, gy) - 0.72) / 0.24, 0.0, 1.0), 0.0, 1.0)
        life_env = np.clip(t / 0.18, 0.0, 1.0) * np.clip((1.0 - t) / 0.42, 0.0, 1.0)

        density = np.clip(soft_billow * (0.38 + 0.85 * wisp), 0.0, 1.0) * cell_edge
        alpha = np.clip(density * (0.35 + 0.65 * life_env), 0.0, 1.0)
        edge_detail = np.clip(n1 * soft_billow, 0.0, 1.0) * cell_edge
        top_lit = np.clip(0.58 - gy * 0.34 + n0 * 0.22, 0.0, 1.0)

        row, col = divmod(frame, GRID)
        y0, x0 = row * CELL_SIZE, col * CELL_SIZE
        atlas[y0:y0 + CELL_SIZE, x0:x0 + CELL_SIZE, 0] = np.round(density * 255.0).astype(np.uint8)
        atlas[y0:y0 + CELL_SIZE, x0:x0 + CELL_SIZE, 1] = np.round(edge_detail * 255.0).astype(np.uint8)
        atlas[y0:y0 + CELL_SIZE, x0:x0 + CELL_SIZE, 2] = np.round(top_lit * 255.0).astype(np.uint8)
        atlas[y0:y0 + CELL_SIZE, x0:x0 + CELL_SIZE, 3] = np.round(alpha * 255.0).astype(np.uint8)

    return atlas


def main():
    OUTPUT_DIR.mkdir(parents=True, exist_ok=True)
    splash_path = OUTPUT_DIR / "WaterSplashFlipbook.png"
    mist_path = OUTPUT_DIR / "WaterMistFlipbook.png"

    Image.fromarray(generate_splash_flipbook(), mode="RGBA").save(splash_path)
    Image.fromarray(generate_mist_flipbook(), mode="RGBA").save(mist_path)
    print(f"Generated {splash_path} ({ATLAS_SIZE}x{ATLAS_SIZE}, 4x4 Sub-UV)")
    print(f"Generated {mist_path} ({ATLAS_SIZE}x{ATLAS_SIZE}, 4x4 Sub-UV)")


if __name__ == "__main__":
    main()
