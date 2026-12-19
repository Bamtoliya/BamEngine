#!/usr/bin/env python3
"""
BamEngine unified Slang shader compiler & full-suite compatibility auditor.

Compiles Engine/Resources/Shader/hlsl/*.hlsl (and *.slang) using a single Slang
toolchain (Tools/Slang/bin/slangc) across DXIL (.cso), SPIR-V (.spv), and
normalized WebGPU WGSL (.wgsl):
  - DXIL  : -target dxil  -D _DX12_=1 -profile <vs_6_0|ps_6_0|cs_6_0|cs_6_5>
  - SPIR-V: -target spirv -D __spirv__=1 -fvk-use-dx-layout
            -fvk-b-shift 0 all -fvk-t-shift 16 all -fvk-s-shift 48 all -fvk-u-shift 64 all
  - WGSL  : delegates to BuildWGSLShaders.compile_one (-D _WEBGPU_=1 + shift normalization)

Usage (audit without modifying Engine/Resources/Shader/bin):
  python Tools/BuildShaders.py --check-only --targets dxil spirv wgsl --spirv-val
"""

from __future__ import annotations

import argparse
import concurrent.futures
import os
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

import BuildWGSLShaders

SPIRV_SHIFT_FLAGS = [
    "-fvk-b-shift", "0", "all",
    "-fvk-t-shift", "16", "all",
    "-fvk-s-shift", "48", "all",
    "-fvk-u-shift", "64", "all",
]


def infer_stage_and_profile(stem: str) -> tuple[str | None, str | None, bool]:
    upper = stem.upper()
    if upper.endswith("RTCS"):
        return "compute", "cs_6_5", True
    if upper.endswith("VS") or upper.endswith("_VS"):
        return "vertex", "vs_6_0", False
    if upper.endswith("PS") or upper.endswith("_PS"):
        return "fragment", "ps_6_0", False
    if upper.endswith("CS") or upper.endswith("_CS"):
        return "compute", "cs_6_0", False
    return None, None, False


def find_spirv_val(explicit: Path | None) -> Path | None:
    if explicit and explicit.is_file():
        return explicit
    vulkan_sdk = os.environ.get("VULKAN_SDK")
    exe_name = "spirv-val.exe" if os.name == "nt" else "spirv-val"
    if vulkan_sdk:
        cand = Path(vulkan_sdk) / "Bin" / exe_name
        if cand.is_file():
            return cand
    if os.name == "nt":
        sdk_root = Path("C:/VulkanSDK")
        if sdk_root.is_dir():
            for entry in sorted(sdk_root.iterdir(), reverse=True):
                cand = entry / "Bin" / exe_name
                if cand.is_file():
                    return cand
    found = shutil.which(exe_name)
    return Path(found) if found else None


def extract_error_summary(stderr: str, stdout: str) -> str:
    combined = "\n".join(part for part in (stderr, stdout) if part)
    lines = [ln.strip() for ln in combined.splitlines() if ln.strip()]
    err_lines = [ln for ln in lines if "error " in ln.lower() or "fatal" in ln.lower() or "failed" in ln.lower()]
    chosen = err_lines[:4] if err_lines else lines[:3]
    text = " | ".join(chosen)
    return text[:400] if len(text) > 400 else text


def write_if_changed(src_file: Path, dst_file: Path) -> None:
    data = src_file.read_bytes()
    dst_file.parent.mkdir(parents=True, exist_ok=True)
    if dst_file.exists() and dst_file.read_bytes() == data:
        return
    dst_file.write_bytes(data)


