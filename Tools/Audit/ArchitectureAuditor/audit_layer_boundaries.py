#!/usr/bin/env python3
"""Read-only static auditor for Engine / Editor / Client / Plugin layer responsibilities.

Complements audit_architecture.py (#include / SCC graph) by detecting semantic
responsibility leaks that include-only graphs cannot catch:
  - LAY-01: Sample / demo / genre-specific code inside Engine
  - LAY-02: Editor UI / shader / preview leaks inside Engine
  - LAY-03: Editor-only runtime coupling (Picking / PlayState) inside Engine
  - LAY-04: BAM_EDITOR preprocessor distribution across Engine modules
  - LAY-05: Client -> Editor reverse references
  - LAY-06: Headless-capable AssetTools (importers / bakers / validators) inside Editor
  - LAY-07: Core -> Plugins reverse references & unguarded optional plugin includes

Usage:
  python Tools/Audit/ArchitectureAuditor/audit_layer_boundaries.py
  python Tools/Audit/ArchitectureAuditor/audit_layer_boundaries.py --json
"""

from __future__ import annotations

import argparse
import json
import os
import re
import sys
from pathlib import Path

CODE_EXTS = {".h", ".hpp", ".cpp", ".inl", ".hlsl", ".hlsli"}

SAMPLE_SHADER_PAT = re.compile(
    r"coastalDiorama|BAM_GBUFFER_COAST_BLEND|HasSandColor|HasSandNormal|SandNormalBC5|CoastalRockMacro",
    re.IGNORECASE,
)
GENRE_ENGINE_FILES = [
    "Engine/Source/Gameplay/Public/ActionCombatHelpers.h",
    "Engine/Source/Gameplay/Private/ActionCombatHelpers.cpp",
    "Engine/Source/Gameplay/Public/Platformer2DHelpers.h",
    "Engine/Source/Gameplay/Private/Platformer2DHelpers.cpp",
    "Engine/Source/Gameplay/Public/StrategyRpgHelpers.h",
    "Engine/Source/Gameplay/Private/StrategyRpgHelpers.cpp",
    "Engine/Source/Gameplay/Public/GameplayCombatSystem.h",
    "Engine/Source/Gameplay/Private/GameplayCombatSystem.cpp",
    "Engine/Source/Gameplay/Public/HealthComponent.h",
    "Engine/Source/Gameplay/Public/HitboxComponent.h",
    "Engine/Source/Gameplay/Public/AttackChallengeComponent.h",
    "Engine/Source/Gameplay/Public/InteractableComponent.h",
    "Engine/Source/Physics/Public/ThirdPersonControllerComponent.h",
    "Engine/Source/Physics/Public/ThirdPersonControllerSystem.h",
    "Engine/Source/Simulation/Public/CartPoleEnvironment.h",
    "Engine/Source/Simulation/Private/CartPoleEnvironment.cpp",
]
EDITOR_SHADER_PAT = re.compile(r"^editorGrid(VS|PS)\.hlsl$", re.IGNORECASE)
IMGUI_INCLUDE_PAT = re.compile(r'#\s*include\s*[<"].*imgui.*[>"]', re.IGNORECASE)
PREVIEW_STRING_PAT = re.compile(r"\b(MatPreview|Thumbnail)\b")
PICKING_PAT = re.compile(r"\b(PickingManager|PickingId|PickingData)\b")
PLAYSTATE_PAT = re.compile(r"\bPlayState\b")
CLIENT_EDITOR_PAT = re.compile(r'(#\s*include\s*[<"].*Editor.*|BAM_EDITOR)', re.IGNORECASE)
INCLUDE_HEADER_PAT = re.compile(r'^\s*#\s*include\s*"([^"]+)"')
PLUGIN_GUARD_MAP = {
    "BamAvatar": "BAM_WITH_AVATAR_MODULE",
}


def iter_files(root: Path, subdirs: list[str]) -> list[Path]:
    result: list[Path] = []
    for sub in subdirs:
        base = root / sub
        if not base.exists():
            continue
        for dirpath, _, filenames in os.walk(base):
            for fn in sorted(filenames):
                p = Path(dirpath) / fn
                if p.suffix.lower() in CODE_EXTS:
                    result.append(p)
    return result


def rel_posix(path: Path, root: Path) -> str:
    return path.relative_to(root).as_posix()


