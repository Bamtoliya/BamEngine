"""자연물 통합 쇼케이스·최적화 분석 씬 NatureValley(Assets/Samples/Baseline)를 생성한다.

  python Tools/Scripts/generate_nature_valley.py

구성 요소:
- 랜드스케이프 2x2 타일(256m x 256m, 최대 높이 40m): 중앙 호수 분지 + 서쪽 초원 전망 언덕 + 북/동 숲 언덕 + 암반 경사.
- 4레이어 자동 스플랫 블렌딩: Grass(초원), Sand(물가/호수 바닥), Rock(급경사 암반), Soil(숲속 바닥).
- 물: 중앙 호수 WaterBodyComponent(y=6.0m, 130x130m) + UnderwaterVolumeComponent + 부력 상자 2개.
- 다층 식생:
  0) Opaque 절차적 잔디(BladeClump, CardPreset=4, 바람+지속자국+Hi-Z+GPU 그림자)
  1) 물가 키 큰 풀(MeadowGrassDetail, CardPreset=3, 호수 경계 띠)
  2) SampleTree 활엽수 숲(3단계 나무 바람 + 구면 수관 법선 + 8x8 Octahedral Impostor)
  3) 자연 바위(rock_granite_rkksb_high, 물가·경사면 포인트)
- 환경·빛: SkyAtmosphere(동적 하늘 IBL + 볼류메트릭 구름 + 대기 원근감), D1(정오)/D2(오후 석양)/D3(흐림) 프리셋,
  WindComponent(잔디·나무·물결 공통 바람), FoliageInteractorComponent(지속 자국 테스트).
- 샷 카메라 4종: NV-Overview, NV-Shoreline, NV-ForestFloor, NV-FarVista.
"""
import json
import math
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import generate_baseline_lab as bl  # noqa: E402
from generate_shader_graph_lab import ROOT, load_json, handle  # noqa: E402

OUT = ROOT / "Assets" / "Samples" / "Baseline"
OUT_URI = "Project://Samples/Baseline"
TEMPLATE = ROOT / "Assets" / "Samples" / "BaselineLab" / "BL_Terrain.bamscene.json"
FALLBACK_TEMPLATE = ROOT / "Assets" / "Samples" / "Baseline" / "GrassHill.bamscene.json"

NAME = "NatureValley"
TILE, RES, MAX_HEIGHT = 128.0, 128, 40.0
WATER_Y = 6.0

# 지형 레이어 (실존 확인된 LandScapeLab 레이어)
LAYER_GRASS = "Project://Samples/LandScapeLab/Layers/Grass.bamterrainlayer.json"
LAYER_SAND = "Project://Samples/LandScapeLab/Layers/Sand.bamterrainlayer.json"
LAYER_ROCK = "Project://Samples/LandScapeLab/Layers/Rock.bamterrainlayer.json"
LAYER_SOIL = "Project://Samples/LandScapeLab/Layers/Soil.bamterrainlayer.json"

# 식생·물 머티리얼 및 모델 (실존 확인된 에셋)
BLADE_MATERIAL = "Project://Samples/Baseline/GrassBladeOpaque.bammat.json"
SHORE_GRASS_MATERIAL = "Project://Samples/EnvironmentLab/GrassDetail/MeadowGrassDetail.bammat.json"
TREE_MODEL = "Project://Model/SampleTree/SampleTree.bammodel"
TREE_IMPOSTOR_MATERIAL = "Project://Model/SampleTree/SampleTree_Impostor.bammat.json"
ROCK_MODEL = "Project://Model/rock_granite_rkksb_high/rock_granite_rkksb_high.bammodel"
WATER_MATERIAL = "Engine://Material/WaterSurfaceMaterial.bammat.json"
TERRAIN_MATERIAL = "Engine://Material/TerrainMaterial.bammat.json"


def smoothstep(edge0, edge1, x):
    t = max(0.0, min(1.0, (x - edge0) / max(edge1 - edge0, 1e-6)))
    return t * t * (3.0 - 2.0 * t)