def compile_dxil_or_spirv(
    slangc: Path,
    source_path: Path,
    include_dir: Path,
    target: str,
    out_path: Path | None,
    check_only: bool,
    spirv_val: Path | None,
    reflection_path: Path | None,
    temp_dir: Path,
) -> tuple[str, str, bool, str]:
    stem = source_path.stem
    stage, profile, is_rtcs = infer_stage_and_profile(stem)
    if stage is None or profile is None:
        return stem, target, True, "SKIP"

    ext = ".cso" if target == "dxil" else ".spv"
    work_out = temp_dir / f"{stem}.{target}{ext}"

    cmd = [
        str(slangc),
        str(source_path),
        "-I", str(include_dir),
        "-target", target,
        "-profile", profile,
        "-entry", "main",
    ]
    if target == "dxil":
        cmd.extend(["-D", "_DX12_=1"])
    elif target == "spirv":
        cmd.extend(["-D", "__spirv__=1", "-fvk-use-dx-layout"])
        cmd.extend(SPIRV_SHIFT_FLAGS)
        if reflection_path is not None and not check_only:
            reflection_path.parent.mkdir(parents=True, exist_ok=True)
            cmd.extend(["-reflection-json", str(reflection_path)])
    cmd.extend(["-o", str(work_out)])

    proc = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", errors="replace")
    used_via_glsl_fallback = False
    # Workaround: Slang 2025.23.2 direct SPIR-V emitter emits an undefined SSA ID on InterlockedExchange
    # (crashing -O1 with 0xC0000005 and failing spirv-val at -O0). -emit-spirv-via-glsl emits valid OpAtomicExchange.
    if target == "spirv" and (proc.returncode < 0 or proc.returncode >= 0x80000000):
        retry_cmd = cmd[:-2] + ["-emit-spirv-via-glsl", "-o", str(work_out)]
        proc = subprocess.run(retry_cmd, capture_output=True, text=True, encoding="utf-8", errors="replace")
        used_via_glsl_fallback = True
    if proc.returncode != 0 or not work_out.is_file() or work_out.stat().st_size == 0:
        msg = extract_error_summary(proc.stderr, proc.stdout)
        return stem, target, False, f"slangc failed ({proc.returncode}): {msg}"

    if target == "spirv" and spirv_val is not None:
        val_cmd = [str(spirv_val), "--target-env", "vulkan1.3", str(work_out)]
        val_proc = subprocess.run(val_cmd, capture_output=True, text=True, encoding="utf-8", errors="replace")
        if val_proc.returncode != 0:
            msg = extract_error_summary(val_proc.stderr, val_proc.stdout)
            return stem, target, False, f"spirv-val failed: {msg}"

    size_bytes = work_out.stat().st_size
    if not check_only and out_path is not None:
        write_if_changed(work_out, out_path)

    tags = []
    if is_rtcs:
        tags.append("RTCS")
    if used_via_glsl_fallback:
        tags.append("via-glsl")
    if target == "spirv" and spirv_val is not None:
        tags.append("val=OK")
    extra = f", {', '.join(tags)}" if tags else ""
    return stem, target, True, f"OK ({size_bytes}B{extra})"


def compile_single_task(
    slangc: Path,
    source_path: Path,
    include_dir: Path,
    target: str,
    out_path: Path | None,
    check_only: bool,
    spirv_val: Path | None,
    reflection_path: Path | None,
    temp_dir: Path,
) -> tuple[str, str, bool, str]:
    if target == "wgsl":
        stem, ok, msg = BuildWGSLShaders.compile_one(slangc, source_path, include_dir, out_path, check_only)
        return stem, "wgsl", ok, msg
    return compile_dxil_or_spirv(
        slangc, source_path, include_dir, target, out_path, check_only, spirv_val, reflection_path, temp_dir
    )


