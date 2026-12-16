"""렌더링 기준선 비교 씬(Assets/Samples/BaselineLab)을 만든다. 설계: Docs/RenderingBaselineScenes.md

  python Tools/Scripts/generate_baseline_lab.py

- 씬 3개: BL_Material, BL_Water, BL_Terrain. 카메라·지면·후처리·하늘광은 Assets/Scenes/DXRShadowLab.bamscene.json에서 가져온다.
- 조명 프리셋 D1·D2·D3: `Preset_D1` 등 그룹 엔티티를 두고 그룹의 Active 플래그로 하나만 켠다(계층 비활성화는 자식 전체에 적용된다).
  태양 방향은 하늘 컴포넌트의 TimeOfDay·Latitude가 정한다(AutoSyncDirectionalLight). 값은 Docs 2절 표.
- 샷 카메라: `Shots` 그룹의 `Shot_<ID>`. 위치·회전은 처음 값이므로 Game View에서 확인한 뒤 이 파일의 SHOTS를 고친다.
- 다시 실행하면 같은 파일을 덮어쓴다(에디터에서 손본 씬도 덮어쓴다).
- `--wake`: 항적 시험 씬 BL_WaterWake만 만든다(다른 씬·README는 건드리지 않는다).
"""
import json
import math
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from generate_shader_graph_lab import (  # noqa: E402  같은 폴더의 기존 생성기 도우미를 재사용한다
    ROOT, METAL_TEMPLATE, BASE_SCENE, load_json, write_json, parameter, surface_parameters, handle, mesh,
    GraphBuilder, graph_material, PASS_FORWARD_TRANSPARENT, BLEND_ALPHA, DOMAIN_SURFACE,
)
import generate_shader_graph_lab as _shader_graph_lab

LAB = ROOT / "Assets" / "Samples" / "BaselineLab"
LAB_URI = "Project://Samples/BaselineLab"
RL = ROOT / "Assets" / "Material" / "ReflectionLab"

# 조명 프리셋(Docs 2절). D3 흐림의 태양 세기는 R0 촬영 때 확정한다(임시값).
PRESETS = {"D1": {"time": 12.0, "sun": 1.2}, "D2": {"time": 17.4, "sun": 1.2}, "D3": {"time": 12.0, "sun": 0.15}}
LATITUDE = 30.0
OCEAN_FIXED_TIME = 20.0  # oceanVS: customData.w = -t 이면 파도 시각을 t로 고정한다


# ── 도우미 ────────────────────────────────────────────────

def quat(pitch, yaw):
    """yaw(Y) 다음 pitch(X) 순서의 쿼터니언. 에디터에서 카메라 방향을 확인할 것."""
    px, py = math.radians(pitch) / 2, math.radians(yaw) / 2
    sx, cx, sy, cy = math.sin(px), math.cos(px), math.sin(py), math.cos(py)
    return [round(v, 6) for v in (cy * sx, cx * sy, -sy * sx, cy * cx)]


def xform(position, scale=(1, 1, 1), pitch=0.0, yaw=0.0):
    return {"Type": "Engine::TransformComponent",
            "Data": {"absolute": 0, "eulerRotation": [pitch, yaw, 0], "position": list(position),
                     "rotation": quat(pitch, yaw), "scale": list(scale)}}


# 엔티티 스케일을 따르는 단위 Box 콜라이더. 3D 강체의 관성 텐서가 이 모양에서 나온다(없으면 관성 = 질량이라 회전이 둔하다, 계획 3.6절).
UNIT_BOX_COLLIDER = {"Type": "Engine::ColliderComponent", "Data": {
    "m_Offset": [0, 0, 0], "m_Shape": {"ShapeData": {"Size": [1, 1, 1]}, "ShapeType": 0},
    "m_Settings": {"CollisionLayer": 1, "CollisionMask": 4294967295, "Enabled": True, "Friction": 0.5, "IsTrigger": False, "Restitution": 0}}}


