"""BamTool 오프라인 씬 검증·조회·패치 CLI 통합 테스트."""

import json
import subprocess
import sys
import tempfile
from pathlib import Path


def run_tool(exe: Path, args: list[str], stdin_text: str | None = None) -> tuple[int, dict]:
    proc = subprocess.run(
        [str(exe), *args],
        input=stdin_text,
        capture_output=True,
        text=True,
        encoding="utf-8",
        check=False,
    )
    try:
        payload = json.loads(proc.stdout)
    except json.JSONDecodeError as exc:
        raise AssertionError(
            f"BamTool stdout is not valid JSON (rc={proc.returncode}):\n"
            f"ARGS: {args}\nSTDOUT:\n{proc.stdout}\nSTDERR:\n{proc.stderr}"
        ) from exc
    return proc.returncode, payload


def make_transform_component(pos=(0.0, 0.0, 0.0)) -> dict:
    return {
        "Type": "Engine::TransformComponent",
        "Data": {
            "position": list(pos),
            "rotation": [0.0, 0.0, 0.0, 1.0],
            "eulerRotation": [0.0, 0.0, 0.0],
            "scale": [1.0, 1.0, 1.0],
            "absolute": 0,
        },
    }


def make_scene_doc(entities: list[dict], name: str = "BamToolTestScene") -> dict:
    return {
        "Scene": {
            "Version": 1,
            "Name": name,
            "Active": True,
            "Entities": entities,
            "ResourceReferences": [],
        }
    }


def write_json(path: Path, data: dict | list) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(data, indent=2), encoding="utf-8")


