#!/usr/bin/env python3
"""
BamEngine HLSL -> WGSL compiler & binding-shift normalizer.

Compiles Engine/Resources/Shader/hlsl/*.hlsl using Slang (slangc -D _WEBGPU_=1 -target wgsl)
and applies the exact VulkanRHI/WebGPURHI space0..space3 binding shift contract:
  - bN (uniform)                  -> @binding(N + 0)
  - tN (sampled texture / ro-ssbo)-> @binding(N + 16)
  - sN (sampler)                  -> @binding(N + 48)
  - uN (rw-ssbo / storage texture)-> @binding(N + 64)

Also runs static WebGPU 1.0 compatibility checks (no array<texture_*>, no @group(4+),
no duplicate (group, binding) pairs).
"""

from __future__ import annotations

import argparse
import concurrent.futures
import os
import re
import subprocess
import sys
from pathlib import Path

SHIFT_B = 0
SHIFT_T = 16
SHIFT_S = 48
SHIFT_U = 64

SKIP_SHADERS = {
    "generateReactiveMaskCS",
}

BINDING_LINE_RE = re.compile(
    r"^(?P<indent>\s*)"
    r"(?:@binding\((?P<b1>\d+)\)\s+@group\((?P<g1>\d+)\)|@group\((?P<g2>\d+)\)\s+@binding\((?P<b2>\d+)\))"
    r"(?P<rest>\s+var\b.*)$"
)


def infer_stage(stem: str) -> str | None:
    upper = stem.upper()
    if upper.endswith("RTCS"):
        return None
    if upper.endswith("VS") or upper.endswith("_VS"):
        return "vertex"
    if upper.endswith("PS") or upper.endswith("_PS"):
        return "fragment"
    if upper.endswith("CS") or upper.endswith("_CS"):
        return "compute"
    return None


def classify_binding_offset(var_decl: str) -> int:
    if re.search(r"\bvar\s*<\s*uniform\s*>", var_decl):
        return SHIFT_B
    if re.search(r"\bvar\s*<\s*storage\s*,\s*read_write\s*>", var_decl):
        return SHIFT_U
    if re.search(r"\bvar\s*<\s*storage\b", var_decl):
        return SHIFT_T
    if re.search(r":\s*texture_storage_", var_decl):
        return SHIFT_U
    if re.search(r":\s*texture_", var_decl):
        return SHIFT_T
    if re.search(r":\s*sampler(?:_comparison)?\b", var_decl):
        return SHIFT_S
    return SHIFT_T


def normalize_and_validate_wgsl(wgsl_text: str, shader_name: str) -> tuple[str, list[str]]:
    errors: list[str] = []
    seen_bindings: dict[tuple[int, int], str] = {}
    out_lines: list[str] = []

    for line in wgsl_text.splitlines():
        m = BINDING_LINE_RE.match(line)
        if m:
            raw_b = int(m.group("b1") if m.group("b1") is not None else m.group("b2"))
            group = int(m.group("g1") if m.group("g1") is not None else m.group("g2"))
            rest = m.group("rest")
            offset = classify_binding_offset(rest)
            new_b = raw_b + offset

            if group >= 4:
                errors.append(f"{shader_name}: unsupported @group({group}) in '{line.strip()}'")
            if "array<texture_" in rest:
                errors.append(f"{shader_name}: WebGPU 1.0 forbids texture arrays in '{line.strip()}'")

            key = (group, new_b)
            if key in seen_bindings:
                errors.append(
                    f"{shader_name}: duplicate @group({group}) @binding({new_b}) "
                    f"('{seen_bindings[key]}' vs '{rest.strip()}')"
                )
            else:
                seen_bindings[key] = rest.strip()

            out_lines.append(f"{m.group('indent')}@group({group}) @binding({new_b}){rest}")
        else:
            out_lines.append(line)

    normalized = "\n".join(out_lines) + "\n"
    if "array<texture_" in normalized and not any("forbids texture arrays" in e for e in errors):
        errors.append(f"{shader_name}: contains unsupported array<texture_*> declaration")
    return normalized, errors