class Scene:
    def __init__(self, name):
        base = load_json(BASE_SCENE)["Scene"]
        self.name, self.base, self.entities, self.next_id = name, {e["Id"]: e for e in base["Entities"]}, [], 1
        self.refs = {"CubeMesh", "PlaneMesh", "SphereMesh"}
        self.shots = []
        self.canvas = 0
        self.canvas3d = 0

    def add(self, name, components=(), parent=0, flags=3, base_comps=()):
        entity = {"Components": [{"Type": "Engine::FlagComponent", "Data": {"flags": flags}},
                                 {"Type": "Engine::NameComponent", "Data": {"name": name}}, *base_comps, *components],
                  "Hierarchy": {"Children": [], "Parent": parent}, "Id": self.next_id}
        self.entities.append(entity)
        if parent:
            next(e for e in self.entities if e["Id"] == parent)["Hierarchy"]["Children"].append(entity["Id"])
        self.next_id += 1
        return entity["Id"]

    def base_components(self, entity_id, skip=("Engine::FlagComponent", "Engine::NameComponent", "Engine::TransformComponent")):
        return [json.loads(json.dumps(c)) for c in self.base[entity_id]["Components"] if c["Type"] not in skip]

    def label(self, text, position, size=26, color=(1.0, 0.95, 0.4, 1.0)):
        """구분용 글자 두 벌: UI 라벨(`Labels`, 화면 크기 고정)과 3D 스프라이트 라벨(`Labels3D`, 월드 크기·가려짐). 3D는 기본 꺼짐.
        촬영 전 계층 패널에서 둘 다 끈다."""
        if not self.canvas:
            self.canvas = self.add("Labels", [{"Type": "Engine::CanvasComponent", "Data": {"referenceResolution": [1920, 1080]}},
                                              {"Type": "Engine::UIRenderOrderComponent", "Data": {"zIndex": 0}}])
        rect = {"anchorMax": [0, 0], "anchorMin": [0, 0], "anchoredPosition": [0, 0], "pivot": [0.5, 0.5], "rotation": 0,
                "scale": [1, 1], "sizeDelta": [round(len(text) * size * 0.62 + 28), size + 16]}
        background = {"color": [0.03, 0.03, 0.05, 0.72], "raycastTarget": False, "materialHandle": {"Null": True},
                      "spriteHandle": {"Null": True}}
        self.add(f"Label {text}", [
            {"Type": "Engine::RectTransformComponent", "Data": rect}, {"Type": "Engine::UIRenderOrderComponent", "Data": {"zIndex": 0}},
            {"Type": "Engine::UIImageComponent", "Data": background},
            {"Type": "Engine::UITextComponent", "Data": {"alignment": 1, "color": list(color), "fontFamily": "", "fontPixels": size,
                                                         "localizationKey": "", "multiline": False, "text": text,
                                                         "useLocalization": False, "verticalAlignment": 1, "wordWrap": False}},
            {"Type": "Engine::UIWorldAnchorComponent", "Data": {"IsEnabled": True, "target": 0,
                                                                "worldOffset": list(position), "maxDistance": 0.0}},
        ], self.canvas)
        self.label3d(text, position, 1.0 if size >= 30 else 0.5)

    def label3d(self, text, position, height_m):
        """WorldTextComponent: 월드에 뜨는 빌보드 글자(문자열을 바꾸면 비트맵이 다시 만들어진다)."""
        if not self.canvas3d:
            self.canvas3d = self.add("Labels3D", [xform((0, 0, 0))], flags=2)
        data = {"IsEnabled": True, "text": text, "useLocalization": False, "localizationKey": "", "fontFamily": "", "fontPixels": 64,
                "color": [1.0, 0.96, 0.63, 1.0], "background": True, "backgroundColor": [0.03, 0.03, 0.05], "worldHeight": height_m,
                "billboardMode": 1}
        self.add(f"Label3D {text}", [{"Type": "Engine::WorldTextComponent", "Data": data}, xform(position)], self.canvas3d)

    def prop(self, name, position, scale, mesh_key, material_uri, parent, pitch=0.0, cast=True, custom=None, label=None, yaw=0.0):
        data = {"castShadow": cast, "materialHandle": handle(material_uri), "meshHandle": handle(mesh_key)}
        if custom:
            data["customData"] = list(custom)
        self.refs.update({mesh_key, material_uri})
        if label:
            self.label(label, (position[0], position[1] + scale[1] * 0.5 + 0.5, position[2]), 20)
        return self.add(name, [{"Type": "Engine::StaticMeshRendererComponent", "Data": data},
                               xform(position, scale, pitch, yaw)], parent)

    def environment(self, ground_y=0.0, dynamic_ibl=False):
        """공통 환경(지면·후처리·하늘광)과 조명 프리셋 3벌."""
        env = self.add("Environment", [xform((0, 0, 0))])
        self.add("Ground Plane 240m", [*self.base_components(3), xform((0, ground_y, 0), (240, 1, 240))], env)
        self.add("PostProcessVolume", [*self.base_components(5), xform((0, 0, 0))], env)
        self.add("Sky Light", [*self.base_components(8), xform((0, 0, 0))], env)
        self.refs.update({"Engine://Material/DefaultMaterial.bammat.json", "Engine://Material/SkyMaterial.bammat.json"})
        for tag, preset in PRESETS.items():
            group = self.add(f"Preset_{tag}", [xform((0, 0, 0))], env, flags=3 if tag == "D1" else 2)
            sky = self.base_components(4)
            for c in sky:
                if c["Type"] == "Engine::SkyAtmosphereComponent":
                    c["Data"].update({"TimeOfDay": preset["time"], "Latitude": LATITUDE, "EnableTimeProgression": False,
                                      "AutoSyncDirectionalLight": True, "EnableClouds": False,
                                      "EnableDynamicSkyIBL": dynamic_ibl})
            self.add(f"Sky Atmosphere {tag}", [*sky, xform((0, 0, 0))], group)
            sun = self.base_components(7)
            sun[0]["Data"].update({"Intensity": preset["sun"], "RaytracedShadow": False})
            self.add(f"Sun {tag}", [*sun, xform((0, 0, 0), pitch=-50)], group)

    def shot_cameras(self, shots):
        """shots: (ID, 위치, pitch, yaw, 조건 메모). 첫 샷이 Main Camera다."""
        group = self.add("Shots", [xform((0, 0, 0))])
        for index, (shot, position, pitch, yaw, note) in enumerate(shots):
            camera = {"Type": "Engine::CameraComponent",
                      "Data": {"AspectRatio": 1.7777777910232544, "CameraType": 0, "FOV": 60, "FarPlane": 1000,
                               "IsMainCamera": index == 0, "NearPlane": 0.1, "OrthographicSize": 10}}
            self.add(f"Shot_{shot}", [camera, xform(position, pitch=pitch, yaw=yaw)], group)
            self.shots.append((shot, position, pitch, yaw, note))

    def save(self):
        refs = sorted(self.refs)
        scene = {"Scene": {"Active": True, "Entities": self.entities, "Name": self.name,
                           "ResourceReferences": [{"AssetKey": k, "AssetPath": k} for k in refs], "Version": 1}}
        write_json(LAB / f"{self.name}.bamscene.json", scene)
        return len(self.entities)


def material(name, template, base_color=None, roughness=None, metallic=None, shading_model=None, extra=(), texture=None):
    """ReflectionLab 재질(로컬 에셋)을 본떠 BaselineLab 재질을 만든다."""
    data = load_json(template)
    uri = f"{LAB_URI}/Materials/{name}.bammat.json"
    data["m_Key"] = data["m_Path"] = uri
    values = {p["Key"]: p for p in data["m_Parameters"]}
    if base_color is not None:
        values["BaseColor"] = parameter("BaseColor", base_color, True)
    if roughness is not None:
        values["Roughness"] = parameter("Roughness", [roughness])
    if metallic is not None:
        values["Metallic"] = parameter("Metallic", [metallic])
    for p in extra:
        values[p["Key"]] = p
    data["m_Parameters"] = list(values.values())
    if shading_model is not None:
        data["m_ShadingModel"] = shading_model
    if texture:
        data["m_TextureBindings"][0]["texture"] = handle(texture)
    path = LAB / "Materials" / f"{name}.bammat.json"
    if KEEP_EXISTING_MATERIALS and path.exists():  # --append: 사용자가 채운 재질은 덮어쓰지 않는다
        return uri
    write_json(path, data)
    return uri


def transparent_material():
    """알파가 있는 반투명 그래프 재질. 엔진의 TransparentMaterial은 셰이더가 항상 흰색 불투명이라 쓸 수 없다.
    그래프 재질은 셰이더가 비어 있어, 에디터에서 머티리얼을 열어 컴파일·저장해야 그려진다."""
    g = GraphBuilder()
    out = g.node("Shader.MaterialOutput", 600, 0)
    color = g.node("Core.Float4", 0, 0, value=[0.2, 0.6, 1.0, 0.35])
    g.link(color, "result", out, "baseColor")
    _shader_graph_lab.LAB, _shader_graph_lab.LAB_URI = LAB, LAB_URI  # graph_material이 이 폴더에 쓰게 한다
    return graph_material("BL_Transparent", g.build(), PASS_FORWARD_TRANSPARENT, BLEND_ALPHA, DOMAIN_SURFACE,
                          (0.2, 0.6, 1.0, 0.35), 0.1, depth_mode=1)


# ── BL_Material ───────────────────────────────────────────

EXTRA_SHOTS = [(f"MA-S{i}", (i * 24, 2.6, -8.5), 8, 0, "D1") for i in (8, 9, 10, 11, 12)]


