"""GPU 드리븐 렌더링 성능 비교용 큰 씬 두 개를 만든다 (같은 오브젝트 수, 가림 정도만 다름).

  python Tools/Scripts/generate_gpu_driven_stress_scenes.py [오브젝트 수]

- GpuDrivenStress_Dense:  도시 블록. 거리 높이의 카메라에서 대부분의 건물이 다른 건물에 가린다.
- GpuDrivenStress_Open:   낮은 오브젝트를 넓은 평지에 흩뿌리고 위에서 내려다본다. 가림이 거의 없다.
같은 시드로 항상 같은 결과를 만든다. 그림자는 Geometry 패스만 보려고 모두 끈다.
"""
import json
import math
import random
import sys
from pathlib import Path

MESHES = ["CubeMesh", "SphereMesh", "CylinderMesh"]
MATERIAL = "Engine://Material/DefaultMaterial.bammat.json"
SCENES_DIR = Path(__file__).resolve().parents[2] / "Assets" / "Scenes"


def transform(position, scale, pitch_degrees=0.0):
    half = math.radians(pitch_degrees) / 2.0
    return {
        "Type": "Engine::TransformComponent",
        "Data": {
            "eulerRotation": [pitch_degrees, 0, 0],
            "absolute": 0,
            "position": list(position),
            "scale": list(scale),
            "rotation": [round(math.sin(half), 6), 0, 0, round(math.cos(half), 6)],
        },
    }


def entity(entity_id, name, components, flags=3):
    return {
        "Hierarchy": {"Children": [], "Parent": 0},
        "Components": [
            {"Type": "Engine::FlagComponent", "Data": {"flags": flags}},
            {"Type": "Engine::NameComponent", "Data": {"name": name}},
            *components,
        ],
        "Id": entity_id,
    }


def mesh_component(mesh):
    return {
        "Type": "Engine::StaticMeshRendererComponent",
        "Data": {
            "meshHandle": {"AssetKey": mesh, "AssetPath": mesh, "Null": False},
            "castShadow": False,
            "materialHandle": {"AssetKey": MATERIAL, "AssetPath": MATERIAL, "Null": False},
        },
    }


def common_entities(camera_position, camera_pitch):
    camera = entity(1, "Main Camera", [
        transform(camera_position, (1, 1, 1), camera_pitch),
        {"Type": "Engine::CameraComponent", "Data": {
            "FOV": 60, "OrthographicSize": 10, "CameraType": 0, "NearPlane": 0.1,
            "AspectRatio": 1.7777777777777777, "FarPlane": 600, "IsMainCamera": True}},
    ])
    sun = entity(2, "Sun (Directional)", [
        transform((0, 30, 0), (1, 1, 1), 50.0),
        {"Type": "Engine::LightComponent", "Data": {
            "AttenuationCoefficients": [1, 0.09, 0.032], "AttenuationMode": 0, "CascadeSplitLambda": 0.75,
            "Color": [1, 0.95, 0.85], "Flags": 53, "GroundColor": [0.05, 0.04, 0.03], "IndirectIntensity": 0.5,
            "Intensity": 1.2, "IsEnabled": True, "LightType": 1, "LightingLayerMask": 4294967295, "Range": 50,
            "RaytracedShadow": False, "ShadowBias": 0.001, "ShadowMaxDistance": 100, "ShadowNormalBias": 0.01,
            "ShadowRange": 50, "ShadowSlopeBias": 0.005, "ShadowStrength": 1, "SpotFalloffExponent": 1,
            "SpotInnerAngle": 15, "SpotOuterAngle": 30}},
    ], flags=2)
    return [camera, sun]


def write_scene(name, entities):
    scene = {"Scene": {
        "Entities": entities,
        "Active": True,
        "Version": 1,
        "ResourceReferences": [{"AssetPath": m, "AssetKey": m} for m in MESHES + [MATERIAL]],
        "Name": name,
    }}
    path = SCENES_DIR / f"{name}.bamscene.json"
    path.write_text(json.dumps(scene, indent=1), encoding="utf-8")
    print(f"{path} entities={len(entities)} bytes={path.stat().st_size}")


def dense(count):
    """격자 도시. 건물 폭 4, 간격 6(거리 폭 2). 카메라는 한 거리의 교차로에서 거리 방향을 본다."""
    rng = random.Random(1)
    side = int(math.sqrt(count * 0.7))
    origin_x = -side * 3.0
    street_x = origin_x + 6 * (side // 2) + 3  # 건물 중심 사이의 중앙
    entities = common_entities((street_x, 1.7, -3), 0.0)
    next_id = 3
    for i in range(side):
        for j in range(side):
            height = rng.uniform(6, 40)
            position = (origin_x + 6 * i, height / 2, 6 * j)
            entities.append(entity(next_id, f"Building_{i}_{j}", [
                transform(position, (4, height, 4)), mesh_component("CubeMesh")]))
            next_id += 1
    while next_id - 3 < count:
        # 거리와 옥상에 놓는 작은 오브젝트 (메시 종류가 섞여 배치가 여러 개 생기게 한다)
        x = rng.uniform(-side * 3, side * 3)
        z = rng.uniform(0, side * 6)
        size = rng.uniform(0.5, 1.5)
        entities.append(entity(next_id, f"Prop_{next_id}", [
            transform((x, size / 2, z), (size, size, size)), mesh_component(rng.choice(MESHES))]))
        next_id += 1
    write_scene("GpuDrivenStress_Dense", entities)


def open_field(count):
    """넓은 평지에 낮은 오브젝트를 흩뿌린다. 카메라는 높은 곳에서 아래를 본다."""
    rng = random.Random(2)
    extent = 150.0
    entities = common_entities((0, 60, -150), 30.0)
    next_id = 3
    entities.append(entity(next_id, "Ground", [
        transform((0, -0.1, 0), (extent * 2, 0.2, extent * 2)), mesh_component("CubeMesh")]))
    next_id += 1
    while next_id - 3 < count:
        size = rng.uniform(0.5, 2.0)
        entities.append(entity(next_id, f"Prop_{next_id}", [
            transform((rng.uniform(-extent, extent), size / 2, rng.uniform(-extent, extent)), (size, size, size)),
            mesh_component(rng.choice(MESHES))]))
        next_id += 1
    write_scene("GpuDrivenStress_Open", entities)


if __name__ == "__main__":
    total = int(sys.argv[1]) if len(sys.argv) > 1 else 5000
    dense(total)
    open_field(total)