def compile_one(
    slangc: Path,
    hlsl_path: Path,
    include_dir: Path,
    out_path: Path | None,
    check_only: bool,
) -> tuple[str, bool, str]:
    stem = hlsl_path.stem
    stage = infer_stage(stem)
    if stage is None or stem in SKIP_SHADERS:
        return stem, True, "SKIP"

    cmd = [
        str(slangc),
        str(hlsl_path),
        "-stage",
        stage,
        "-entry",
        "main",
        "-target",
        "wgsl",
        "-D",
        "_WEBGPU_=1",
        "-ignore-capabilities",
        "-I",
        str(include_dir),
    ]
    if stem == "uiPS":
        cmd.extend(["-D", "BAM_UI_WGSL=1"])

    proc = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", errors="replace")
    if proc.returncode != 0:
        err_lines = [ln for ln in (proc.stderr or proc.stdout).splitlines() if "error " in ln or "note:" in ln]
        msg = " | ".join(err_lines[:4]) if err_lines else (proc.stderr or proc.stdout).strip()[:300]
        return stem, False, f"slangc failed: {msg}"

    normalized, val_errors = normalize_and_validate_wgsl(proc.stdout, stem)
    if val_errors:
        return stem, False, " ; ".join(val_errors)

    if not check_only and out_path is not None:
        out_path.parent.mkdir(parents=True, exist_ok=True)
        if not out_path.exists() or out_path.read_text(encoding="utf-8") != normalized:
            out_path.write_text(normalized, encoding="utf-8")

    return stem, True, f"OK ({len(normalized)}B)"


def main() -> int:
    repo_root = Path(__file__).resolve().parent.parent
    default_slangc = repo_root / "Tools" / "Slang" / "bin" / ("slangc.exe" if os.name == "nt" else "slangc")
    default_hlsl_dir = repo_root / "Engine" / "Resources" / "Shader" / "hlsl"
    default_out_dir = repo_root / "Engine" / "Resources" / "Shader" / "bin" / "wgsl"

    parser = argparse.ArgumentParser(description="Compile BamEngine HLSL shaders to normalized WebGPU WGSL.")
    parser.add_argument("--slangc", type=Path, default=default_slangc, help="Path to slangc executable")
    parser.add_argument("--include-dir", type=Path, default=default_hlsl_dir, help="HLSL include directory")
    parser.add_argument("--single", nargs=2, metavar=("HLSL", "WGSL_OUT"), help="Compile a single HLSL file")
    parser.add_argument("--hlsl-dir", type=Path, default=default_hlsl_dir, help="Directory of HLSL shaders")
    parser.add_argument("--out-dir", type=Path, default=default_out_dir, help="Output directory for .wgsl files")
    parser.add_argument("--check-only", action="store_true", help="Validate compilation without writing files")
    parser.add_argument("--jobs", type=int, default=max(1, os.cpu_count() or 4), help="Parallel worker count")
    args = parser.parse_args()

    if not args.slangc.is_file():
        print(f"ERROR: slangc not found at {args.slangc}", file=sys.stderr)
        return 1

    if args.single:
        hlsl_file = Path(args.single[0])
        out_file = Path(args.single[1])
        stem, ok, msg = compile_one(args.slangc, hlsl_file, args.include_dir, out_file, args.check_only)
        if not ok:
            print(f"FAIL {stem}: {msg}", file=sys.stderr)
            return 1
        return 0

    hlsl_files = sorted(args.hlsl_dir.glob("*.hlsl"))
    passed = 0
    skipped = 0
    failed: list[tuple[str, str]] = []

    with concurrent.futures.ThreadPoolExecutor(max_workers=args.jobs) as pool:
        futures = [
            pool.submit(
                compile_one,
                args.slangc,
                f,
                args.include_dir,
                args.out_dir / f"{f.stem}.wgsl",
                args.check_only,
            )
            for f in hlsl_files
        ]
        for fut in concurrent.futures.as_completed(futures):
            stem, ok, msg = fut.result()
            if msg == "SKIP":
                skipped += 1
            elif ok:
                passed += 1
            else:
                failed.append((stem, msg))

    for stem, msg in sorted(failed):
        print(f"FAIL {stem}: {msg}", file=sys.stderr)

    mode = "CHECK-ONLY" if args.check_only else f"OUT={args.out_dir}"
    print(f"WGSL Build ({mode}): PASS={passed} SKIP={skipped} FAIL={len(failed)}")
    return 0 if not failed else 1


if __name__ == "__main__":
    raise SystemExit(main())
