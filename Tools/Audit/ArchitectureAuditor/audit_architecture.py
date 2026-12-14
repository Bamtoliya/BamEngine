#!/usr/bin/env python3
"""Read-only module dependency & SCC auditor for BamEngine (UR-03 / ARCH-01).

Scans #include "..." directives under Engine/Source/<Module>/ and Editor/Source/
to report cross-module edges, dependency cycles (SCCs), fan-in/fan-out, and
Engine -> Editor reverse-dependency violations.
"""

from __future__ import annotations

import argparse
import json
import re
from collections import defaultdict
from pathlib import Path

INCLUDE_RE = re.compile(r'^\s*#\s*include\s+"([^"]+)"', re.MULTILINE)
SOURCE_EXTS = {".h", ".hpp", ".inl", ".cpp", ".cc", ".cxx"}


def collect_files(root: Path) -> list[Path]:
    if not root.exists():
        return []
    return [p for p in root.rglob("*") if p.is_file() and p.suffix.lower() in SOURCE_EXTS]


def module_of_engine_file(engine_source: Path, path: Path) -> str:
    rel = path.relative_to(engine_source)
    return rel.parts[0] if rel.parts else "Unknown"


def tarjan_scc(nodes: set[str], adj: dict[str, set[str]]) -> list[list[str]]:
    index_counter = 0
    indices: dict[str, int] = {}
    lowlink: dict[str, int] = {}
    stack: list[str] = []
    on_stack: set[str] = set()
    sccs: list[list[str]] = []

    def strongconnect(v: str) -> None:
        nonlocal index_counter
        indices[v] = index_counter
        lowlink[v] = index_counter
        index_counter += 1
        stack.append(v)
        on_stack.add(v)

        for w in sorted(adj.get(v, ())):
            if w not in indices:
                strongconnect(w)
                lowlink[v] = min(lowlink[v], lowlink[w])
            elif w in on_stack:
                lowlink[v] = min(lowlink[v], indices[w])

        if lowlink[v] == indices[v]:
            comp: list[str] = []
            while True:
                w = stack.pop()
                on_stack.remove(w)
                comp.append(w)
                if w == v:
                    break
            sccs.append(sorted(comp))

    for node in sorted(nodes):
        if node not in indices:
            strongconnect(node)
    return sccs


def run_audit(repo_root: Path, headers_only: bool = False) -> dict:
    engine_source = repo_root / "Engine" / "Source"
    editor_source = repo_root / "Editor" / "Source"

    engine_files = collect_files(engine_source)
    editor_files = collect_files(editor_source)
    scan_files = [p for p in engine_files if p.suffix.lower() in {".h", ".hpp", ".inl"}] if headers_only else engine_files

    # Map header basename -> set of owning engine modules (and editor headers)
    header_to_engine_modules: dict[str, set[str]] = defaultdict(set)
    editor_headers: set[str] = set()
    modules: set[str] = set()

    for path in scan_files:
        mod = module_of_engine_file(engine_source, path)
        modules.add(mod)
        if path.suffix.lower() in {".h", ".hpp", ".inl"}:
            header_to_engine_modules[path.name].add(mod)

    for path in editor_files:
        if path.suffix.lower() in {".h", ".hpp", ".inl"}:
            editor_headers.add(path.name)

    edges: dict[str, set[str]] = defaultdict(set)
    edge_counts: dict[tuple[str, str], int] = defaultdict(int)
    reverse_violations: list[dict[str, str]] = []

    for path in scan_files:
        src_mod = module_of_engine_file(engine_source, path)
        try:
            text = path.read_text(encoding="utf-8", errors="ignore")
        except OSError:
            continue
        for match in INCLUDE_RE.finditer(text):
            inc = match.group(1).replace("\\", "/")
            inc_name = Path(inc).name
            if inc_name in editor_headers and inc_name not in header_to_engine_modules:
                reverse_violations.append({
                    "file": str(path.relative_to(repo_root)).replace("\\", "/"),
                    "include": inc,
                })
                continue
            targets = header_to_engine_modules.get(inc_name)
            if not targets or len(targets) != 1:
                # Skip ambiguous basenames shared across multiple modules to avoid false positives
                continue
            dst_mod = next(iter(targets))
            if dst_mod != src_mod:
                edges[src_mod].add(dst_mod)
                edge_counts[(src_mod, dst_mod)] += 1

    sccs = [c for c in tarjan_scc(modules, edges) if len(c) > 1]
    fan_out = sorted(((m, len(edges.get(m, ()))) for m in modules), key=lambda x: (-x[1], x[0]))
    fan_in_map: dict[str, int] = defaultdict(int)
    for src, dsts in edges.items():
        for dst in dsts:
            fan_in_map[dst] += 1
    fan_in = sorted(((m, fan_in_map[m]) for m in modules), key=lambda x: (-x[1], x[0]))

    return {
        "engine_file_count": len(engine_files),
        "editor_file_count": len(editor_files),
        "module_count": len(modules),
        "cross_module_edge_count": sum(len(v) for v in edges.values()),
        "scc_cycles": sccs,
        "reverse_violations_engine_to_editor": reverse_violations,
        "top_fan_out": [{"module": m, "count": c} for m, c in fan_out[:12]],
        "top_fan_in": [{"module": m, "count": c} for m, c in fan_in[:12]],
        "edges": {m: sorted(v) for m, v in sorted(edges.items()) if v},
    }