def material_extras(s, content, spacing, sections=range(6, 13)):
    """S6~S12: 기존 씬에 덧붙일 수 있는 구역. S6·S7은 라벨만(그래프 재질·Fox는 직접 배치), S10~S12는 사용자가 모델·텍스처를 채운다."""
    red = [0.8, 0.12, 0.1, 1]

    def sphere(section, name, x, z, mat, label=None):
        s.prop(name, (section * spacing + x, 0.75, z), (1.4, 1.4, 1.4), "SphereMesh", mat, content, label=label)

    if 6 in sections:
        s.label("MA-S6  Graph materials (place compiled ShaderGraphLab materials here)", (6 * spacing, 4.6, 0), 32)
    if 7 in sections:
        s.label("MA-S7  Skinned material (place Fox here)", (7 * spacing, 4.6, 0), 32)
    if 8 in sections:
        # S8: 천 재질 표현. 같은 Cloth 모델에서 무늬 없음 / 직조 텍스처를 비교한다(Sponza 천 알베도는 임시, 직조 노멀 맵이 생기면 교체).
        cloth_extra = (parameter("SheenColor", [0.35, 0.2, 0.2]),)
        for i, (label, tex) in enumerate((("Cloth plain", None), ("Cloth weave", "Project://Model/sponza/textures/sponza_fabric_diff.png"))):
            mat = material(f"BL_Fabric_{i}", METAL_TEMPLATE, [1, 1, 1, 1] if tex else red, 0.8, 0.0, 5, cloth_extra, tex)
            sphere(8, f"Fabric {label}", -1.2 + i * 2.4, 0, mat, label)
        s.label("MA-S8  Cloth material (plain vs weave texture)", (8 * spacing, 4.6, 0), 32)
    if 9 in sections:
        # S9: 눈(snow). 같은 흰 재질을 DefaultLit와 Subsurface로 구와 낮은 더미에 입혀 서브서피스 산란(SSSS) 켬/끔을 비교한다.
        # 어두운 판 위에 둬야 푸른 번짐이 보인다. 뷰포트 메뉴 그래픽스 > 서브서피스 산란으로 켜고 끈다. 역광은 점광원을 직접 둔다.
        snow = [0.9, 0.92, 0.95, 1]
        s.prop("Snow plate", (9 * spacing, -0.05, 0), (9, 0.1, 6), "CubeMesh", material("BL_SnowPlate", METAL_TEMPLATE, [0.03, 0.03, 0.035, 1], 0.9, 0.0), content, cast=False)
        for i, (label, model, extra) in enumerate((("Snow DefaultLit", 0, ()), ("Snow Subsurface", 3, (parameter("SubsurfaceColor", [0.55, 0.75, 1.0]), parameter("SubsurfaceStrength", [1.5], max_value=4.0))))):
            mat = material(f"BL_Snow_{i}", METAL_TEMPLATE, snow, 0.7, 0.0, model, extra)
            sphere(9, f"{label} sphere", -2.0 + i * 4.0, 0, mat, label)
            s.prop(f"{label} mound", (9 * spacing - 2.0 + i * 4.0, 0.25, 2.2), (2.4, 0.7, 1.6), "SphereMesh", mat, content)
        s.label("MA-S9  Snow (SSSS on/off)", (9 * spacing, 4.6, 0), 32)
    if 10 in sections:
        s.label("MA-S10  Skinned character (place imported model here)", (10 * spacing, 4.6, 0), 32)
    if 11 in sections:
        s.label("MA-S11  Skin SSS (place head model here, Subsurface skin material)", (11 * spacing, 4.6, 0), 32)
    if 12 in sections:
        # S12 천: Cloth 구 4개. BL_FabricSet_0~3의 BaseColor/Normal 텍스처를 사용자가 채운다(면, 데님, 벨벳, 실크 등).
        for i in range(4):
            mat = material(f"BL_FabricSet_{i}", METAL_TEMPLATE, [0.8, 0.12, 0.1, 1], 0.8, 0.0, 5, (parameter("SheenColor", [0.35, 0.2, 0.2]),))
            s.prop(f"Fabric set {i}", (12 * spacing - 2.7 + i * 1.8, 0.75, 0), (1.4, 1.4, 1.4), "SphereMesh", mat, content, label=f"Fabric {i}")
        s.label("MA-S12  Fabric set (fill BL_FabricSet_0..3 textures)", (12 * spacing, 4.6, 0), 32)


def append_material_extras(sections):
    """--append: 기존 BL_Material 씬 파일은 그대로 두고 S10~S12 엔티티·샷만 덧붙인다(같은 이름이 이미 있으면 건너뛴다)."""
    global KEEP_EXISTING_MATERIALS
    KEEP_EXISTING_MATERIALS = True
    path = LAB / "BL_Material.bamscene.json"
    doc = load_json(path)
    entities = doc["Scene"]["Entities"]
    def name_of(e):
        return next((c["Data"].get("name") for c in e["Components"] if c["Type"] == "Engine::NameComponent"), None)

    existing = {name_of(e) for e in entities}
    sections = [n for n in sections if f"Shot_MA-S{n}" not in existing and not any(x and x.startswith(f"Label MA-S{n} ") for x in existing)]
    if not sections:
        print("이미 모두 있습니다. 건너뜁니다.")
        return
    named = {name_of(e): e["Id"] for e in entities}
    s = Scene("BL_Material")
    s.entities, s.next_id = entities, max(e["Id"] for e in entities) + 1
    s.canvas, s.canvas3d = named.get("Labels", 0), named.get("Labels3D", 0)
    before = len(entities)
    material_extras(s, named["Material Stands"], 24, sections)
    shots = named["Shots"]
    for shot, position, pitch, yaw, _ in EXTRA_SHOTS:
        if int(shot.split("S")[-1]) not in sections:
            continue
        camera = {"Type": "Engine::CameraComponent", "Data": {"AspectRatio": 1.7777777910232544, "CameraType": 0, "FOV": 60, "FarPlane": 1000,
                                                              "IsMainCamera": False, "NearPlane": 0.1, "OrthographicSize": 10}}
        s.add(f"Shot_{shot}", [camera, xform(position, pitch=pitch, yaw=yaw)], shots)
    known = {r["AssetKey"] for r in doc["Scene"]["ResourceReferences"]}
    doc["Scene"]["ResourceReferences"] += [{"AssetKey": k, "AssetPath": k} for k in sorted(s.refs - known)]
    write_json(path, doc)
    print(f"덧붙임: 엔티티 {len(entities) - before}개")


KEEP_EXISTING_MATERIALS = False


