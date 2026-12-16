"""잔디 시험 씬 GrassHill(Assets/Samples/Baseline)을 만든다. 설계: Docs/Plans/World/LandscapeFoliageRestructurePlan.md 8절 C0

  python Tools/Scripts/generate_grass_hill.py

- 2×2 타일(256m) 위에 동산 두 개를 높이맵으로 만들고 전부 레이어 0(잔디)으로 칠한다.
- 랜드스케이프 설정·레이어는 로컬 BaselineLab/BL_Terrain.bamscene.json의 랜드스케이프를 복사한다(사용자가 편집한 레이어 유지).
- 식생: 카드 잔디(BentCluster, EnvironmentLab MeadowGrassDetail 재질) 밀도 4.0, 크기 2.0(사용자 조정값, C2 이후).
- C3: 레이어 0을 Quixel 잔디 지형 레이어로 바꿔 컬링·솎기로 비는 원거리를 같은 색 지형으로 잇는다.
- 바람(WindComponent, 세기 0.3)과 샷 카메라 3개(근거리·중거리·원거리). 잔디 그림자 거리 25m(C1a).
- 다시 실행하면 같은 파일을 덮어쓴다.
- 모델 잔디 비용 측정(FoliageRenderingStrategyPlan.md 7절): --model near|far 로 같은 지형·샷에 모델 잔디 + 카드 교체 씬
  GrassHillModelNear / GrassHillModelFar 를 만든다. near는 모델 33m·카드 25m부터, far는 모델 80m(LOD1·솎기)·카드 70m부터.
"""
import argparse
import json
import math
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import generate_baseline_lab as bl  # noqa: E402  Scene·xform·환경 도우미 재사용
from generate_shader_graph_lab import ROOT, load_json, handle  # noqa: E402

OUT = ROOT / "Assets" / "Samples" / "Baseline"
OUT_URI = "Project://Samples/Baseline"
TEMPLATE = ROOT / "Assets" / "Samples" / "BaselineLab" / "BL_Terrain.bamscene.json"
GRASS_MATERIAL = "Project://Samples/EnvironmentLab/GrassDetail/MeadowGrassDetail.bammat.json"
BLADE_MATERIAL = "Project://Samples/Baseline/GrassBladeOpaque.bammat.json"
TREE_MODEL = "Project://Model/SampleTree/SampleTree.bammodel"
# 평균 알베도 (0.170, 0.247, 0.036)가 카드 MeadowGrassAlbedo의 불투명 픽셀 평균 (0.168, 0.255, 0.063)과 맞는다.
GRASS_LAYER = "Project://Samples/LandScapeLab/Layers/Grass.bamterrainlayer.json"
NAME = "GrassHill"
MODEL = "Project://Model/grass_medium_01_4k/grass_medium_01_4k.bammodel"
MODEL_VARIANTS = [f"grass_medium_01_{size}_{v}_LOD0" for size in ("mid", "large", "tall") for v in "abc"]
# 모델 컬링 = 카드 StartDistance + FadeDistance. 카드 FadeDistance는 페이드인 폭과 최종 페이드 폭을 같이 정한다.
MODEL_CONFIGS = {
    "near": {"model": {"CullDistance": 33.0, "FadeDistance": 8.0, "Lod1Distance": 15.0, "DensityFalloffDistance": 0.0},
             "card": {"StartDistance": 25.0, "FadeDistance": 8.0}},
    "far": {"model": {"CullDistance": 80.0, "FadeDistance": 10.0, "Lod1Distance": 20.0, "DensityFalloffDistance": 20.0},
            "card": {"StartDistance": 70.0, "FadeDistance": 10.0}},
}
TILE, RES, MAX_HEIGHT = 128.0, 128, 30.0


def height_m(x, z):
    """월드 XZ의 높이(m). 타일 경계에서 같은 함수를 쓰므로 이음새가 없다."""
    def dome(cx, cz, h, sigma):
        return h * math.exp(-((x - cx) ** 2 + (z - cz) ** 2) / (2.0 * sigma * sigma))
    return 2.0 + dome(20, 40, 18, 34) + dome(115, 125, 14, 28) + 1.2 * math.sin(x * 0.05) * math.cos(z * 0.04)