def main() -> int:
    repo_root = Path(__file__).resolve().parent.parent
    default_slangc = repo_root / "Tools" / "Slang" / "bin" / ("slangc.exe" if os.name == "nt" else "slangc")
    default_hlsl_dir = repo_root / "Engine" / "Resources" / "Shader" / "hlsl"
    default_bin_dir = repo_root / "Engine" / "Resources" / "Shader" / "bin"

    parser = argparse.ArgumentParser(description="Compile or audit BamEngine shaders with Slang (DXIL/SPIR-V/WGSL).")
    parser.add_argument("--slangc", type=Path, default=default_slangc, help="Path to slangc executable")
    parser.add_argument("--include-dir", type=Path, default=default_hlsl_dir, help="Shader include directory")
    parser.add_argument("--shader-dir", type=Path, default=default_hlsl_dir, help="Directory of .hlsl/.slang shaders")
    parser.add_argument("--bin-dir", type=Path, default=default_bin_dir, help="Root binary output directory (dxil/spirv/wgsl)")
    parser.add_argument(
        "--targets",
        nargs="+",
        choices=["dxil", "spirv", "wgsl"],
        default=["dxil", "spirv"],
        help="Target formats to build/check",
    )
    parser.add_argument("--single", nargs=3, metavar=("SOURCE", "TARGET", "OUT"), help="Compile a single shader file")
    parser.add_argument("--check-only", action="store_true", help="Compile into temp directory without modifying repo outputs")
    parser.add_argument("--spirv-val", action="store_true", help="Validate generated SPIR-V with spirv-val (--target-env vulkan1.3)")
    parser.add_argument("--spirv-val-exe", type=Path, default=None, help="Explicit path to spirv-val executable")
    parser.add_argument("--reflection-dir", type=Path, default=None, help="Optional output directory for Slang SPIR-V reflection JSON")
    parser.add_argument("--filter", type=str, default="", help="Optional case-insensitive substring filter on shader stem")
    parser.add_argument("--jobs", type=int, default=max(1, os.cpu_count() or 4), help="Parallel worker count")
    args = parser.parse_args()

    if not args.slangc.is_file():
        print(f"ERROR: slangc not found at {args.slangc}", file=sys.stderr)
        return 1

    spirv_val = find_spirv_val(args.spirv_val_exe) if args.spirv_val else None
    if args.spirv_val and spirv_val is None:
        print("WARNING: --spirv-val requested but spirv-val executable was not found; skipping SPIR-V validation.", file=sys.stderr)

    with tempfile.TemporaryDirectory(prefix="bam_slang_build_") as tmp_str:
        temp_dir = Path(tmp_str)

        if args.single:
            src = Path(args.single[0])
            target = args.single[1].lower()
            out = Path(args.single[2])
            if target not in ("dxil", "spirv", "wgsl"):
                print(f"ERROR: unsupported target '{target}'", file=sys.stderr)
                return 1
            refl = (args.reflection_dir / f"{src.stem}.reflect.json") if args.reflection_dir else None
            stem, _, ok, msg = compile_single_task(
                args.slangc, src, args.include_dir, target, out, args.check_only, spirv_val, refl, temp_dir
            )
            if not ok:
                print(f"FAIL [{target}] {stem}: {msg}", file=sys.stderr)
                return 1
            return 0

        sources = sorted(
            list(args.shader_dir.glob("*.hlsl")) + list(args.shader_dir.glob("*.slang")),
            key=lambda p: p.name.lower(),
        )
        if args.filter:
            needle = args.filter.lower()
            sources = [p for p in sources if needle in p.stem.lower()]

        start = time.perf_counter()
        stats = {t: {"pass": 0, "skip": 0, "fail": []} for t in args.targets}

        tasks: list[tuple[Path, str, Path | None, Path | None]] = []
        for src in sources:
            for target in args.targets:
                ext = ".cso" if target == "dxil" else (".spv" if target == "spirv" else ".wgsl")
                out_path = args.bin_dir / target / f"{src.stem}{ext}"
                refl_path = (args.reflection_dir / f"{src.stem}.reflect.json") if (args.reflection_dir and target == "spirv") else None
                tasks.append((src, target, out_path, refl_path))

        with concurrent.futures.ThreadPoolExecutor(max_workers=args.jobs) as pool:
            futures = [
                pool.submit(
                    compile_single_task,
                    args.slangc,
                    src,
                    args.include_dir,
                    target,
                    out_path,
                    args.check_only,
                    spirv_val,
                    refl_path,
                    temp_dir,
                )
                for (src, target, out_path, refl_path) in tasks
            ]
            for fut in concurrent.futures.as_completed(futures):
                stem, target, ok, msg = fut.result()
                if msg == "SKIP":
                    stats[target]["skip"] += 1
                elif ok:
                    stats[target]["pass"] += 1
                else:
                    stats[target]["fail"].append((stem, msg))

        elapsed = time.perf_counter() - start
        mode = "CHECK-ONLY" if args.check_only else f"OUT={args.bin_dir}"
        total_fails = 0
        print(f"Slang Shader Suite ({mode}, sources={len(sources)}, {elapsed:.2f}s):")
        for target in args.targets:
            t_pass = stats[target]["pass"]
            t_skip = stats[target]["skip"]
            t_fail = stats[target]["fail"]
            total_fails += len(t_fail)
            print(f"  - {target.upper():<5} : PASS={t_pass} SKIP={t_skip} FAIL={len(t_fail)}")
            for stem, msg in sorted(t_fail):
                print(f"      FAIL {stem}: {msg}")

        return 0 if total_fails == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