def build_material():
    s = Scene("BL_Material")
    s.environment()
    spacing = 24  # 섹션 간격(m). 샷마다 한 섹션만 보이게 한다.
    content = s.add("Material Stands", [xform((0, 0, 0))])
    white = [0.8, 0.8, 0.8, 1]
    red = [0.8, 0.12, 0.1, 1]

    def sphere(section, name, x, z, mat, label=None):
        s.prop(name, (section * spacing + x, 0.75, z), (1.4, 1.4, 1.4), "SphereMesh", mat, content, label=label)

    # S0: 거칠기 6단계 × 금속 0/1
    for row, metallic in enumerate((0.0, 1.0)):
        for col, roughness in enumerate((0.04, 0.1, 0.2, 0.3, 0.45, 0.6)):
            mat = material(f"BL_PBR_M{int(metallic)}_R{int(roughness * 100):02d}", METAL_TEMPLATE, [0.9, 0.85, 0.8, 1] if metallic else white,
                           roughness, metallic)
            sphere(0, f"PBR m={metallic} r={roughness}", -4.5 + col * 1.8, row * 2.0, mat, f"m{int(metallic)} r{roughness}")

    # S1: 셰이딩 모델 (MaterialInterface.h EShadingModel). 모델 차이가 보이도록 일부는 기본 층을 바꾼다:
    # ClearCoat는 금속 베이스(자동차 도장, 코트 F0가 0.04라 비금속 위에서는 작은 점만 남는다), Cloth는 거친 천, Subsurface는 약간 거칠게.
    MODEL_ROUGHNESS = {"Aniso+0.8": 0.35, "Aniso-0.8": 0.35, "Cloth": 0.8, "Subsurface": 0.6}
    MODEL_METALLIC = {"Aniso+0.8": 1.0, "Aniso-0.8": 1.0, "ClearCoat": 1.0}
    models = [
        ("DefaultLit", 0, ()), ("ClearCoat", 4, (parameter("ClearCoat", [1.0]), parameter("ClearCoatRoughness", [0.03]))),
        ("Cloth", 5, (parameter("SheenColor", [0.35, 0.2, 0.2]),)),
        ("Aniso+0.8", 6, (parameter("Anisotropy", [0.8], min_value=-1.0),)),
        ("Aniso-0.8", 6, (parameter("Anisotropy", [-0.8], min_value=-1.0),)),
        ("Subsurface", 3, (parameter("SubsurfaceColor", [1.0, 0.2, 0.1]), parameter("SubsurfaceStrength", [1.0], max_value=4.0))), ("Toon", 2, ()),
    ]
    for i, (label, model, extra) in enumerate(models):
        mat = material(f"BL_Model_{label.replace('+', 'P').replace('-', 'N')}", METAL_TEMPLATE, red if model != 6 else [0.95, 0.93, 0.88, 1],
                       MODEL_ROUGHNESS.get(label, 0.5), MODEL_METALLIC.get(label, 0.0), model, extra)
        sphere(1, f"Model {label}", -5.4 + i * 1.8, 0, mat, label)

    # S2: 노멀·시차. 사용자가 만든 인스턴스(BL_DefaultMaterial, BL_ParallaxMaterial; 같은 브릭 텍스처, 시차 쪽만 높이 맵)를 쓴다.
    # 시차는 비스듬히 볼 때만 보이므로 큐브를 돌려 둔다. ParallaxDepth는 인스턴스에서 0.06~0.1로 올린다(기본 0.02는 미미하다).
    for i, key in enumerate(("BL_DefaultMaterial", "BL_ParallaxMaterial")):
        s.prop(f"Normal/Parallax {key}", (2 * spacing - 1.8 + i * 3.6, 1.0, 0), (2, 2, 2), "CubeMesh",
               f"{LAB_URI}/Materials/{key}.bammatinst.json", content, label=key.replace("BL_", "").replace("Material", ""), yaw=35)

    # S3: 투명·유리 (엔진 기본 재질) 뒤에 색 기둥
    for i, color in enumerate(([0.85, 0.1, 0.08, 1], [0.9, 0.75, 0.1, 1], [0.1, 0.25, 0.9, 1])):
        mat = material(f"BL_Backdrop_{i}", METAL_TEMPLATE, color, 0.6, 0.0)
        s.prop(f"Backdrop {i}", (3 * spacing - 1.0 + i, 1.0, 2.5), (0.5, 2.0, 0.5), "CubeMesh", mat, content)
    for i, (name, uri) in enumerate((("Glass", "Engine://Material/GlassMaterial.bammat.json"), ("Transparent", transparent_material()))):
        s.prop(f"Transparent {name}", (3 * spacing - 1.5 + i * 3.0, 0.8, 0), (1.4, 1.4, 1.4), "SphereMesh", uri, content,
               cast=False, label=name)

    # S4: Masked (ReflectionLab 컷아웃 텍스처에 의존한다. Project://Texture/ReflectionLab/Cutout.png가 없으면 보이지 않는다)
    mat = material("BL_Masked", RL / "RL_Cutout.bammat.json")
    s.prop("Masked plate", (4 * spacing, 1.2, 0), (2.4, 2.4, 0.05), "CubeMesh", mat, content)

    # S5: 발광 세기 1·4·16
    for i, intensity in enumerate((1.0, 4.0, 16.0)):
        template = load_json(RL / "RL_Emissive.bammat.json")
        size = len(next(p for p in template["m_Parameters"] if p["Key"] == "EmissiveColor")["Value"]["data"]) // 4
        value = [1.0 * intensity, 0.4 * intensity, 0.1 * intensity, 1.0][:size]
        mat = material(f"BL_Emissive_{int(intensity)}", RL / "RL_Emissive.bammat.json", extra=(parameter("EmissiveColor", value, True, 100.0),))
        sphere(5, f"Emissive x{intensity}", -1.8 + i * 1.8, 0, mat, f"x{int(intensity)}")

    material_extras(s, content, spacing)

    for i, title in enumerate(("PBR grid (rows: metal 0/1, cols: roughness)", "Shading models", "Normal / Parallax", "Transparent",
                               "Masked", "Emissive")):
        s.label(f"MA-S{i}  {title}", (i * spacing, 4.6, 0), 32)
    s.shot_cameras([(f"MA-S{i}", (i * spacing, 2.6, -8.5), 8, 0, "D1") for i in (0, 1, 3, 4, 5, 8, 9, 10, 11, 12)] +
                   [("MA-S2", (2 * spacing, 2.2, -6.5), 14, 0, "D1 시차는 비스듬히(큐브 yaw 35)")])
    return s


# ── BL_Water ──────────────────────────────────────────────