def height_m(x, z):
    """월드 XZ의 높이(m). 중앙-남쪽 호수 분지(y < 6m) + 서쪽 초원 언덕 + 북/동 숲 언덕."""
    def dome(cx, cz, h, sx, sz=None):
        sz = sx if sz is None else sz
        return h * math.exp(-((x - cx) ** 2 / (2.0 * sx * sx) + (z - cz) ** 2 / (2.0 * sz * sz)))

    # 기본 초원 고도
    h = 9.0
    # 북쪽·동쪽 큰 숲 언덕
    h += dome(125.0, 125.0, 22.0, 48.0, 44.0)
    h += dome(-15.0, 130.0, 18.0, 42.0, 38.0)
    h += dome(145.0, 20.0, 14.0, 38.0, 45.0)
    # 서쪽 완만한 초원 전망 언덕
    h += dome(-35.0, -15.0, 7.5, 34.0, 34.0)
    # 중앙-남쪽 호수 분지 (깊이 파서 y = 2.0 ~ 5.5m)
    h -= dome(48.0, 22.0, 7.6, 36.0, 30.0)
    h -= dome(72.0, 38.0, 5.2, 24.0, 22.0)
    # 자연스러운 지형 잔기복 (호수 중앙은 부드럽게 유지)
    lake_mask = smoothstep(18.0, 48.0, math.hypot(x - 52.0, z - 26.0))
    undulation = (1.3 * math.sin(x * 0.045) * math.cos(z * 0.042)
                  + 0.65 * math.sin(x * 0.11 + z * 0.08))
    h += undulation * (0.25 + 0.75 * lake_mask)
    return max(1.0, min(MAX_HEIGHT - 0.5, h))


def slope_deg(x, z):
    eps = 1.0
    hx = (height_m(x + eps, z) - height_m(x - eps, z)) / (2.0 * eps)
    hz = (height_m(x, z + eps) - height_m(x, z - eps)) / (2.0 * eps)
    return math.degrees(math.atan(math.hypot(hx, hz)))


def compute_splat(x, z, h, slope):
    """4개 레이어 가중치(Grass, Sand, Rock, Soil) 합 = 255."""
    # 물가·호수 바닥은 모래(y < 7.4m에서 자연스럽게 전환)
    w_sand = 1.0 - smoothstep(WATER_Y + 0.2, WATER_Y + 2.2, h)
    # 급경사 암반 (20° ~ 34°)
    w_rock = smoothstep(18.0, 32.0, slope)
    # 높은 숲 언덕 바닥은 흙이 섞임 (y > 14m)
    w_soil = smoothstep(14.0, 24.0, h) * 0.55 * (1.0 - w_rock)
    # 나머지는 초원 잔디
    w_grass = max(0.0, 1.0 - w_sand - w_rock - w_soil)

    # 모래/암반 우선 보정 후 정규화
    weights = [w_grass, w_sand, w_rock, w_soil]
    total = sum(weights)
    if total <= 1e-6:
        return (255, 0, 0, 0)
    norm = [int(round(w / total * 255.0)) for w in weights]
    diff = 255 - sum(norm)
    max_i = max(range(4), key=lambda i: norm[i])
    norm[max_i] = max(0, min(255, norm[max_i] + diff))
    return tuple(norm)


def write_terrain(path, tx, tz):
    """TerrainDataFile v2: 헤더 24B, R16 높이, 스플랫 0~3, 4~7, 속성."""
    axis = RES + 1
    heights, splat = [], bytearray()
    for iz in range(axis):
        for ix in range(axis):
            x = tx * TILE + (ix / RES - 0.5) * TILE
            z = tz * TILE + (iz / RES - 0.5) * TILE
            h = height_m(x, z)
            s = slope_deg(x, z)
            heights.append(round(min(max(h / MAX_HEIGHT, 0.0), 1.0) * 65535))
            splat += bytes(compute_splat(x, z, h, s))
    count = axis * axis
    data = b"BAMTERR\0" + struct.pack("<4I", 2, RES, 1, 8) + struct.pack(f"<{count}H", *heights)
    data += bytes(splat) + bytes(count * 4) + bytes(count)
    assert len(data) == 24 + count * 11
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)