def write_terrain(path, tx, tz):
    """TerrainDataFile v2: 헤더 24B, R16 높이, 스플랫 0~3, 4~7, 속성. 샘플은 (Resolution+1)² 행 우선(z가 행)."""
    axis = RES + 1
    heights, splat = [], bytearray()
    for iz in range(axis):
        for ix in range(axis):
            x = tx * TILE + (ix / RES - 0.5) * TILE
            z = tz * TILE + (iz / RES - 0.5) * TILE
            heights.append(round(min(max(height_m(x, z) / MAX_HEIGHT, 0.0), 1.0) * 65535))
            splat += bytes((255, 0, 0, 0))
    count = axis * axis
    data = b"BAMTERR\0" + struct.pack("<4I", 2, RES, 1, 8) + struct.pack(f"<{count}H", *heights)
    data += bytes(splat) + bytes(count * 4) + bytes(count)
    assert len(data) == 24 + count * 11
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)


def grass_rule(template):
    rule = json.loads(json.dumps(template))
    rule.update({"Enabled": True, "UseFoliageType": False, "ModelHandle": {"Null": True}, "ModelVariants": [],
                 "MeshHandle": {"Null": True}, "MaterialHandle": handle(GRASS_MATERIAL), "CardPreset": 3,
                 "Lod1MeshHandle": {"Null": True}, "BillboardMaterialHandle": {"Null": True}, "TargetTerrainLayer": 0,
                 "MinLayerWeight": 0.2, "ScaleDensityByLayerWeight": False, "Density": 4.0, "MinHeight": 0.0, "MaxHeight": 1.0,
                 "MinSlopeDeg": 0.0, "MaxSlopeDeg": 45.0, "MinScale": 2.0, "MaxScale": 2.0, "AlignToNormal": True,
                 # C2: 30m 밖은 거리에 반비례해 솎고 남은 카드를 키운다. Far 카메라에서 먼 모서리까지 368m라 컬링을 400m로 둔다.
                 "CullDistance": 400.0, "FadeDistance": 30.0, "DensityFalloffDistance": 30.0, "Seed": 1001, "EnableTreeWind": False,
                 # C1a: 그림자 패스는 인스턴스마다 CPU 명령을 만든다(C0 Near 11,446개). 그림자를 25m 안으로 제한한다.
                 "CastShadows": True, "ShadowDistance": 25.0})
    return rule


def model_rule(card, config):
    """GrassModelLab의 덤불 모델 레이어(사용자 조정값: 밀도 4, 크기 5)를 측정 구성의 거리로 만든다."""
    rule = json.loads(json.dumps(card))
    rule.update({"CardPreset": 0, "MaterialHandle": {"Null": True}, "ModelHandle": handle(MODEL),
                 "ModelVariants": [{"BillboardMaterialHandle": {"Null": True}, "ModelRoot": name, "UseAuthoredLod2": False}
                                   for name in MODEL_VARIANTS],
                 "Density": 4.0, "MinScale": 5.0, "MaxScale": 5.0, "LodCrossFadeDistance": 4.0, "ShadowDistance": 20.0,
                 "Seed": 2001, "UseGrassShading": True, "StartDistance": 0.0})
    rule.update(config)
    return rule


def blade_rule(card):
    """Opaque 절차적 잔디 가닥(BladeClump, CardPreset=4) 레이어."""
    rule = json.loads(json.dumps(card))
    rule.update({"CardPreset": 4, "MaterialHandle": handle(BLADE_MATERIAL), "MinScale": 1.2, "MaxScale": 1.8,
                 "Density": 4.0, "CullDistance": 400.0, "FadeDistance": 30.0, "DensityFalloffDistance": 30.0,
                 "CastShadows": True, "ShadowDistance": 25.0, "Seed": 3001})
    return rule


def tree_rule(card):
    """SampleTree 나무 식생 레이어(Phase 4-A 3단계 나무 바람 + 구면 수관 법선 + 그림자 GPU 인스턴싱)."""
    rule = json.loads(json.dumps(card))
    rule.update({"CardPreset": 0, "MaterialHandle": {"Null": True}, "ModelHandle": handle(TREE_MODEL),
                 "ModelVariants": [], "Density": 0.002, "MinScale": 0.85, "MaxScale": 1.35, "AlignToNormal": False,
                 "MaxSlopeDeg": 32.0, "Lod1Distance": 35.0, "BillboardDistance": 180.0, "LodCrossFadeDistance": 8.0,
                 "CullDistance": 350.0, "FadeDistance": 25.0, "DensityFalloffDistance": 0.0,
                 "EnableTreeWind": True, "UseSphericalCanopyNormals": True, "UseGrassShading": False,
                 "CastShadows": True, "ShadowDistance": 80.0, "Seed": 4001})
    return rule