def run_audit(repo_root: Path) -> dict:
    engine_files = iter_files(repo_root, ["Engine/Source", "Engine/Resources/Shader/hlsl"])
    client_files = iter_files(repo_root, ["Client/Source"])

    sample_leaks: list[dict] = []
    genre_leaks: list[str] = []
    editor_imgui_leaks: list[str] = []
    editor_shader_leaks: list[str] = []
    preview_string_leaks: list[dict] = []
    picking_files: list[dict] = []
    playstate_vfx_files: list[dict] = []
    bam_editor_by_module: dict[str, int] = {}
    client_editor_leaks: list[str] = []

    isolated_genre_sources: set[str] = set()
    for cmake_rel in [
        "Engine/CMake/GameplayCombat.cmake",
        "Engine/CMake/RLBenchmarks.cmake",
    ]:
        cmake_path = repo_root / cmake_rel
        if cmake_path.exists():
            for m in re.finditer(r"\$\{ENGINE_SOURCE_DIR\}/([A-Za-z0-9_./]+\.cpp)", cmake_path.read_text(encoding="utf-8", errors="ignore")):
                isolated_genre_sources.add(f"Engine/Source/{m.group(1)}")

    for rel in GENRE_ENGINE_FILES:
        if (repo_root / rel).exists():
            genre_leaks.append(rel)

    unisolated_genre_cpp = [
        rel for rel in genre_leaks
        if rel.endswith(".cpp") and rel not in isolated_genre_sources
    ]

    for path in engine_files:
        rel = rel_posix(path, repo_root)
        text = path.read_text(encoding="utf-8", errors="ignore")

        if SAMPLE_SHADER_PAT.search(path.name) or SAMPLE_SHADER_PAT.search(text):
            matches = sorted(set(m.group(0) for m in SAMPLE_SHADER_PAT.finditer(text)))
            sample_leaks.append({"file": rel, "tokens": matches})

        if EDITOR_SHADER_PAT.match(path.name):
            editor_shader_leaks.append(rel)

        if path.suffix.lower() in {".h", ".hpp", ".cpp", ".inl"}:
            if IMGUI_INCLUDE_PAT.search(text):
                editor_imgui_leaks.append(rel)

            pm = PREVIEW_STRING_PAT.findall(text)
            if pm:
                preview_string_leaks.append({"file": rel, "count": len(pm), "tokens": sorted(set(pm))})

            pk = PICKING_PAT.findall(text)
            if pk:
                picking_files.append({"file": rel, "count": len(pk)})

            if rel.startswith("Engine/Source/VFX/"):
                ps = PLAYSTATE_PAT.findall(text)
                if ps:
                    playstate_vfx_files.append({"file": rel, "count": len(ps)})

            be = text.count("BAM_EDITOR")
            if be > 0 and rel.startswith("Engine/Source/"):
                parts = rel.split("/")
                mod = parts[2] if len(parts) > 2 else "Engine"
                bam_editor_by_module[mod] = bam_editor_by_module.get(mod, 0) + be

    for path in client_files:
        rel = rel_posix(path, repo_root)
        text = path.read_text(encoding="utf-8", errors="ignore")
        if CLIENT_EDITOR_PAT.search(text):
            client_editor_leaks.append(rel)

    asset_tools_stems: set[str] = {"ImporterInterface"}
    asset_tools_cmake = repo_root / "Editor/CMake/AssetTools.cmake"
    if asset_tools_cmake.exists():
        for m in re.finditer(r"/([A-Za-z0-9_]+)\.cpp", asset_tools_cmake.read_text(encoding="utf-8", errors="ignore")):
            asset_tools_stems.add(m.group(1))

    editor_asset_tools: list[str] = []
    for sub in ["Editor/Source/AssetManager/Importer", "Editor/Source/AssetManager/Baking"]:
        p = repo_root / sub
        if p.exists():
            for fp in sorted(p.rglob("*.h")):
                if fp.stem in asset_tools_stems or fp.stem.endswith("Modal"):
                    continue
                editor_asset_tools.append(rel_posix(fp, repo_root))
    validator = repo_root / "Editor/Source/AssetManager/Public/AssetReferenceValidator.h"
    if validator.exists() and validator.stem not in asset_tools_stems:
        editor_asset_tools.append(rel_posix(validator, repo_root))

    # LAY-07: Isolated Plugins/* reverse-reference & unguarded include check
    plugin_headers: dict[str, str] = {}
    plugins_root = repo_root / "Plugins"
    if plugins_root.exists():
        for plugin_dir in sorted(p for p in plugins_root.iterdir() if p.is_dir()):
            for sub in ("Runtime/Public", "Editor/Public"):
                pub = plugin_dir / sub
                if pub.exists():
                    for hdr in sorted(pub.rglob("*.h")):
                        plugin_headers[hdr.name] = plugin_dir.name

    engine_plugin_reverse_refs: list[dict] = []
    unguarded_plugin_includes: list[dict] = []
    if plugin_headers:
        for path in engine_files:
            if path.suffix.lower() not in {".h", ".hpp", ".cpp", ".inl"}:
                continue
            rel = rel_posix(path, repo_root)
            for lineno, line in enumerate(path.read_text(encoding="utf-8", errors="ignore").splitlines(), 1):
                m = INCLUDE_HEADER_PAT.match(line)
                if not m:
                    continue
                inc_name = Path(m.group(1)).name
                if inc_name in plugin_headers:
                    engine_plugin_reverse_refs.append({
                        "file": rel, "line": lineno, "header": inc_name, "plugin": plugin_headers[inc_name]
                    })

        for path in iter_files(repo_root, ["Editor/Source", "Client/Source"]):
            if path.suffix.lower() not in {".h", ".hpp", ".cpp", ".inl"}:
                continue
            rel = rel_posix(path, repo_root)
            guard_stack: list[str | None] = []
            for lineno, line in enumerate(path.read_text(encoding="utf-8", errors="ignore").splitlines(), 1):
                stripped = line.strip()
                if re.match(r"^#\s*if\b", stripped):
                    matched_guard = next((g for g in PLUGIN_GUARD_MAP.values() if g in stripped), None)
                    guard_stack.append(matched_guard)
                elif re.match(r"^#\s*elif\b", stripped):
                    if guard_stack:
                        guard_stack[-1] = next((g for g in PLUGIN_GUARD_MAP.values() if g in stripped), None)
                elif re.match(r"^#\s*else\b", stripped):
                    if guard_stack:
                        guard_stack[-1] = None
                elif re.match(r"^#\s*endif\b", stripped):
                    if guard_stack:
                        guard_stack.pop()
                else:
                    m = INCLUDE_HEADER_PAT.match(line)
                    if m:
                        inc_name = Path(m.group(1)).name
                        plugin_name = plugin_headers.get(inc_name)
                        if plugin_name:
                            req_guard = PLUGIN_GUARD_MAP.get(plugin_name)
                            if req_guard and req_guard not in guard_stack:
                                unguarded_plugin_includes.append({
                                    "file": rel, "line": lineno, "header": inc_name,
                                    "plugin": plugin_name, "required_guard": req_guard
                                })

    picking_files.sort(key=lambda x: (-x["count"], x["file"]))

    return {
        "summary": {
            "LAY-01_sample_shader_files": len(sample_leaks),
            "LAY-01_genre_engine_files": len(genre_leaks),
            "LAY-01_genre_engine_unisolated_cpp": len(unisolated_genre_cpp),
            "LAY-02_engine_imgui_includes": len(editor_imgui_leaks),
            "LAY-02_engine_editor_shaders": len(editor_shader_leaks),
            "LAY-02_engine_preview_branches": len(preview_string_leaks),
            "LAY-03_engine_picking_files": len(picking_files),
            "LAY-03_vfx_playstate_files": len(playstate_vfx_files),
            "LAY-04_bam_editor_occurrences": sum(bam_editor_by_module.values()),
            "LAY-05_client_editor_leaks": len(client_editor_leaks),
            "LAY-06_editor_trapped_asset_tools": len(editor_asset_tools),
            "LAY-07_engine_plugin_reverse_refs": len(engine_plugin_reverse_refs),
            "LAY-07_unguarded_plugin_includes": len(unguarded_plugin_includes),
        },
        "details": {
            "LAY-01_sample_shader_leaks": sample_leaks,
            "LAY-01_genre_engine_files": genre_leaks,
            "LAY-01_genre_engine_unisolated_cpp": unisolated_genre_cpp,
            "LAY-02_engine_imgui_includes": editor_imgui_leaks,
            "LAY-02_engine_editor_shaders": editor_shader_leaks,
            "LAY-02_engine_preview_branches": preview_string_leaks,
            "LAY-03_engine_picking_files": picking_files,
            "LAY-03_vfx_playstate_files": playstate_vfx_files,
            "LAY-04_bam_editor_by_module": dict(sorted(bam_editor_by_module.items(), key=lambda x: -x[1])),
            "LAY-05_client_editor_leaks": client_editor_leaks,
            "LAY-06_editor_trapped_asset_tools": editor_asset_tools,
            "LAY-07_engine_plugin_reverse_refs": engine_plugin_reverse_refs,
            "LAY-07_unguarded_plugin_includes": unguarded_plugin_includes,
        },
    }