def main() -> int:
    if len(sys.argv) < 3:
        print("Usage: BamToolCheck.py <BamTool.exe> <engine_root>", file=sys.stderr)
        return 1

    exe = Path(sys.argv[1]).resolve()
    engine_root = Path(sys.argv[2]).resolve()
    assert exe.exists(), f"BamTool executable not found: {exe}"

    with tempfile.TemporaryDirectory(prefix="bamtool_check_") as tmp:
        project_root = Path(tmp)
        (project_root / "Config").mkdir(parents=True, exist_ok=True)
        (project_root / "Assets" / "Scenes").mkdir(parents=True, exist_ok=True)

        common = ["--project", str(project_root), "--engine-root", str(engine_root)]

        # 1) 정상 씬 validate-scene
        valid_scene = project_root / "Assets" / "Scenes" / "Valid.bamscene.json"
        write_json(
            valid_scene,
            make_scene_doc(
                [
                    {
                        "Id": 1,
                        "Hierarchy": {"Parent": 0, "Children": [2]},
                        "Components": [
                            {"Type": "Engine::NameComponent", "Data": {"name": "Root"}},
                            make_transform_component((1.0, 2.0, 3.0)),
                        ],
                    },
                    {
                        "Id": 2,
                        "Hierarchy": {"Parent": 1, "Children": []},
                        "Components": [
                            {"Type": "Engine::NameComponent", "Data": {"name": "Child"}},
                            make_transform_component((0.0, 5.0, 0.0)),
                        ],
                    },
                ]
            ),
        )

        rc, data = run_tool(exe, ["validate-scene", *common, "--scene", "Project://Scenes/Valid.bamscene.json"])
        assert rc == 0 and data["ok"] is True, f"Valid scene failed: rc={rc}, data={data}"
        assert data["summary"]["entities"] == 2 and data["summary"]["errors"] == 0, data

        # 2) 누락 리소스 씬 validate-scene
        missing_scene = project_root / "Assets" / "Scenes" / "MissingRef.bamscene.json"
        write_json(
            missing_scene,
            make_scene_doc(
                [
                    {
                        "Id": 77,
                        "Hierarchy": {"Parent": 0, "Children": []},
                        "Components": [
                            {"Type": "Engine::NameComponent", "Data": {"name": "BrokenMesh"}},
                            {
                                "Type": "Engine::StaticMeshRendererComponent",
                                "Data": {
                                    "meshHandle": {
                                        "Null": False,
                                        "AssetKey": "Project://Missing/GhostMesh.bammesh.json",
                                        "AssetPath": "Project://Missing/GhostMesh.bammesh.json",
                                    },
                                    "materialHandle": {"Null": True},
                                    "castShadow": True,
                                    "receiveDecals": True,
                                },
                            },
                        ],
                    }
                ]
            ),
        )

        rc, data = run_tool(exe, ["validate-scene", *common, "--scene", str(missing_scene)])
        assert rc == 2 and data["ok"] is False, f"Missing ref should fail with rc=2: rc={rc}, data={data}"
        codes = {d["code"] for d in data["diagnostics"]}
        assert "RESOURCE_NOT_FOUND" in codes or "INVALID_VALUE" in codes, data

        # 3) 알 수 없는 컴포넌트 타입 validate-scene
        unknown_comp_scene = project_root / "Assets" / "Scenes" / "UnknownComp.bamscene.json"
        write_json(
            unknown_comp_scene,
            make_scene_doc(
                [
                    {
                        "Id": 10,
                        "Hierarchy": {"Parent": 0, "Children": []},
                        "Components": [
                            {"Type": "Engine::DoesNotExistComponent", "Data": {}},
                        ],
                    }
                ]
            ),
        )

        rc, data = run_tool(exe, ["validate-scene", *common, "--scene", str(unknown_comp_scene)])
        assert rc == 2 and data["ok"] is False, data
        assert any(d["code"] == "UNSUPPORTED_TYPE" for d in data["diagnostics"]), data

        # 4) inspect-scene (--components, --entity)
        rc, data = run_tool(
            exe,
            ["inspect-scene", *common, "--scene", str(valid_scene), "--entity", "1", "--components"],
        )
        assert rc == 0 and data["ok"] is True, data
        assert len(data["entities"]) == 1 and data["entities"][0]["name"] == "Root", data
        assert data["entities"][0]["children"] == [2], data
        comps = {c["type"]: c for c in data["entities"][0]["components"]}
        assert comps["Engine::TransformComponent"]["data"]["position"] == [1.0, 2.0, 3.0], comps

        # 5) patch-scene --dry-run (원본 파일 무변경 확인)
        before_bytes = valid_scene.read_bytes()
        dry_ops = [
            {"op": "create_entity", "ref": "hero", "name": "Hero", "parentId": 1},
            {"op": "patch_component", "entityRef": "hero", "type": "Engine::TransformComponent", "patch": {"position": [9.0, 8.0, 7.0]}},
        ]
        rc, data = run_tool(
            exe,
            ["patch-scene", *common, "--scene", str(valid_scene), "--ops", "-", "--dry-run"],
            stdin_text=json.dumps(dry_ops),
        )
        assert rc == 0 and data["ok"] is True and data["written"] is False, data
        assert valid_scene.read_bytes() == before_bytes, "dry-run must not modify the scene file"

        # 6) 실제 patch-scene 적용 + 재검증
        apply_ops = [
            {"op": "create_entity", "ref": "hero", "name": "Hero", "parentId": 1},
            {"op": "patch_component", "entityRef": "hero", "type": "Engine::TransformComponent", "patch": {"position": [9.0, 8.0, 7.0]}},
            {"op": "patch_component", "entityId": 2, "type": "Engine::NameComponent", "patch": {"name": "RenamedChild"}},
            {"op": "reparent_entity", "entityId": 2, "newParentRef": "hero"},
        ]
        ops_file = project_root / "ops.json"
        write_json(ops_file, {"ops": apply_ops})

        rc, data = run_tool(exe, ["patch-scene", *common, "--scene", str(valid_scene), "--ops", str(ops_file)])
        assert rc == 0 and data["ok"] is True and data["written"] is True, data
        hero_id = data["createdEntities"]["hero"]
        assert isinstance(hero_id, int) and hero_id > 0, data

        rc, val_after = run_tool(exe, ["validate-scene", *common, "--scene", str(valid_scene)])
        assert rc == 0 and val_after["ok"] is True and val_after["summary"]["entities"] == 3, val_after

        rc, insp_after = run_tool(
            exe,
            ["inspect-scene", *common, "--scene", str(valid_scene), "--entity", str(hero_id), "--components"],
        )
        assert rc == 0 and insp_after["entities"][0]["children"] == [2], insp_after
        hero_comps = {c["type"]: c for c in insp_after["entities"][0]["components"]}
        assert hero_comps["Engine::TransformComponent"]["data"]["position"] == [9.0, 8.0, 7.0], hero_comps

        # 7a) Fail-Loud: 알 수 없는 프로퍼티 키 거부 + 원본 보존
        saved_bytes = valid_scene.read_bytes()
        bad_prop_ops = [
            {"op": "patch_component", "entityId": 1, "type": "Engine::TransformComponent", "patch": {"typoField": 123}},
        ]
        rc, data = run_tool(
            exe,
            ["patch-scene", *common, "--scene", str(valid_scene), "--ops", "-"],
            stdin_text=json.dumps(bad_prop_ops),
        )
        assert rc == 2 and data["ok"] is False and data["written"] is False, data
        assert data["diagnostics"][0]["code"] == "UNKNOWN_PROPERTY", data
        assert "position" in data["diagnostics"][0].get("validProperties", []), data
        assert valid_scene.read_bytes() == saved_bytes, "Failed patch must not modify the scene file"

        # 7b) Fail-Loud: 순환 계층(Root -> Hero -> Child, Root를 Child 아래로 이동 시도) 거부 + 원본 보존
        cycle_ops = [
            {"op": "reparent_entity", "entityId": 1, "newParentId": 2},
        ]
        rc, data = run_tool(
            exe,
            ["patch-scene", *common, "--scene", str(valid_scene), "--ops", "-"],
            stdin_text=json.dumps(cycle_ops),
        )
        assert rc == 2 and data["ok"] is False and data["written"] is False, data
        assert data["diagnostics"][0]["code"] == "REPARENT_CYCLE", data
        assert valid_scene.read_bytes() == saved_bytes, "Cycle failure must not modify the scene file"

    print("All BamToolCheck tests passed.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
