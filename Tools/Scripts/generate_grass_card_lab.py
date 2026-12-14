"""잔디 카드 품질 시험 씬 GrassCardLab(Assets/Samples/GrassCardLab)을 만든다.

  python Tools/Scripts/generate_grass_card_lab.py

- 32m 평평한 타일 1개(1m 격자)를 전부 레이어 0(잔디)으로 칠한다. 원거리·LOD 없이 근거리 카드 품질만 본다.
- 식생: 카드 잔디(BentCluster). 재질은 GRASS_MATERIAL을 바꿔 사용자가 구한 카드로 교체한다.
- 바람(세기 0.3)과 샷 카메라 4개(접사·눈높이·낮은 시선·전경). 지면 평판은 꺼 둔다(타일 밖은 하늘).
- 다시 실행하면 같은 파일을 덮어쓴다. 사용자가 Editor에서 바꾼 값도 덮어쓰므로 필요한 값은 여기에 옮긴다.
"""
import json
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import generate_baseline_lab as bl  # noqa: E402  Scene·xform·환경 도우미 재사용
from generate_shader_graph_lab import ROOT, load_json, handle  # noqa: E402

OUT = ROOT / "Assets" / "Samples" / "GrassCardLab"
OUT_URI = "Project://Samples/GrassCardLab"
TEMPLATE = ROOT / "Assets" / "Samples" / "BaselineLab" / "BL_Terrain.bamscene.json"
# 사용자 카드로 바꿀 자리. 지금은 GrassHill과 같은 기준 재질이다.
GRASS_MATERIAL = "Project://Samples/EnvironmentLab/GrassDetail/MeadowGrassDetail.bammat.json"
GRASS_LAYER = "Project://Samples/LandScapeLab/Layers/Grass.bamterrainlayer.json"
NAME = "GrassCardLab"
TILE, RES, MAX_HEIGHT, GROUND = 32.0, 32, 30.0, 1.0


def write_terrain(path):
    """TerrainDataFile v2(generate_grass_hill.py와 같은 형식). 높이 GROUND m로 평평하다."""
    axis = RES + 1
    count = axis * axis
    height = round(GROUND / MAX_HEIGHT * 65535)
    data = b"BAMTERR\0" + struct.pack("<4I", 2, RES, 1, 8) + struct.pack(f"<{count}H", *([height] * count))
    data += bytes((255, 0, 0, 0)) * count + bytes(count * 4) + bytes(count)
    assert len(data) == 24 + count * 11
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)


def grass_rule(template):
    rule = json.loads(json.dumps(template))
    rule.update({"Enabled": True, "UseFoliageType": False, "TypeHandle": {"Null": True}, "ModelHandle": {"Null": True},
                 "ModelVariants": [], "MeshHandle": {"Null": True}, "MaterialHandle": handle(GRASS_MATERIAL), "CardPreset": 3,
                 "Lod1MeshHandle": {"Null": True}, "BillboardMaterialHandle": {"Null": True}, "TargetTerrainLayer": 0,
                 "MinLayerWeight": 0.2, "ScaleDensityByLayerWeight": False, "Density": 4.0, "MinHeight": 0.0, "MaxHeight": 1.0,
                 "MinSlopeDeg": 0.0, "MaxSlopeDeg": 45.0, "MinScale": 2.0, "MaxScale": 2.0, "AlignToNormal": True,
                 # 타일 대각선 약 45m 안을 모두 그린다. 근거리 품질이 목적이라 거리 솎기는 끈다.
                 "CullDistance": 60.0, "FadeDistance": 10.0, "DensityFalloffDistance": 0.0, "Seed": 1001, "EnableTreeWind": False,
                 "CastShadows": True, "ShadowDistance": 25.0})
    return rule


def build():
    if not TEMPLATE.exists():
        sys.exit(f"템플릿 씬이 없다: {TEMPLATE}")
    entities = load_json(TEMPLATE)["Scene"]["Entities"]
    comp = lambda t: next(c["Data"] for e in entities for c in e["Components"] if c["Type"] == t)
    landscape = json.loads(json.dumps(comp("Engine::LandscapeComponent")))
    landscape.update({"TileWidth": TILE, "TileLength": TILE, "TileResolution": RES, "MaxHeight": MAX_HEIGHT, "ChunkCountPerAxis": 1})
    landscape["FoliageLayers"] = [grass_rule(landscape["FoliageLayers"][0])]
    landscape["Layers"][0] = {"Layer": handle(GRASS_LAYER)}
    tile = json.loads(json.dumps(comp("Engine::TerrainComponent")))
    data_path = f"{NAME}_0_0.bamterrain"
    tile.update({"DataPath": f"{OUT_URI}/{data_path}", "TileX": 0, "TileZ": 0, "Width": TILE, "Length": TILE, "Resolution": RES,
                 "MaxHeight": MAX_HEIGHT, "ChunkCountPerAxis": 1, "FoliageLayers": landscape["FoliageLayers"],
                 "Layers": landscape["Layers"], "RecoveryDataPath": ""})
    write_terrain(OUT / data_path)

    bl.LAB = OUT  # Scene.save는 생성기 모듈의 LAB에 쓴다
    s = bl.Scene(NAME)
    s.environment()
    next(e for e in s.entities if e["Components"][1]["Data"]["name"] == "Ground Plane 240m")["Components"][0]["Data"]["flags"] = 2
    s.add("Wind", [{"Type": "Engine::WindComponent", "Data": {
        "IsEnabled": True, "Direction": [1.0, 0.35], "Speed": 5.0, "Strength": 0.3, "GustFrequency": 0.35,
        "GustStrength": 0.35, "Turbulence": 0.35}}, bl.xform((0, 0, 0))])
    group = s.add("Terrain Tiles", [bl.xform((0, 0, 0))])
    land = s.add("Landscape", [{"Type": "Engine::LandscapeComponent", "Data": landscape}, bl.xform((0, 0, 0))], group)
    s.add("Tile 0,0", [{"Type": "Engine::TerrainComponent", "Data": tile}, bl.xform((0, 0, 0))], land)
    s.refs.update({GRASS_MATERIAL, GRASS_LAYER, "Engine://Material/TerrainMaterial.bammat.json"})
    s.refs.update(layer["Layer"]["AssetKey"] for layer in landscape["Layers"] if not layer["Layer"].get("Null"))
    # 타일 중심이 원점(-16~16m). yaw 0은 +Z, pitch 양수는 내려다봄.
    s.shot_cameras([
        ("GC-Eye", (0, GROUND + 1.7, -12), 15, 0, "눈높이: 3~15m 앞 카드 밀도·색·알파 가장자리"),
        ("GC-Macro", (0, GROUND + 0.4, -8), 5, 0, "접사: 카드 한 장의 텍스처 해상도·알파 품질·바람"),
        ("GC-Low", (0, GROUND + 0.15, -15), 0, 0, "낮은 시선: 옆에서 본 카드 두께·교차면 노출"),
        ("GC-Over", (-14, GROUND + 12, -14), 35, 45, "전경: 타일 전체 분포·반복 패턴·색 균일도"),
    ])
    print(f"Wrote {NAME}: {s.save()} entities, {len(s.shots)} shots -> {OUT}")


if __name__ == "__main__":
    build()