def print_markdown(report: dict) -> None:
    print("# BamEngine Architecture Audit Summary\n")
    print(f"- Engine files scanned: **{report['engine_file_count']}**")
    print(f"- Editor files scanned: **{report['editor_file_count']}**")
    print(f"- Engine modules: **{report['module_count']}**")
    print(f"- Unique cross-module edges: **{report['cross_module_edge_count']}**")
    print(f"- Cyclic SCCs (size > 1): **{len(report['scc_cycles'])}**")
    print(f"- Engine -> Editor reverse includes: **{len(report['reverse_violations_engine_to_editor'])}**\n")

    print("## Cyclic SCCs")
    if not report["scc_cycles"]:
        print("- None detected.")
    else:
        for i, comp in enumerate(report["scc_cycles"], 1):
            print(f"- SCC {i} ({len(comp)} modules): {', '.join(comp)}")

    print("\n## Top Fan-Out (depends on most modules)")
    for item in report["top_fan_out"]:
        print(f"- {item['module']}: {item['count']}")

    print("\n## Top Fan-In (depended on by most modules)")
    for item in report["top_fan_in"]:
        print(f"- {item['module']}: {item['count']}")

    if report["reverse_violations_engine_to_editor"]:
        print("\n## Engine -> Editor Reverse Violations")
        for v in report["reverse_violations_engine_to_editor"]:
            print(f"- `{v['file']}` includes `\"{v['include']}\"`")


def print_module_details(repo_root: Path, module_name: str) -> None:
    engine_source = repo_root / "Engine" / "Source"
    target_dir = engine_source / module_name
    if not target_dir.exists():
        print(f"Module not found: {module_name}")
        return
    header_to_mods: dict[str, set[str]] = defaultdict(set)
    for path in collect_files(engine_source):
        if path.suffix.lower() in {".h", ".hpp", ".inl"}:
            header_to_mods[path.name].add(module_of_engine_file(engine_source, path))
    by_target: dict[str, list[tuple[str, str]]] = defaultdict(list)
    for path in sorted(collect_files(target_dir)):
        text = path.read_text(encoding="utf-8", errors="ignore")
        for match in INCLUDE_RE.finditer(text):
            inc = match.group(1).replace("\\", "/")
            mods = header_to_mods.get(Path(inc).name)
            if not mods or len(mods) != 1:
                continue
            dst = next(iter(mods))
            if dst != module_name:
                by_target[dst].append((str(path.relative_to(engine_source)).replace("\\", "/"), inc))
    print(f"# Outgoing cross-module includes for `{module_name}`\n")
    for dst in sorted(by_target):
        print(f"## {module_name} -> {dst} ({len(by_target[dst])})")
        for src_file, inc in by_target[dst]:
            print(f"- `{src_file}` -> `\"{inc}\"`")
        print()


def main() -> int:
    parser = argparse.ArgumentParser(description="BamEngine read-only module dependency & SCC auditor")
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[3], help="Repository root")
    parser.add_argument("--json", action="store_true", help="Output JSON report")
    parser.add_argument("--headers-only", action="store_true", help="Scan only header files (.h/.hpp/.inl)")
    parser.add_argument("--detail-module", type=str, default="", help="Print exact outgoing includes for one module")
    args = parser.parse_args()

    if args.detail_module:
        print_module_details(args.root.resolve(), args.detail_module)
        return 0

    report = run_audit(args.root.resolve(), headers_only=args.headers_only)
    if args.json:
        print(json.dumps(report, indent=2, ensure_ascii=False))
    else:
        print_markdown(report)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