def build(model=None, blade=False, forest=False):
    template_path = TEMPLATE
    if not template_path.exists():
        sys.exit(f"템플릿 씬이 없다: {template_path}")
    entities = load_json(template_path)["Scene"]["Entities"]
    has_landscape = any(c["Type"] == "Engine::LandscapeComponent" for e in entities for c in e["Components"])
    if not has_landscape and (OUT / "GrassHill.bamscene.json").exists():
        entities = load_json(OUT / "GrassHill.bamscene.json")["Scene"]["Entities"]
    comp = lambda t: next(c["Data"] for e in entities for c in e["Components"] if c["Type"] == t)
    landscape = json.loads(json.dumps(comp("Engine::LandscapeComponent")))
    tile_template = comp("Engine::TerrainComponent")
    card = grass_rule(landscape["FoliageLayers"][0])
    name = NAME
    if forest:
        name = f"{NAME}Forest"
        landscape["FoliageLayers"] = [blade_rule(card), tree_rule(card)]
    elif blade:
        name = f"{NAME}Blade"
        landscape["FoliageLayers"] = [blade_rule(card)]
    elif model:
        config = MODEL_CONFIGS[model]
        name = f"{NAME}Model{model.capitalize()}"
        landscape["FoliageLayers"] = [model_rule(card, config["model"]), {**card, **config["card"]}]
    else:
        landscape["FoliageLayers"] = [card]
    landscape["Layers"][0] = {"Layer": handle(GRASS_LAYER)}

    bl.LAB = OUT  # Scene.save는 생성기 모듈의 LAB에 쓴다
    s = bl.Scene(name)
    s.environment()
    s.add("Wind", [{"Type": "Engine::WindComponent", "Data": {
        "IsEnabled": True, "Direction": [1.0, 0.35], "Speed": 5.0, "Strength": 0.45 if forest else 0.3,
        "GustFrequency": 0.35, "GustStrength": 0.5 if forest else 0.35, "Turbulence": 0.45 if forest else 0.35}},
        bl.xform((0, 0, 0))])
    group = s.add("Terrain Tiles", [bl.xform((0, 0, 0))])
    land = s.add("Landscape", [{"Type": "Engine::LandscapeComponent", "Data": landscape}, bl.xform((0, 0, 0))], group)
    for tx in range(2):
        for tz in range(2):
            data_path = f"{name}_{tx}_{tz}.bamterrain"
            write_terrain(OUT / data_path, tx, tz)
            tile = json.loads(json.dumps(tile_template))
            tile.update({"DataPath": f"{OUT_URI}/{data_path}", "TileX": tx, "TileZ": tz, "FoliageLayers": landscape["FoliageLayers"],
                         "Layers": landscape["Layers"], "RecoveryDataPath": ""})
            s.add(f"Tile {tx},{tz}", [{"Type": "Engine::TerrainComponent", "Data": tile},
                                       bl.xform((tx * TILE, 0, tz * TILE))], land)
    extra_refs = ({MODEL} if model else set()) | ({TREE_MODEL} if forest else set())
    s.refs.update({BLADE_MATERIAL if (blade or forest) else GRASS_MATERIAL, "Engine://Material/TerrainMaterial.bammat.json"} | extra_refs)
    if blade or forest:
        interactor_pos = (-6.0, round(height_m(-6.0, -56.0) + 0.5, 2), -56.0)
        s.add("GrassInteractor", [{"Type": "Engine::FoliageInteractorComponent", "Data": {"Enabled": True, "Radius": 2.5}},
                                  bl.xform(interactor_pos)])
    s.refs.update(layer["Layer"]["AssetKey"] for layer in landscape["Layers"] if not layer["Layer"].get("Null"))
    eye = lambda x, z, up: (x, round(height_m(x, z) + up, 2), z)
    s.shot_cameras([
        ("GH-Near", eye(-10, -62, 1.6), 4, 20, "D1 근거리: 잔디 사이 눈높이(상한 띠 z -64~-32 안쪽)"),
        ("GH-Mid", eye(-55, 95, 6.0), 8, 120, "D1 중거리: 페이드·밀도 전환"),
        ("GH-Far", (64, 48, -150), 14, 0, "D1 원거리: 두 동산 전경, 상한 빈 띠 확인"),
    ])
    print(f"Wrote {name}: {s.save()} entities, {len(s.shots)} shots -> {OUT}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--model", choices=sorted(MODEL_CONFIGS), help="모델 잔디 + 카드 교체 측정 씬을 만든다")
    parser.add_argument("--blade", action="store_true", help="Opaque 절차적 잔디 가닥(BladeClump) 시험 씬 GrassHillBlade를 만든다")
    parser.add_argument("--forest", action="store_true", help="Opaque 잔디 + SampleTree 숲 시험 씬 GrassHillForest를 만든다")
    args = parser.parse_args()
    build(args.model, blade=args.blade, forest=args.forest)