def print_markdown(report: dict) -> None:
    s = report["summary"]
    d = report["details"]
    print("# BamEngine Layer Responsibility Audit Report\n")
    print("| Rule | Metric | Count |")
    print("| --- | --- | ---: |")
    for k, v in s.items():
        print(f"| `{k}` | {k.split('_', 1)[1]} | {v} |")

    print("\n## LAY-01: Sample / Genre-Specific Leaks in Engine")
    for item in d["LAY-01_sample_shader_leaks"]:
        print(f"- `{item['file']}` ({', '.join(item['tokens']) if item['tokens'] else 'filename'})")
    for f in d["LAY-01_genre_engine_files"]:
        print(f"- `{f}`")

    print("\n## LAY-02: Editor UI / Shader / Preview Leaks in Engine")
    for f in d["LAY-02_engine_imgui_includes"]:
        print(f"- ImGui include: `{f}`")
    for f in d["LAY-02_engine_editor_shaders"]:
        print(f"- Editor shader in Engine: `{f}`")
    for item in d["LAY-02_engine_preview_branches"]:
        print(f"- Preview branch: `{item['file']}` ({item['count']}x: {', '.join(item['tokens'])})")

    print("\n## LAY-03: Editor-Only Runtime Coupling (Picking / PlayState)")
    print(f"- Picking references in `{len(d['LAY-03_engine_picking_files'])}` Engine files (top 10):")
    for item in d["LAY-03_engine_picking_files"][:10]:
        print(f"  - `{item['file']}` ({item['count']})")
    for item in d["LAY-03_vfx_playstate_files"]:
        print(f"- VFX PlayState branch: `{item['file']}` ({item['count']})")

    print("\n## LAY-04: BAM_EDITOR Distribution by Engine Module")
    for mod, cnt in d["LAY-04_bam_editor_by_module"].items():
        print(f"- `{mod}`: {cnt}")

    print("\n## LAY-05: Client -> Editor Reverse References")
    if not d["LAY-05_client_editor_leaks"]:
        print("- None (0)")
    else:
        for f in d["LAY-05_client_editor_leaks"]:
            print(f"- `{f}`")

    print("\n## LAY-06: Headless-Capable Asset Tools Inside Editor")
    for f in d["LAY-06_editor_trapped_asset_tools"]:
        print(f"- `{f}`")

    print("\n## LAY-07: Core -> Plugins Reverse References & Unguarded Includes")
    if not d["LAY-07_engine_plugin_reverse_refs"] and not d["LAY-07_unguarded_plugin_includes"]:
        print("- None (0)")
    else:
        for item in d["LAY-07_engine_plugin_reverse_refs"]:
            print(f"- Engine reverse ref: `{item['file']}:{item['line']}` -> `{item['header']}` ({item['plugin']})")
        for item in d["LAY-07_unguarded_plugin_includes"]:
            print(f"- Unguarded include: `{item['file']}:{item['line']}` -> `{item['header']}` (requires `{item['required_guard']}`)")


def main() -> int:
    parser = argparse.ArgumentParser(description="Audit Engine/Editor/Client/Plugin layer boundaries.")
    parser.add_argument("--json", action="store_true", help="Output JSON report")
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[3], help="Repository root")
    args = parser.parse_args()

    report = run_audit(args.root)
    if args.json:
        print(json.dumps(report, indent=2, ensure_ascii=False))
    else:
        print_markdown(report)
    return 0


if __name__ == "__main__":
    sys.exit(main())
