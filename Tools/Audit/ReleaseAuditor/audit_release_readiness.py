#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
audit_release_readiness.py
BamEngine v0.1 Public Alpha 릴리즈 블로커(라이선스, 저장소 루트 위생, 배포 산출물 누수) 정적 감사 도구.
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

REQUIRED_THIRD_PARTY_TOKENS = (
    "EnTT",
    "SDL3",
    "Dear ImGui",
    "FreeType",
    "www.freetype.org",
    "ImGuizmo",
    "imgui-node-editor",
    "libvterm",
    "Font Awesome",
    "GLM",
    "Glaze",
    "{fmt}",
    "LZ4",
    "Lua",
    "meshoptimizer",
    "Assimp",
    "efsw",
    "DirectXTex",
    "enkiTS",
    "Jolt Physics",
    "Box2D",
    "Slang",
    "FMOD",
)

FORBIDDEN_ROOT_SCRATCH_PATTERNS = (
    "새 폴더",
    "Docs.zip",
    "apply_remaining_terrain_upgrades.py",
    "actor.bamprefab.json",
    "actor_direct.bamprefab.json",
    "shader-path-round-trip.bamshader.json",
    "resource-scene.json",
    "round-trip.json",
    "round-trip.beve",
    "round-trip-modern.json",
    "round-trip-modern.beve",
    "runtime-version.bammesh.json",
    "test_inc.obj",
    "test_vs.cso",
)

FORBIDDEN_PACKAGE_EXTENSIONS = {
    ".pdb", ".ilk", ".exp", ".lib", ".obj", ".pch", ".idb", ".ipdb", ".iobj",
    ".bamassetid", ".cpp", ".cc", ".cxx", ".c", ".h", ".hpp", ".inl",
    ".hlsl", ".hlsli", ".slang",
}

FORBIDDEN_PACKAGE_FILENAMES = {
    "editor.exe",
    "bameditor.exe",
    "bamassetworker.exe",
    "bamtool.exe",
    "reflectiongenerator.exe",
    "slangc.exe",
    "dxc.exe",
    "consolepanel.dll",
    "metricspanel.dll",
    "networkprofilerpanel.dll",
    "assetreferencepanel.dll",
    "editorpanellifecycleprobe.dll",
    "rendergraphviewerpanel.dll",
    "sizemappanel.dll",
}

RE_WIN_DRIVE_LEAK = re.compile(r"(?<![A-Za-z0-9_+.-])[A-Za-z]:[\\/][^\s\"',}\]]+")
RE_POSIX_USER_LEAK = re.compile(r"(?<![:/])(?:/Users/|/home/|/mnt/[a-z]/Users/)[^\s\"',}\]]+")


def find_path_leak(text: str) -> str | None:
    m = RE_WIN_DRIVE_LEAK.search(text)
    if m:
        return m.group(0)[:96]
    m = RE_POSIX_USER_LEAK.search(text)
    if m:
        return m.group(0)[:96]
    return None


def audit_repo(root: Path) -> list[str]:
    issues: list[str] = []

    license_file = root / "LICENSE"
    if not license_file.is_file() or license_file.stat().st_size == 0:
        issues.append("Missing or empty root LICENSE file.")

    notices_file = root / "THIRD_PARTY_NOTICES.txt"
    if not notices_file.is_file() or notices_file.stat().st_size == 0:
        issues.append("Missing or empty root THIRD_PARTY_NOTICES.txt file.")
    else:
        notices_text = notices_file.read_text(encoding="utf-8", errors="replace")
        for token in REQUIRED_THIRD_PARTY_TOKENS:
            if token not in notices_text:
                issues.append(f"THIRD_PARTY_NOTICES.txt missing required attribution token: '{token}'")
        if "Planned Phase 2" in notices_text:
            issues.append("THIRD_PARTY_NOTICES.txt still contains outdated 'Planned Phase 2' section.")

    for name in FORBIDDEN_ROOT_SCRATCH_PATTERNS:
        candidate = root / name
        if candidate.exists():
            issues.append(f"Root scratch residue present: {name}")

    for entry in root.iterdir():
        if entry.is_file() and entry.name.startswith("test-") and ".bam" in entry.name:
            issues.append(f"Root test asset residue present: {entry.name}")

    runtime_json_targets = list((root / "Config").glob("*.json")) + list((root / "Plugins").rglob("plugin.json"))
    for json_file in runtime_json_targets:
        if json_file.name == "engine-schema.json":
            continue
        text = json_file.read_text(encoding="utf-8", errors="replace")
        leak = find_path_leak(text)
        if leak:
            rel = json_file.relative_to(root).as_posix()
            issues.append(f"Personal/absolute path leak in {rel}: {leak}")

    for doc_rel in ("README.md", "README.en.md", "Docs/ReleaseNotes_v0.1_Alpha.md"):
        doc_path = root / doc_rel
        if not doc_path.is_file():
            issues.append(f"Required public release document missing: {doc_rel}")

    return issues


def audit_package_dir(pkg_dir: Path) -> list[str]:
    issues: list[str] = []
    if not pkg_dir.is_dir():
        return [f"Package directory does not exist: {pkg_dir}"]

    for legal in ("THIRD_PARTY_NOTICES.txt", "LICENSE"):
        f = pkg_dir / legal
        if not f.is_file() or f.stat().st_size == 0:
            issues.append(f"Packaged output missing non-empty {legal}")

    for path in pkg_dir.rglob("*"):
        if path.is_symlink():
            issues.append(f"Reparse/symlink inside package: {path.relative_to(pkg_dir).as_posix()}")
            continue
        if not path.is_file():
            continue
        rel = path.relative_to(pkg_dir).as_posix()
        lower_name = path.name.lower()
        lower_ext = path.suffix.lower()
        if lower_ext in FORBIDDEN_PACKAGE_EXTENSIONS or lower_name in FORBIDDEN_PACKAGE_FILENAMES or lower_name.endswith("editorplugin.dll"):
            issues.append(f"Forbidden debug/editor file inside package: {rel}")
            continue
        if lower_ext in {".json", ".bamproject"} or lower_name == ".bam-client-package":
            if path.stat().st_size <= 8 * 1024 * 1024:
                text = path.read_text(encoding="utf-8", errors="replace")
                leak = find_path_leak(text)
                if leak:
                    issues.append(f"Absolute path leak inside packaged file {rel}: {leak}")
    return issues


def main() -> int:
    parser = argparse.ArgumentParser(description="Audit BamEngine v0.1 Alpha release readiness and package hygiene.")
    parser.add_argument("--root", type=Path, default=Path("."), help="Repository root path")
    parser.add_argument("--package-dir", type=Path, default=None, help="Optional exported Client package directory to inspect")
    args = parser.parse_args()

    root = args.root.resolve()
    issues = audit_repo(root)
    if args.package_dir is not None:
        issues.extend(audit_package_dir(args.package_dir.resolve()))

    if issues:
        print(f"[audit_release_readiness] FAILED with {len(issues)} issue(s):")
        for item in issues:
            print(f"  - {item}")
        return 1

    print("[audit_release_readiness] OK - root LICENSE/THIRD_PARTY_NOTICES, root hygiene, runtime config paths, and release docs verified (0 issues).")
    return 0


if __name__ == "__main__":
    sys.exit(main())