def build_water():
    s = Scene("BL_Water")
    # 지면이 수면(y=0)과 겹치면 바다가 가려진다. 해안 상자(-7)·수중 볼륨(-8) 아래로 내린다.
    s.environment(ground_y=-9.0, dynamic_ibl=True)  # 새 물 경로의 반사 하늘(계획 3.1). 물속 매질은 대기 효과가 꺼져 있어도 그린다(3.13)
    content = s.add("Water Stands", [xform((0, 0, 0))])
    ocean = "Engine://Material/OceanMaterial.bammat.json"
    spacing = 160

    # 섹션 0: 바다 + 해안(기울인 큰 상자가 수면 y=0을 가른다). 파도 시각 고정.
    # 수면은 모두 그림자를 드리우지 않는다. 물속 감쇠는 물 셰이더가 햇빛 내려오는 길까지 계산하므로(계획 3.8절) 수면 그림자는 이중 감쇠다.
    s.prop("Ocean", (0, 0, 0), (100, 1, 100), "PlaneMesh", ocean, content, cast=False, custom=(0, 0, 0, -OCEAN_FIXED_TIME))
    s.prop("Shore slope", (0, -3.0, 30), (60, 8, 40), "CubeMesh", "Engine://Material/DefaultMaterial.bammat.json", content, pitch=-7)

    # 섹션 1: 굴절 수조. 바닥 체커는 DefaultChecker 텍스처를 쓴 재질.
    checker = material("BL_BasinChecker", RL / "RL_Checker.bammat.json", texture="Engine://Texture/DefaultChecker.png")
    s.prop("Basin floor", (spacing, -2.0, 0), (16, 1, 16), "PlaneMesh", checker, content)
    s.prop("Basin water", (spacing, 0, 0), (16, 1, 16), "PlaneMesh", ocean, content, cast=False, custom=(0, 0, 0, -OCEAN_FIXED_TIME))

    # 섹션 2: 수면 3종. 평평한 수면·파도 수면은 렌더 시간이 고정되지 않는다(Docs 3.2절).
    for i, (key, mesh_key, custom) in enumerate((("OceanMaterial", "PlaneMesh", (0, 0, 0, -OCEAN_FIXED_TIME)),
                                                  ("WaterMaterial", "PlaneMesh", None), ("WaveMaterial", "WaterGridMesh", None),
                                                  ("OceanSurfaceMaterial", "PlaneMesh", (0, 0, 0, -OCEAN_FIXED_TIME)),
                                                  ("WaterSurfaceMaterial", "PlaneMesh", None))):
        s.prop(f"Surface {key}", (2 * spacing + (i - 1) * 22, 0, 0), (10, 1, 10) if mesh_key == "PlaneMesh" else (1, 1, 1),
               mesh_key, f"Engine://Material/{key}.bammat.json", content, cast=False, custom=custom)

    # 새 물 경로 수면은 WaterGridMesh(10 m, 64분할) 타일로 깐다. PlaneMesh는 꼭짓점 4개라 파도 변위가 없어
    # 해안선이 직선이 되고 부력 물체가 평평한 수면과 어긋난다(계획 3.11절). 부력은 메시가 아니라 BuoyancyComponent 수면을 읽는다.
    def water_grid(name, center, size, material, custom=None, tile=20.0):
        count = max(1, round(size / tile))
        tile = size / count
        group = s.add(name, [xform(center)], content)
        for ix in range(count):
            for iz in range(count):
                offset = ((ix - (count - 1) / 2) * tile, 0, (iz - (count - 1) / 2) * tile)
                s.prop(f"{name} {ix}-{iz}", offset, (tile / 10, 1, tile / 10), "WaterGridMesh", material, group, cast=False, custom=custom)

    # 섹션 3·4: 새 물 경로(WaterRenderingRebuildPlan R1). 섹션 0·1과 같은 배치에 머티리얼만 바꿔 나란히 비교한다.
    new_ocean = "Engine://Material/OceanSurfaceMaterial.bammat.json"
    water_grid("New Ocean", (3 * spacing, 0, 0), 100, new_ocean, custom=(0, 0, 0, -OCEAN_FIXED_TIME))
    s.prop("New Shore slope", (3 * spacing, -3.0, 30), (60, 8, 40), "CubeMesh", "Engine://Material/DefaultMaterial.bammat.json",
           content, pitch=-7)
    s.prop("New Basin floor", (4 * spacing, -2.0, 0), (16, 1, 16), "PlaneMesh", checker, content)
    water_grid("New Basin water", (4 * spacing, 0, 0), 16, "Engine://Material/WaterSurfaceMaterial.bammat.json")

    # 섹션 5: 부력 확인(R2 완료 기준). 부력은 실제 시각으로 파도를 계산하므로 이 바다는 파도 시각을 고정하지 않는다. PIE에서 본다.
    water_grid("Live Ocean", (5 * spacing, 0, 0), 100, new_ocean)
    # PhysicsSystem은 부모가 있는 강체를 적분하지 않으므로 부력 물체는 루트에 둔다. 잠김 비율 = 질량 / (1000 × 부피).
    for i, (name, scale, mass) in enumerate((("Buoy 25%", (1, 1, 1), 250), ("Buoy 50%", (1, 1, 1), 500),
                                             ("Buoy 80%", (1, 1, 1), 800), ("Buoy raft 50%", (3, 0.4, 1.5), 900))):
        body = {"AngularDamping": 0, "AngularVelocity": [0, 0, 0], "BodyType": 1, "CCDMotionThreshold": 0.25, "FreezeRotation": False,
                "GravityScale": 1, "LinearDamping": 0, "LinearVelocity": [0, 0, 0], "Mass": mass, "UseCCD": False}
        # 상하 진동 감쇠비 약 0.25: c = 2·0.25·√(k·m), k = ρ·g·수선면적. 기본값 50은 감쇠비 0.01이라 수십 초 동안 튄다.
        drag = round(0.5 * math.sqrt(1000 * 9.81 * scale[0] * scale[2] * mass))
        buoyancy = {"AngularDrag": 20, "BodyVolume": round(scale[0] * scale[1] * scale[2], 4), "Enabled": True, "FluidDensity": 1000,
                    "LinearDrag": drag, "PontoonHalfExtents": [0.5, 0.5, 0.5], "PontoonRadius": 0.25, "UseOceanWaves": True,
                    "WaterLevel": 0}
        mesh_data = {"castShadow": True, "materialHandle": handle("Engine://Material/DefaultMaterial.bammat.json"),
                     "meshHandle": handle("CubeMesh")}
        s.add(name, [{"Type": "Engine::RigidBodyComponent", "Data": body}, {"Type": "Engine::BuoyancyComponent", "Data": buoyancy},
                     {"Type": "Engine::StaticMeshRendererComponent", "Data": mesh_data}, UNIT_BOX_COLLIDER,
                     xform((5 * spacing + (i - 1.5) * 4, 1.5, 0), scale)])

    # 섹션 6·7: WaterBodyComponent 수체(R6a). 파도는 BodyType 기준이라 바다 수체에는 평면 VS 머티리얼, 호수에는 파도 VS 머티리얼을
    # 일부러 끼운다(바다는 출렁이고 호수는 평평해야 한다). 강은 스플라인 리본이고 흐름(정점 색)을 따라 잔물결·거품이 흐른다.
    flat_water, wave_water = "Engine://Material/WaterSurfaceMaterial.bammat.json", new_ocean
    s.refs.update({flat_water, wave_water})

    def water_body(name, position, body_type, water_material, extent=(40, 40), subdivisions=48, extra=(), volume_depth=0):
        data = {"BodyType": body_type, "Extent": list(extent), "FlowSpeed": 1.5, "InitialWaterDepth": 0.4, "IsEnabled": True,
                "RiverWidth": 12, "Subdivisions": subdivisions, "UseOceanWaves": body_type == 2, "VolumeDepth": volume_depth,
                "WaterMaterial": handle(water_material), "WaterSourceOffset": [0, 0], "WaterSourceRate": 0}
        s.add(name, [{"Type": "Engine::WaterBodyComponent", "Data": data}, *extra, xform(position)], content)

    river_points = [(0, 0, -45), (7, 0, -20), (-6, 0, 5), (5, 0, 30), (0, 0, 50)]
    spline = {"Type": "Engine::SplineComponent",
              "Data": {"Closed": False, "Points": [{"Position": list(p), "RollDegrees": 0} for p in river_points]}}
    # 닫힌 볼륨(R6b): 옆면이 바닥(강 -1.5 m, 호수 -2 m)보다 조금 깊게 내려가 바닥 아래로 묻힌다. 바다 수체는 0(옆면 없음, 기본값 확인).
    water_body("River body", (6 * spacing, 0, 0), 0, flat_water, subdivisions=72, extra=(spline,), volume_depth=2.0)
    s.prop("River bed", (6 * spacing, -1.5, 0), (40, 1, 110), "PlaneMesh", checker, content)
    water_body("Ocean body (flat VS material)", (7 * spacing, 0, 0), 2, flat_water, extent=(80, 80), subdivisions=128)
    water_body("Lake body (wave VS material)", (7 * spacing + 70, 0, 0), 1, wave_water, extent=(30, 30), volume_depth=2.5)
    # 바닥을 수면보다 넓게 깐다. 같은 크기면 가장자리 수면 너머 시선이 바닥을 지나쳐 깊은 지면(-9 m)을 보며 어두운 띠가 된다.
    s.prop("Lake floor", (7 * spacing + 70, -2.0, 0), (60, 1, 60), "PlaneMesh", checker, content)

    # 수중 감쇠 볼륨: 섹션 0 수면 아래
    s.add("Underwater Volume", [{"Type": "Engine::UnderwaterVolumeComponent",
                                 "Data": {"IsEnabled": True, "HalfExtents": [50, 4, 50], "Density": 0.36,
                                          "ScatterColor": [0.022, 0.17, 0.25]}}, xform((0, -4.0, 0))], content)

    for text, pos in (("WT-S0/S1/S3/S4  Ocean + shore (wave time fixed)", (0, 6, 0)), ("WT-S2  Refraction basin", (spacing, 4, 0)),
                      ("WT-S5  Ocean | Water | Wave | New ocean | New flat (oceans time-fixed)", (2 * spacing + 22, 6, 0)),
                      ("Ocean", (2 * spacing - 22, 2, 0)), ("Water (flat)", (2 * spacing, 2, 0)), ("Wave grid", (2 * spacing + 22, 2, 0)),
                      ("New ocean", (2 * spacing + 44, 2, 0)), ("New flat", (2 * spacing + 66, 2, 0)),
                      ("WT-N0/N1/N3/N4  New ocean + shore (R1)", (3 * spacing, 6, 0)), ("WT-N2  New basin (R1)", (4 * spacing, 4, 0)),
                      ("WT-B0  Buoyancy, live waves (PIE)", (5 * spacing, 5, 0)),
                      ("WT-W0/W1  River body (flow)", (6 * spacing, 5, -45)),
                      ("WT-W2  Ocean body: flat-VS material, waves by BodyType", (7 * spacing, 6, -40)),
                      ("WT-W3  Lake body: wave-VS material, flat by BodyType", (7 * spacing + 70, 4, -15))):
        s.label(text, pos, 30 if text.startswith("WT") else 24)
    s.shot_cameras([
        ("WT-S0", (0, 6, -45), 12, 0, "D1 개관"), ("WT-S1", (0, 3, 8), 14, 0, "D1 해안선"),
        ("WT-S2", (spacing, 6, -9), 35, 0, "D1 굴절 수조"), ("WT-S3", (0, 0.8, -30), 2, 0, "D1 낮은 각도 프레넬"),
        ("WT-S4", (0, 3, -30), 6, 0, "D2 태양 반짝임"), ("WT-S5", (2 * spacing + 22, 14, -40), 20, 0, "D1 수면 5종(기존 3 + 새 2)"),
        ("WT-S6", (0, -1.5, -20), -8, 0, "D1 수중"),
        # 새 물 경로: 같은 번호의 WT-S 샷과 x만 다르다.
        ("WT-N0", (3 * spacing, 6, -45), 12, 0, "R1 개관"), ("WT-N1", (3 * spacing, 3, 8), 14, 0, "R1 해안선"),
        ("WT-N2", (4 * spacing, 6, -9), 35, 0, "R1 굴절 수조"), ("WT-N3", (3 * spacing, 0.8, -30), 2, 0, "R1 낮은 각도 프레넬"),
        ("WT-N4", (3 * spacing, 3, -30), 6, 0, "R1 태양 반짝임"),
        ("WT-U0", (3 * spacing, -3, -30), -35, 0, "R4a 물속에서 올려다본 스넬 창(약 97° 원 안에 하늘, 밖은 전반사)"),
        ("WT-U1", (3 * spacing, -1.5, -30), -6, 0, "R4a 물속 수평 시선: 수면 아래쪽 전반사 띠와 해안 경사면"),
        # 수면선은 수면이 근평면(수 cm)을 가를 때만 보여, 파도 높이를 맞출 수 없는 바다 대신 평평한 수조 수면 높이에 둔다.
        ("WT-U2", (4 * spacing, 0, -6), 0, 0, "R4b 수조 수면 높이 카메라: 화면 가운데 수면선 위는 물 위, 아래는 물속 매질"),
        ("WT-B0", (5 * spacing, 2.5, -10), 10, 0, "부력: PIE에서 상자가 수면을 따라 움직임(파도 시각 고정 안 함)"),
        # R6a 수체: 파도 시각을 고정하지 않으므로(수체 CustomData 없음) 움직임은 PIE나 연속 캡처로 본다.
        ("WT-W0", (6 * spacing, 8, -60), 18, 0, "R6a 강 수체: 잔물결·무늬가 스플라인 흐름 방향으로 흐름(굽은 곳에서 끊김·늘어짐 확인)"),
        ("WT-W1", (6 * spacing + 3, -0.7, -32), -4, 0, "R6a 강 물속: 수체 판정으로 물속 매질·수면선, 정지 수면 = WaterQuery 강 높이"),
        ("WT-W2", (7 * spacing, 6, -60), 10, 0, "R6a 바다 수체(평면 VS 머티리얼): BodyType Ocean이라 파도가 있어야 함"),
        ("WT-W3", (7 * spacing + 70, 5, -25), 20, 0, "R6a 호수 수체(파도 VS 머티리얼): BodyType Lake라 평평해야 함"),
    ])
    return s