def make_foliage_layers(base_template):
    def clone():
        return json.loads(json.dumps(base_template))

    # 0. Opaque 절차적 잔디 (BladeClump, 초원 전역)
    blade = clone()
    blade.update({
        "Enabled": True, "UseFoliageType": False, "ModelHandle": {"Null": True}, "ModelVariants": [],
        "MeshHandle": {"Null": True}, "MaterialHandle": handle(BLADE_MATERIAL), "CardPreset": 4,
        "Lod1MeshHandle": {"Null": True}, "BillboardMaterialHandle": {"Null": True},
        "TargetTerrainLayer": 0, "MinLayerWeight": 0.35, "ScaleDensityByLayerWeight": True,
        "Density": 3.5, "MinHeight": (WATER_Y + 1.3) / MAX_HEIGHT, "MaxHeight": 1.0,
        "MinSlopeDeg": 0.0, "MaxSlopeDeg": 30.0, "MinScale": 1.15, "MaxScale": 1.75, "AlignToNormal": True,
        "CullDistance": 280.0, "FadeDistance": 30.0, "DensityFalloffDistance": 28.0, "Seed": 1101,
        "EnableTreeWind": False, "UseSphericalCanopyNormals": False, "UseGrassShading": True,
        "CastShadows": True, "ShadowDistance": 24.0,
    })

    # 1. 물가 키 큰 풀숲 (모래사장 <-> 초원 경계 자연 블렌딩)
    shore_grass = clone()
    shore_grass.update({
        "Enabled": True, "UseFoliageType": False, "ModelHandle": {"Null": True}, "ModelVariants": [],
        "MeshHandle": {"Null": True}, "MaterialHandle": handle(SHORE_GRASS_MATERIAL), "CardPreset": 3,
        "Lod1MeshHandle": {"Null": True}, "BillboardMaterialHandle": {"Null": True},
        "TargetTerrainLayer": 0, "MinLayerWeight": 0.10, "ScaleDensityByLayerWeight": True,
        "Density": 0.85, "MinHeight": (WATER_Y + 0.5) / MAX_HEIGHT, "MaxHeight": (WATER_Y + 4.0) / MAX_HEIGHT,
        "MinSlopeDeg": 0.0, "MaxSlopeDeg": 24.0, "MinScale": 1.3, "MaxScale": 2.0, "AlignToNormal": True,
        "CullDistance": 180.0, "FadeDistance": 25.0, "DensityFalloffDistance": 25.0, "Seed": 2201,
        "EnableTreeWind": False, "UseSphericalCanopyNormals": False, "UseGrassShading": True,
        "CastShadows": True, "ShadowDistance": 20.0,
    })

    # 2. SampleTree 활엽수 숲 (3단계 바람 + 구면 수관 법선 + 8면체 임포스터)
    trees = clone()
    trees.update({
        "Enabled": True, "UseFoliageType": False, "ModelHandle": handle(TREE_MODEL), "ModelVariants": [],
        "MeshHandle": {"Null": True}, "MaterialHandle": {"Null": True}, "CardPreset": 0,
        "Lod1MeshHandle": {"Null": True}, "BillboardMaterialHandle": handle(TREE_IMPOSTOR_MATERIAL),
        "TargetTerrainLayer": 0, "MinLayerWeight": 0.15, "ScaleDensityByLayerWeight": False,
        "Density": 0.0022, "MinHeight": (WATER_Y + 2.5) / MAX_HEIGHT, "MaxHeight": 0.95,
        "MinSlopeDeg": 0.0, "MaxSlopeDeg": 26.0, "MinScale": 0.85, "MaxScale": 1.35, "AlignToNormal": False,
        "Lod1Distance": 45.0, "BillboardDistance": 150.0, "LodCrossFadeDistance": 30.0,
        "CullDistance": 380.0, "FadeDistance": 25.0, "DensityFalloffDistance": 0.0, "Seed": 3301,
        "EnableTreeWind": True, "UseSphericalCanopyNormals": True, "UseGrassShading": False,
        "CastShadows": True, "ShadowDistance": 140.0,
    })

    # 3. 자연 화강암 바위 (호수 물가·경사면 포인트)
    rocks = clone()
    rocks.update({
        "Enabled": True, "UseFoliageType": False, "ModelHandle": handle(ROCK_MODEL), "ModelVariants": [],
        "MeshHandle": {"Null": True}, "MaterialHandle": {"Null": True}, "CardPreset": 0,
        "Lod1MeshHandle": {"Null": True}, "BillboardMaterialHandle": {"Null": True},
        "TargetTerrainLayer": 1, "MinLayerWeight": 0.0, "ScaleDensityByLayerWeight": False,
        "Density": 0.0025, "MinHeight": (WATER_Y - 0.5) / MAX_HEIGHT, "MaxHeight": (WATER_Y + 6.0) / MAX_HEIGHT,
        "MinSlopeDeg": 0.0, "MaxSlopeDeg": 45.0, "MinScale": 0.9, "MaxScale": 2.2, "AlignToNormal": True,
        "Lod1Distance": 50.0, "BillboardDistance": 0.0, "LodCrossFadeDistance": 6.0,
        "CullDistance": 260.0, "FadeDistance": 25.0, "DensityFalloffDistance": 0.0, "Seed": 4401,
        "EnableTreeWind": False, "UseSphericalCanopyNormals": False, "UseGrassShading": False,
        "CastShadows": True, "ShadowDistance": 65.0,
    })

    return [blade, shore_grass, trees, rocks]


