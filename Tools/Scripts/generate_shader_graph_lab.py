"""셰이더 그래프 G9~G13 확인용 랩(Assets/Samples/ShaderGraphLab)을 만든다.

  python Tools/Scripts/generate_shader_graph_lab.py

- 씬: ShaderGraphLab.bamscene.json. 카메라·지면·하늘·조명은 Assets/Scenes/DXRShadowLab.bamscene.json에서 가져온다.
- 그래프 머티리얼(Graphs/, Materials/ML_*)은 셰이더가 비어 있다. 에디터에서 머티리얼을 열어 컴파일·저장해야 그려진다(README.md).
- 다시 실행하면 같은 파일을 덮어쓴다.
"""
import json
import math
import struct
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
LAB = ROOT / "Assets" / "Samples" / "ShaderGraphLab"
LAB_URI = "Project://Samples/ShaderGraphLab"
BASE_SCENE = ROOT / "Assets" / "Scenes" / "DXRShadowLab.bamscene.json"
METAL_TEMPLATE = ROOT / "Assets" / "Material" / "ReflectionLab" / "RL_Metal_R020.bammat.json"

# 엔진 열거형 저장값(MaterialInterface.h, RenderPassTypes.h)
PASS_GEOMETRY, PASS_FORWARD_TRANSPARENT, PASS_POST_PROCESS = 1, 5, 6
BLEND_OPAQUE, BLEND_ALPHA = 1, 2
DOMAIN_SURFACE, DOMAIN_DECAL, DOMAIN_POST_PROCESS = 0, 2, 3
MODEL_ANISOTROPIC, MODEL_PROJECT8 = 6, 8