# ── BL_WaterWake ──────────────────────────────────────────

def build_wake():
    """물체 항적 시험(WaterRenderingRebuildPlan 3.19 B1). 파도 없는 호수 수체 위로 부력 상자가 미끄러진다. PIE에서 본다."""
    s = Scene("BL_WaterWake")
    # 수면 굴곡은 하늘 반사의 대비로 보인다. 바닥이 얕고 밝으면 투과가 반사를 덮어 항적(높이 1~2 cm)이 안 보이므로 20 m 깊이로 둔다.
    s.environment(ground_y=-25.0, dynamic_ibl=True)
    content = s.add("Wake Stand", [xform((0, 0, 0))])
    checker = material("BL_BasinChecker", RL / "RL_Checker.bammat.json", texture="Engine://Texture/DefaultChecker.png")
    flat_water = "Engine://Material/WaterSurfaceMaterial.bammat.json"
    s.refs.add(flat_water)
    # BodyType 1(호수) + UseOceanWaves 끔: 렌더·WaterQuery 모두 파도 0. 정점 간격 140/256 ≈ 0.55 m(1.5 m/s 켈빈 파장 1.4 m까지 변위가 보인다).
    lake = {"BodyType": 1, "Extent": [140, 140], "FlowSpeed": 0, "InitialWaterDepth": 0.4, "IsEnabled": True, "RiverWidth": 12,
            "Subdivisions": 256, "UseOceanWaves": False, "VolumeDepth": 20.5, "WaterMaterial": handle(flat_water),
            "WaterSourceOffset": [0, 0], "WaterSourceRate": 0}
    s.add("Calm lake", [{"Type": "Engine::WaterBodyComponent", "Data": lake}, xform((0, 0, 0))], content)
    # 호수도 바람 스펙트럼의 잔물결 노멀을 받는다. 기본 풍속 10 m/s의 잔물결 기울기(약 0.2)가 항적 기울기(수 %)를 덮으므로 최소 풍속으로 둔다.
    calm = {"Choppiness": 0.6, "DirectionalSpread": 0.5, "FetchKm": 1, "IsEnabled": True, "WaveCount": 12, "WindDirection": [0.8, 0.6],
            "WindSpeed": 0.5}
    s.add("Calm wind", [{"Type": "Engine::OceanWavesComponent", "Data": calm}, xform((0, 0, 0))], content)
    s.prop("Lake floor", (0, -20.0, 0), (160, 1, 160), "PlaneMesh", checker, content)

    # 배 모양 상자 3 × 0.6 × 1.2 m, 질량 864 kg = 잠긴 비율 0.4(흘수 0.24 m). 폰툰은 선형 잠김이라 평형 중심 높이가
    # 0.3 − 0.24 = 0.06 m다. 그 높이에서 시작해야 상하 진동(감쇠비 약 0.01)이 링 파를 만들지 않는다.
    # LinearDrag 30: 수평 속도 시간 상수 = 864 / (30 × 0.4) ≈ 72초라 30초 뒤에도 3 m/s 배가 2 m/s 이상이다(100이면 14초에 1.2 m/s로 떨어져
    # 거품·항적이 금방 약해졌다, 2026-12-16 MCP 확인). 3 m/s 배는 30초에 약 75 m를 가므로 호수(x ±70) 안에서 끝난다.
    # 0초에 속도를 바로 주므로 출발점에서 큰 동심원(출발 충격파)이 퍼진다. 배가 앞질러 나가므로 출발 5초 뒤부터 배 뒤를 본다.
    # 멈춘 배는 상하 감쇠가 임계의 약 1%라 작은 흔들림도 링을 낸다. 다른 배의 파와 섞이지 않게 떨어뜨려 둔다.
    # 루트에 둔다(PhysicsSystem은 부모가 있는 강체를 적분하지 않는다).
    scale, mass = (3, 0.6, 1.2), 864
    for name, position, speed in (("Boat 3 m/s", (-55, 0.06, -15), 3.0), ("Boat 1.5 m/s", (-55, 0.06, 15), 1.5),
                                  ("Still boat (no foam)", (40, 0.06, 50), 0.0)):
        body = {"AngularDamping": 2, "AngularVelocity": [0, 0, 0], "BodyType": 1, "CCDMotionThreshold": 0.25, "FreezeRotation": False,
                "GravityScale": 1, "LinearDamping": 0, "LinearVelocity": [speed, 0, 0], "Mass": mass, "UseCCD": False}
        buoyancy = {"AngularDrag": 20, "BodyVolume": round(scale[0] * scale[1] * scale[2], 4), "Enabled": True, "FluidDensity": 1000,
                    "LinearDrag": 30, "PontoonHalfExtents": [0.5, 0.5, 0.5], "PontoonRadius": 0.15, "UseOceanWaves": False,
                    "WaterLevel": 0}
        mesh_data = {"castShadow": True, "materialHandle": handle("Engine://Material/DefaultMaterial.bammat.json"),
                     "meshHandle": handle("CubeMesh")}
        s.add(name, [{"Type": "Engine::RigidBodyComponent", "Data": body}, {"Type": "Engine::BuoyancyComponent", "Data": buoyancy},
                     {"Type": "Engine::StaticMeshRendererComponent", "Data": mesh_data}, UNIT_BOX_COLLIDER, xform(position, scale)])

    for text, pos in (("WK-0  Boat 3 m/s (Kelvin wavelength 5.8 m)", (-55, 3, -15)), ("WK-1  Boat 1.5 m/s (1.4 m)", (-55, 3, 15)),
                      ("WK-2  Still boat: no wake foam", (40, 3, 50))):
        s.label(text, pos, 26)
    s.shot_cameras([
        ("WK-S0", (-30, 18, -50), 25, 0, "개관: 두 배가 +X로 미끄러지며 뒤로 약 19.5° V자 잔물결(반사·굴곡). D2로 바꾸면 반짝임으로 더 잘 보인다"),
        ("WK-S1", (-40, 3, -30), 6, 0, "낮은 각도: 하늘 반사가 휘는 V자 무늬, 뱃머리 수면 솟음"),
    ])
    return s