def build():
    template_path = TEMPLATE if TEMPLATE.exists() else FALLBACK_TEMPLATE
    if not template_path.exists():
        sys.exit(f"템플릿 씬이 없다: {template_path}")
    entities = load_json(template_path)["Scene"]["Entities"]
    has_landscape = any(c["Type"] == "Engine::LandscapeComponent" for e in entities for c in e["Components"])
    if not has_landscape and FALLBACK_TEMPLATE.exists():
        entities = load_json(FALLBACK_TEMPLATE)["Scene"]["Entities"]

    comp = lambda t: next(c["Data"] for e in entities for c in e["Components"] if c["Type"] == t)
    landscape = json.loads(json.dumps(comp("Engine::LandscapeComponent")))
    tile_template = comp("Engine::TerrainComponent")

    landscape["HeightScale"] = MAX_HEIGHT
    tile_template["HeightScale"] = MAX_HEIGHT
    landscape["FoliageLayers"] = make_foliage_layers(landscape["FoliageLayers"][0])
    landscape["Layers"] = [
        {"Layer": handle(LAYER_GRASS)},
        {"Layer": handle(LAYER_SAND)},
        {"Layer": handle(LAYER_ROCK)},
        {"Layer": handle(LAYER_SOIL)},
    ]

    bl.LAB = OUT
    s = bl.Scene(NAME)
    # 호수 아래 지면 플레인은 256m 지형 바깥으로 삐져나오므로 비활성화하고, 동적 하늘 IBL과 원거리 CSM(260m)을 설정한다.
    s.environment(ground_y=-2.0, dynamic_ibl=True)

    # 오후 사광(TimeOfDay=15.8)으로 그림자·수면 반짝임·잎 역광 입체감을 살리고, 대기 원근감·동적 하늘 IBL을 켠다.
    for ent in s.entities:
        is_ground = any(c["Type"] == "Engine::NameComponent" and c["Data"].get("name") == "Ground Plane 240m" for c in ent["Components"])
        for c in ent["Components"]:
            if is_ground and c["Type"] == "Engine::FlagComponent":
                c["Data"]["flags"] = 0
            if c["Type"] == "Engine::LightComponent" and c["Data"].get("LightType") == 1:
                c["Data"]["ShadowMaxDistance"] = 260.0
            if c["Type"] == "Engine::SkyAtmosphereComponent":
                if abs(c["Data"].get("TimeOfDay", 12.0) - 12.0) < 0.1:
                    c["Data"]["TimeOfDay"] = 15.8
                c["Data"].update({
                    "EnableAerialPerspective": True,
                    "EnableDynamicSkyIBL": True,
                })

    # 볼류메트릭 구름 (반해상도 타깃 + 시간 누적 + 씬 바람 연동 + 구름 그림자)
    s.add("Volumetric Clouds", [{"Type": "Engine::VolumetricCloudComponent", "Data": {
        "IsEnabled": True, "CloudCoverage": 0.45, "CloudDensity": 0.9,
        "CloudRenderPassMode": 2, "EnableCloudTemporalReconstruction": True,
        "UseSceneWind": True, "CastCloudShadows": True, "CloudShadowStrength": 0.45}},
        bl.xform((0, 0, 0))])

    # 공통 바람(잔디 물결 + 나무 3단계 바람 + 수면 잔물결)
    s.add("Wind", [{"Type": "Engine::WindComponent", "Data": {
        "IsEnabled": True, "Direction": [0.85, 0.52], "Speed": 4.5, "Strength": 0.4,
        "GustFrequency": 0.35, "GustStrength": 0.45, "Turbulence": 0.4}},
        bl.xform((0, 0, 0))])

    # 랜드스케이프 2x2 타일 (256m x 256m)
    group = s.add("Terrain Tiles", [bl.xform((0, 0, 0))])
    land = s.add("Landscape", [{"Type": "Engine::LandscapeComponent", "Data": landscape}, bl.xform((0, 0, 0))], group)
    for tx in range(2):
        for tz in range(2):
            data_path = f"{NAME}_{tx}_{tz}.bamterrain"
            write_terrain(OUT / data_path, tx, tz)
            tile = json.loads(json.dumps(tile_template))
            tile.update({
                "DataPath": f"{OUT_URI}/{data_path}",
                "TileX": tx, "TileZ": tz,
                "HeightScale": MAX_HEIGHT,
                "FoliageLayers": landscape["FoliageLayers"],
                "Layers": landscape["Layers"],
                "RecoveryDataPath": "",
            })
            s.add(f"Tile {tx},{tz}", [{"Type": "Engine::TerrainComponent", "Data": tile},
                                       bl.xform((tx * TILE, 0, tz * TILE))], land)

    # 중앙 호수 수체 + 수중 감쇠 볼륨
    water_group = s.add("Water", [bl.xform((0, 0, 0))])
    lake_data = {
        "BodyType": 1, "Extent": [130, 130], "FlowSpeed": 0.35, "InitialWaterDepth": 0.4, "IsEnabled": True,
        "RiverWidth": 12, "Subdivisions": 128, "UseOceanWaves": False, "VolumeDepth": 5.0,
        "WaterMaterial": handle(WATER_MATERIAL), "WaterSourceOffset": [0, 0], "WaterSourceRate": 0,
    }
    s.add("Valley Lake", [{"Type": "Engine::WaterBodyComponent", "Data": lake_data},
                          bl.xform((54.0, WATER_Y, 26.0))], water_group)
    s.add("Lake Underwater Volume", [{"Type": "Engine::UnderwaterVolumeComponent", "Data": {
        "IsEnabled": True, "HalfExtents": [65.0, 3.0, 65.0], "Density": 0.32,
        "ScatterColor": [0.025, 0.16, 0.22]}}, bl.xform((54.0, WATER_Y - 3.0, 26.0))], water_group)

    # 호수 위 부력 테스트 상자 (PhysicsSystem은 루트 강체만 적분하므로 parent=0에 둔다)
    crate_mat = "Engine://Material/DefaultMaterial.bammat.json"
    for idx, (pos, scale, mass) in enumerate((
        ((46.0, WATER_Y + 0.3, 24.0), (1.1, 0.7, 1.1), 400.0),
        ((54.0, WATER_Y + 0.3, 30.0), (1.8, 0.45, 1.1), 450.0),
    )):
        body = {
            "AngularDamping": 0.2, "AngularVelocity": [0, 0, 0], "BodyType": 1, "CCDMotionThreshold": 0.25,
            "FreezeRotation": False, "GravityScale": 1.0, "LinearDamping": 0.1, "LinearVelocity": [0, 0, 0],
            "Mass": mass, "UseCCD": False,
        }
        drag = round(0.5 * math.sqrt(1000.0 * 9.81 * scale[0] * scale[2] * mass))
        buoyancy = {
            "AngularDrag": 20.0, "BodyVolume": round(scale[0] * scale[1] * scale[2], 4), "Enabled": True,
            "FluidDensity": 1000.0, "LinearDrag": drag, "PontoonHalfExtents": [0.5, 0.5, 0.5],
            "PontoonRadius": 0.25, "UseOceanWaves": False, "WaterLevel": WATER_Y,
        }
        s.add(f"Floating Crate {idx + 1}", [
            {"Type": "Engine::RigidBodyComponent", "Data": body},
            {"Type": "Engine::BuoyancyComponent", "Data": buoyancy},
            {"Type": "Engine::StaticMeshRendererComponent", "Data": {
                "castShadow": True, "materialHandle": handle(crate_mat), "meshHandle": handle("CubeMesh")}},
            bl.UNIT_BOX_COLLIDER,
            bl.xform(pos, scale, yaw=25.0 * idx),
        ])

    # 초원 지속 자국 테스트용 인터랙터 (서쪽 초원 전망 언덕 위)
    ix, iz = -18.0, -4.0
    iy = round(height_m(ix, iz) + 0.5, 2)
    s.add("GrassInteractor", [
        {"Type": "Engine::StaticMeshRendererComponent", "Data": {
            "castShadow": True, "materialHandle": handle(crate_mat), "meshHandle": handle("SphereMesh")}},
        {"Type": "Engine::FoliageInteractorComponent", "Data": {"IsEnabled": True, "Radius": 2.0, "Strength": 1.0}},
        bl.xform((ix, iy, iz), (0.6, 0.6, 0.6)),
    ])

    # 에셋 참조 등록
    s.refs.update({
        BLADE_MATERIAL, SHORE_GRASS_MATERIAL, TREE_MODEL, TREE_IMPOSTOR_MATERIAL,
        ROCK_MODEL, WATER_MATERIAL, TERRAIN_MATERIAL, crate_mat,
        LAYER_GRASS, LAYER_SAND, LAYER_ROCK, LAYER_SOIL,
    })

    # 샷 카메라 4개 (조명·연결성·성능 측정 기준점)
    eye = lambda x, z, up: (x, round(height_m(x, z) + up, 2), z)
    s.shot_cameras([
        ("NV-Overview", (-15.0, 36.0, -32.0), 15, 45, "대표 조망: 계곡 전체 -> 호수 -> 건너편 숲 언덕·임포스터·구름"),
        ("NV-Shoreline", eye(12.0, 8.0, 2.2), 8, 52, "물가 경계: 모래·물가 풀·바위·호수 반사·초원 연결"),
        ("NV-ForestFloor", eye(85.0, 92.0, 2.0), 6, -135, "숲속 빛·그림자: 나무 수관 투과광·그림자·Opaque 잔디"),
        ("NV-FarVista", (-75.0, 52.0, -85.0), 18, 42, "원경 전경: 256m 계곡 전체·임포스터 전환·대기 원근감·성능 기준"),
    ])
    print(f"Wrote {NAME}: {s.save()} entities, {len(s.shots)} shots -> {OUT}")


if __name__ == "__main__":
    build()