def load_json(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def write_json(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(data, indent=4, ensure_ascii=False) + "\n", encoding="utf-8")


# ── 머티리얼 ──────────────────────────────────────────────

def float_bytes(values):
    return list(struct.pack(f"<{len(values)}f", *values))


def parameter(key, values, is_color=False, max_value=1.0, min_value=0.0):
    data = float_bytes(values)
    kind = {1: 0, 2: 1, 3: 2, 4: 3}[len(values)]  # EMaterialParameterType: Float, Float2, Float3, Float4
    return {"Key": key, "Value": {"data": data, "defaultValue": data, "displayNameKey": "", "isColor": is_color,
                                  "maxValue": max_value, "minValue": min_value, "offset": 0, "type": kind}}


def surface_parameters(base_color, roughness, metallic, extra=()):
    return [parameter("BaseColor", base_color, True), parameter("Roughness", [roughness]),
            parameter("Metallic", [metallic]), *extra]


def builtin_material(name, base_color, roughness, metallic, shading_model=0, extra=()):
    """엔진 gbufferVS/PS를 쓰는 일반 머티리얼(ReflectionLab 금속 재질을 본뜸)."""
    material = load_json(METAL_TEMPLATE)
    uri = f"{LAB_URI}/Materials/{name}.bammat.json"
    material["m_Key"] = material["m_Path"] = uri
    material["m_Parameters"] = surface_parameters(base_color, roughness, metallic, extra)
    material["m_ShadingModel"] = shading_model
    write_json(LAB / "Materials" / f"{name}.bammat.json", material)
    return uri


def graph_material(name, graph, pass_type, blend, domain, base_color=(1, 1, 1, 1), roughness=0.5, metallic=0.0,
                   depth_mode=2, cull_mode=2):
    """셰이더 그래프 머티리얼. 셰이더는 에디터에서 컴파일하면 채워진다."""
    graph_uri = f"{LAB_URI}/Graphs/{name}.bamgraph.json"
    write_json(LAB / "Graphs" / f"{name}.bamgraph.json", {"Graph": graph})
    uri = f"{LAB_URI}/Materials/{name}.bammat.json"
    null = {"Null": True}
    material = {
        "AssetHeader": {"MagicNumber": 6072351289621954882, "ResourceType": 3, "Version": 0},
        "m_BlendMode": blend, "m_BufferLayout": {"Entries": [], "TotalBufferSize": 64},
        "m_CullMode": cull_mode, "m_DepthCompareOp": 1, "m_DepthMode": depth_mode, "m_Domain": domain,
        "m_FillMode": 1, "m_FrontFace": 1, "m_Key": uri,
        "m_Parameters": surface_parameters(list(base_color), roughness, metallic),
        "m_PassShaders": [], "m_Path": uri, "m_PixelShaderHandle": null, "m_PrimaryPassType": pass_type,
        "m_ResourceType": 3, "m_ShaderGraphPath": graph_uri, "m_ShadingModel": 0,
        "m_TextureBindings": [], "m_TextureDescriptors": [], "m_VertexShaderHandle": null,
    }
    write_json(LAB / "Materials" / f"{name}.bammat.json", material)
    return uri


class GraphBuilder:
    TYPES = {1: "Float", 2: "Float2", 3: "Float3", 4: "Float4"}

    def __init__(self):
        self.nodes, self.links = [], []

    def node(self, node_type, pos_x, pos_y, **inputs):
        node_id = len(self.nodes) + 1
        values = []
        for key, value in inputs.items():
            if isinstance(value, bool):
                values.append({"Key": key, "Value": {"Type": "Bool", "Value": value}})
            elif isinstance(value, int):
                values.append({"Key": key, "Value": {"Type": "Int", "Value": value}})
            elif isinstance(value, (list, tuple)):
                values.append({"Key": key, "Value": {"Type": self.TYPES[len(value)], "Value": list(value)}})
            else:
                values.append({"Key": key, "Value": {"Type": "Float", "Value": value}})
        self.nodes.append({"Comment": "", "HasPosition": True, "Id": node_id, "InputValues": values,
                           "PositionX": pos_x, "PositionY": pos_y, "Type": node_type})
        return node_id

    def link(self, from_node, from_pin, to_node, to_pin):
        self.links.append({"From": {"Node": from_node, "Pin": from_pin}, "Id": len(self.links) + 1,
                           "To": {"Node": to_node, "Pin": to_pin}})

    def build(self):
        return {"CustomFunctions": [], "Domain": 1, "Links": self.links, "NextLinkId": len(self.links) + 1,
                "NextNodeId": len(self.nodes) + 1, "Nodes": self.nodes, "Variables": [], "Version": 1}


def glass_graph():
    # G9: thickness를 연결해야 투과 코드가 생긴다. 거칠기는 재질 상수(Roughness)라 머티리얼마다 흐림이 다르다.
    g = GraphBuilder()
    out = g.node("Shader.MaterialOutput", 600, 0)
    # 두께는 굴절 이동 거리이자 흡수 길이다. 0.6m로 굴절이 보이게 하고, 흡수색은 흰색에 가깝게 둬 지나치게 짙어지지 않게 한다.
    thickness = g.node("Core.Float", 0, 0, value=0.6)
    ior = g.node("Core.Float", 0, 150, value=1.45)
    absorption = g.node("Core.Float3", 0, 300, value=[0.995, 0.998, 0.997])
    g.link(thickness, "result", out, "thickness")
    g.link(ior, "result", out, "ior")
    g.link(absorption, "result", out, "absorptionColor")
    return g.build()


def depth_fade_graph():
    # G10: 반투명 판이 불투명 표면과 만나는 곳(0.5m 안)에서 투명해진다.
    g = GraphBuilder()
    out = g.node("Shader.MaterialOutput", 600, 0)
    fade = g.node("Shader.DepthFade", 0, 0, distance=0.5)
    color = g.node("Math.MakeFloat4", 300, 0, x=0.1, y=0.55, z=1.0)
    g.link(fade, "fade", color, "w")
    g.link(color, "result", out, "baseColor")
    return g.build()


def view_normal_graph():
    # G10: 월드 법선을 뷰 공간으로 바꿔 발광색으로 낸다. 카메라를 돌려도 화면 기준 색(오른쪽 빨강, 위 초록)이 유지돼야 한다.
    g = GraphBuilder()
    out = g.node("Shader.MaterialOutput", 600, 0)
    normal = g.node("Shader.WorldNormal", 0, 0)
    transform = g.node("Shader.TransformVector", 300, 0, space=0, isPosition=False)
    g.link(normal, "normal", transform, "value")
    g.link(transform, "result", out, "emissive")
    return g.build()


def decal_graph():
    # G11a: 연결한 출력만 데칼로 섞인다(색·거칠기).
    g = GraphBuilder()
    out = g.node("Shader.MaterialOutput", 600, 0)
    color = g.node("Core.Float4", 0, 0, value=[0.1, 0.8, 0.3, 1.0])
    roughness = g.node("Core.Float", 0, 150, value=0.15)
    g.link(color, "result", out, "baseColor")
    g.link(roughness, "result", out, "roughness")
    return g.build()


def post_warm_graph():
    # G11b: 장면 색에 따뜻한 색조를 곱한다.
    g = GraphBuilder()
    out = g.node("Shader.ColorOutput", 900, 0)
    uv = g.node("Shader.ScreenUV", 0, 0)
    scene = g.node("Shader.SceneColor", 250, 0)
    tint = g.node("Core.Float4", 250, 250, value=[1.1, 0.9, 0.7, 1.0])
    multiply = g.node("Math.MultiplyFloat4", 600, 0)
    g.link(uv, "uv", scene, "uv")
    g.link(scene, "rgba", multiply, "a")
    g.link(tint, "result", multiply, "b")
    g.link(multiply, "result", out, "color")
    return g.build()


# ── 씬 ────────────────────────────────────────────────────

def transform(position, scale=(1, 1, 1), euler=(0, 0, 0)):
    # 한 축 회전만 쓴다(X 또는 Y).
    pitch, yaw, roll = euler
    assert sum(1 for angle in euler if angle) <= 1, "single-axis rotation only"
    half_pitch, half_yaw = math.radians(pitch) / 2, math.radians(yaw) / 2
    rotation = [math.sin(half_pitch), math.sin(half_yaw), 0.0, math.cos(half_pitch) * math.cos(half_yaw)]
    return {"Type": "Engine::TransformComponent",
            "Data": {"absolute": 0, "eulerRotation": list(euler), "position": list(position),
                     "rotation": [round(v, 6) for v in rotation], "scale": list(scale)}}


def handle(key):
    return {"AssetKey": key, "AssetPath": key, "Null": False}


def mesh(mesh_key, material_uri, cast_shadow=True):
    return {"Type": "Engine::StaticMeshRendererComponent",
            "Data": {"castShadow": cast_shadow, "materialHandle": handle(material_uri), "meshHandle": handle(mesh_key)}}


def decal(material_uri, size):
    return {"Type": "Engine::DecalComponent",
            "Data": {"BaseColor": [1, 1, 1, 1], "BaseColorTexture": {"Null": True}, "DepthFade": 0.1, "IsEnabled": True,
                     "Material": handle(material_uri), "MaxAngle": 70, "Metallic": 0, "NormalOpacity": 1,
                     "NormalTexture": {"Null": True}, "Opacity": 1, "PBROpacity": 1, "PBRTexture": {"Null": True},
                     "Roughness": 0.5, "Size": list(size), "SortOrder": 0}}


def entity(entity_id, name, components, parent):
    return {"Components": [{"Type": "Engine::FlagComponent", "Data": {"flags": 3}},
                           {"Type": "Engine::NameComponent", "Data": {"name": name}}, *components],
            "Hierarchy": {"Children": [], "Parent": parent}, "Id": entity_id}


def main():
    m = {
        "aniso_ref": builtin_material("ML_Aniso_Reference", [0.95, 0.93, 0.88, 1], 0.35, 1.0),
        "aniso_pos": builtin_material("ML_Aniso_Positive", [0.95, 0.93, 0.88, 1], 0.35, 1.0, MODEL_ANISOTROPIC,
                                      [parameter("Anisotropy", [0.8], min_value=-1.0)]),
        "aniso_neg": builtin_material("ML_Aniso_Negative", [0.95, 0.93, 0.88, 1], 0.35, 1.0, MODEL_ANISOTROPIC,
                                      [parameter("Anisotropy", [-0.8], min_value=-1.0)]),
        "project_ref": builtin_material("ML_Project_Reference", [0.8, 0.35, 0.3, 1], 0.5, 0.0),
        "project8": builtin_material("ML_Project_Model8", [0.8, 0.35, 0.3, 1], 0.5, 0.0, MODEL_PROJECT8,
                                     [parameter("ShadingParams", [0.6, 0.0, 0.0])]),
        "red": builtin_material("ML_Backdrop_Red", [0.85, 0.1, 0.08, 1], 0.6, 0.0),
        "yellow": builtin_material("ML_Backdrop_Yellow", [0.9, 0.75, 0.1, 1], 0.6, 0.0),
        "blue": builtin_material("ML_Backdrop_Blue", [0.1, 0.25, 0.9, 1], 0.6, 0.0),
        "glass_clear": graph_material("ML_Glass_Clear", glass_graph(), PASS_FORWARD_TRANSPARENT, BLEND_ALPHA,
                                      DOMAIN_SURFACE, (0.95, 0.97, 1.0, 0.08), 0.05, depth_mode=1),
        "depth_fade": graph_material("ML_DepthFade", depth_fade_graph(), PASS_FORWARD_TRANSPARENT, BLEND_ALPHA,
                                     DOMAIN_SURFACE, roughness=0.3, depth_mode=1),
        "view_normal": graph_material("ML_ViewNormal", view_normal_graph(), PASS_GEOMETRY, BLEND_OPAQUE,
                                      DOMAIN_SURFACE, (0.05, 0.05, 0.05, 1), 0.5),
        "decal": graph_material("ML_Decal", decal_graph(), PASS_GEOMETRY, BLEND_OPAQUE, DOMAIN_DECAL),
        "post_warm": graph_material("ML_PostWarm", post_warm_graph(), PASS_POST_PROCESS, BLEND_OPAQUE,
                                    DOMAIN_POST_PROCESS, depth_mode=0, cull_mode=0),
    }
    # 흐린 유리: 같은 그래프, 재질 거칠기만 다르다.
    frosted = load_json(LAB / "Materials" / "ML_Glass_Clear.bammat.json")
    m["glass_frosted"] = f"{LAB_URI}/Materials/ML_Glass_Frosted.bammat.json"
    frosted["m_Key"] = frosted["m_Path"] = m["glass_frosted"]
    frosted["m_Parameters"] = surface_parameters([0.95, 0.97, 1.0, 0.08], 0.55, 0.0)
    write_json(LAB / "Materials" / "ML_Glass_Frosted.bammat.json", frosted)

    base = load_json(BASE_SCENE)["Scene"]
    keep = {1, 2, 3, 4, 5, 6, 7, 8}  # 카메라, 환경(지면·하늘·후처리 볼륨), 조명(태양·하늘광)
    entities = [e for e in base["Entities"] if e["Id"] in keep]
    camera = next(e for e in entities if e["Id"] == 1)
    for component in camera["Components"]:
        if component["Type"] == "Engine::TransformComponent":
            component.update(transform((1.5, 2.4, -9.5), euler=(10, 0, 0)))

    group_id = 9
    objects = [
        # (이름, 위치, 크기, 메시, 머티리얼, 회전)
        ("G12 Aniso Reference (DefaultLit)", (-6.0, 0.8, 0), (1.4, 1.4, 1.4), "SphereMesh", m["aniso_ref"], (0, 0, 0)),
        ("G12 Aniso +0.8", (-4.3, 0.8, 0), (1.4, 1.4, 1.4), "SphereMesh", m["aniso_pos"], (0, 0, 0)),
        ("G12 Aniso -0.8", (-2.6, 0.8, 0), (1.4, 1.4, 1.4), "SphereMesh", m["aniso_neg"], (0, 0, 0)),
        ("G9 Backdrop Red", (-0.4, 1.0, 2.5), (0.5, 2.0, 0.5), "CubeMesh", m["red"], (0, 0, 0)),
        ("G9 Backdrop Yellow", (0.6, 1.0, 2.5), (0.5, 2.0, 0.5), "CubeMesh", m["yellow"], (0, 0, 0)),
        ("G9 Backdrop Blue", (1.6, 1.0, 2.5), (0.5, 2.0, 0.5), "CubeMesh", m["blue"], (0, 0, 0)),
        ("G9 Glass Clear (roughness 0.05)", (-0.2, 0.8, 0), (1.4, 1.4, 1.4), "SphereMesh", m["glass_clear"], (0, 0, 0)),
        ("G9 Glass Frosted (roughness 0.55)", (1.4, 0.8, 0), (1.4, 1.4, 1.4), "SphereMesh", m["glass_frosted"], (0, 0, 0)),
        ("G10 View-Space Normal", (3.4, 0.8, 0), (1.4, 1.4, 1.4), "SphereMesh", m["view_normal"], (0, 0, 0)),
        ("G10 DepthFade Probe Sphere", (5.6, 0.4, 0), (1.4, 1.4, 1.4), "SphereMesh", m["aniso_ref"], (0, 0, 0)),
        ("G10 DepthFade Plane", (5.6, 0.45, 0), (2.4, 1.0, 2.4), "PlaneMesh", m["depth_fade"], (0, 0, 0)),
        ("G13 Reference (DefaultLit)", (8.0, 0.8, 0), (1.4, 1.4, 1.4), "SphereMesh", m["project_ref"], (0, 0, 0)),
        ("G13 Project Model 8 (toon, shadow 0.6)", (9.7, 0.8, 0), (1.4, 1.4, 1.4), "SphereMesh", m["project8"], (0, 0, 0)),
    ]
    children = []
    next_id = group_id + 1
    for name, position, scale, mesh_key, material_uri, euler in objects:
        cast = not name.startswith("G10 DepthFade Plane")
        entities.append(entity(next_id, name, [mesh(mesh_key, material_uri, cast), transform(position, scale, euler)], group_id))
        children.append(next_id)
        next_id += 1
    entities.append(entity(next_id, "G11a Graph Decal (green square)", [decal(m["decal"], (2.0, 2.0, 1.0)),
                                                                     transform((1.5, 0.0, -2.6), euler=(90, 0, 0))], group_id))
    children.append(next_id)
    entities.append(entity(group_id, "ShaderGraphLab", [transform((0, 0, 0))], 0))
    entities[-1]["Hierarchy"]["Children"] = children

    references = sorted({key for key in ["CubeMesh", "PlaneMesh", "SphereMesh", "Engine://Material/DefaultMaterial.bammat.json",
                                         "Engine://Material/SkyMaterial.bammat.json", *m.values()]})
    scene = {"Scene": {"Active": True, "Entities": sorted(entities, key=lambda e: e["Id"]), "Name": "ShaderGraphLab",
                       "ResourceReferences": [{"AssetKey": key, "AssetPath": key} for key in references],
                       "Version": base.get("Version", 1)}}
    write_json(LAB / "ShaderGraphLab.bamscene.json", scene)
    print(f"Wrote {LAB.relative_to(ROOT)}: {len(m)} materials, {len(entities)} entities")


if __name__ == "__main__":
    main()