# ── BL_Terrain ────────────────────────────────────────────

def build_terrain():
    s = Scene("BL_Terrain")
    s.environment()
    layers = []
    for i in range(8):  # 레이어 에셋 8개: 서로 다른 타일링·거칠기·금속. 알베도는 임시로 DefaultChecker(자작 텍스처로 교체 필요)
        uri = f"{LAB_URI}/Layers/BL_Layer_{i}.bamterrainlayer.json"
        write_json(LAB / "Layers" / f"BL_Layer_{i}.bamterrainlayer.json", {
            "AssetHeader": {"MagicNumber": 6072351289621954882, "ResourceType": 19, "Version": 0}, "m_Key": uri, "m_Path": uri,
            "m_ResourceType": 19,
            "m_Settings": {"Albedo": handle("Engine://Texture/DefaultChecker.png"), "NavCost": 1.0, "Roughness": 0.5 + 0.06 * i,
                           "SurfaceType": "Default", "Tiling": 4.0 + 3.0 * i, "UseStochasticTiling": i == 7, "UseTriplanar": i == 6,
                           "Walkable": True}})
        layers.append({"Layer": handle(uri)})
    group = s.add("Terrain Tiles", [xform((0, 0, 0))])
    for tx in range(2):
        for tz in range(2):
            data = {"ChunkCountPerAxis": 4, "DataPath": f"{LAB_URI}/BL_Terrain_{tx}_{tz}.bamterrain", "EnableChunkLOD": True,
                    "FoliageLayers": [], "HeightBlendContrast": 0.25, "IsTilePinned": True, "LOD0Distance": 80, "LOD1Distance": 180,
                    "LOD2Distance": 350, "LODHysteresis": 8, "Layers": layers, "Length": 128, "MacroBlendEndDistance": 140,
                    "MacroBlendStartDistance": 40, "MacroBlendStrength": 0.5, "MacroTilingScale": 0.2, "MaxHeight": 30,
                    "ProxyLodDistance": 0, "RecoveryDataPath": "", "Resolution": 128, "StreamingLoadDistance": 0,
                    "TerrainMaterial": handle("Engine://Material/TerrainMaterial.bammat.json"), "TileStreamingDistance": 0,
                    "TileX": tx, "TileZ": tz, "Width": 128}
            s.add(f"Tile {tx},{tz}", [{"Type": "Engine::TerrainComponent", "Data": data}, xform((tx * 128, 0, tz * 128))], group)
    for tx in range(2):
        for tz in range(2):
            s.label(f"Tile {tx},{tz}", (tx * 128 + 64, 12, tz * 128 + 64), 28)
    s.refs.add("Engine://Material/TerrainMaterial.bammat.json")
    s.refs.update(layer["Layer"]["AssetKey"] for layer in layers)
    s.shot_cameras([
        ("LS-S0", (128, 40, -40), 18, 0, "D1 개관"), ("LS-S1", (128, 4, 100), 12, 0, "D1 타일 경계 접사"),
        ("LS-S2", (60, 6, 60), 25, 0, "D1 레이어 블렌딩"), ("LS-S3", (20, 8, -20), 3, 40, "D1 원경 LOD"),
        ("LS-S4", (190, 5, 60), 20, 0, "D1 젖음 0·0.5·1"), ("LS-S5", (128, 5, 60), 10, 0, "D2 저각도"),
        ("LS-S6", (80, 12, 90), 15, 30, "D1 절벽 Triplanar"), ("LS-S7", (200, 4, 40), 25, 0, "D1 확률적 타일링"),
    ])
    return s


def write_readme(scenes):
    lines = ["# BaselineLab: 렌더링 기준선 비교 씬", "",
             "`Tools/Scripts/generate_baseline_lab.py`가 만든다(설계: `Docs/RenderingBaselineScenes.md`). 다시 실행하면 덮어쓴다.", "",
             "## 촬영 전 확인", "",
             "- 조명 프리셋은 `Environment/Preset_D1·D2·D3` 중 **하나만** Active다. 바꾼 뒤 TAA 누적 프레임을 기다린다.",
             "- BL_Terrain은 높이·스플랫이 비어 있다(평지). 에디터에서 조각·페인트하고 저장하면 `BL_Terrain_x_z.bamterrain`이 이 폴더에 생긴다.",
             "- 레이어 알베도는 DefaultChecker 임시값이다. 자작 텍스처로 바꿔야 LS-02가 의미 있다.",
             "- BL_Water: 바다만 파도 시각이 고정된다. 평평한 수면·파도 수면은 시간 고정 수단이 생기기 전까지 정지 비교 불가.",
             "- BL_Material의 MA-S6(그래프 재질)·MA-S7(스킨드)은 비어 있다. ShaderGraphLab 재질을 컴파일해 옮기거나 Fox를 추가한다.",
             "- 라벨은 두 벌이다. `Labels`(UI 글자, 화면 크기 고정, `UIWorldAnchorComponent`)와 `Labels3D`(`WorldTextComponent`, 월드의 빌보드 글자, 가려짐·원근, 기본 꺼짐). 촬영 전에 둘 다 끈다.",
             "- 카메라 값은 초기값이다. Game View에서 구도를 맞춘 뒤 `SHOTS`와 Docs 4절 표에 기록한다.", ""]
    for scene in scenes:
        lines += [f"## {scene.name}", "", "| 샷 | 위치 | pitch | yaw | 조건 |", "| --- | --- | --- | --- | --- |"]
        lines += [f"| {sid} | {pos} | {pitch} | {yaw} | {note} |" for sid, pos, pitch, yaw, note in scene.shots]
        lines.append("")
    (LAB / "README.md").write_text("\n".join(lines), encoding="utf-8")


def main():
    if "--wake" in sys.argv:
        global KEEP_EXISTING_MATERIALS
        KEEP_EXISTING_MATERIALS = True  # BL_Water와 같은 체커 재질을 덮어쓰지 않는다
        scene = build_wake()
        print(f"Wrote {scene.name}: {scene.save()} entities, {len(scene.shots)} shots")
        return
    if "--append" in sys.argv:  # 기존 씬·재질 유지, 지정한 구역(기본 6 7 8 9)만 추가. 예: --append 10 11
        nums = [int(a) for a in sys.argv if a.isdigit()]
        append_material_extras(nums or [6, 7, 8, 9])
        return
    scenes = [build_material(), build_water(), build_terrain()]
    for scene in scenes:
        print(f"Wrote {scene.name}: {scene.save()} entities, {len(scene.shots)} shots")
    write_readme(scenes)


if __name__ == "__main__":
    main()
