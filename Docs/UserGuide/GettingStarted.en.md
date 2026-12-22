# Getting Started (Quickstart)

[User Guide Index](README.md) · [한국어](GettingStarted.md) · [v0.1.0-alpha Release Notes](../ReleaseNotes_v0.1_Alpha.md)

> Baseline: `2026-12-23` (`v0.1.0-alpha` Developer Preview), targeting Windows x64 DirectX 12 and Vulkan 1.3 workflows. This is release-preparation documentation, not confirmation of a published release or validation of every supported environment.

## 1. Engine Components & Authoring Flow

| Component | Role |
| :--- | :--- |
| **Engine** | EnTT ECS, isolated multi-`World` runtime, `enkiTS` JobSystem, DX12/Vulkan 1.3 Explicit RHI 2.0, RenderGraph 2.0, Jolt (3D) & Box2D v3 (2D) physics, audio, animation & timeline runtime |
| **Editor** | Scene/prefab authoring, Inspector, Shader/Animator/AI graphs, Timeline/VFX/Particle/Avatar editors, PIE, `PluginHost`, live MCP bridge, build & packaging |
| **Client** | Standalone game executable (`Client.exe`) with zero Editor dependencies |
| **GameModule / Plugins** | Per-project C++ gameplay DLLs and modular plugins (`Plugins/*/plugin.json`) |
| **Reflection / Archive** | Clang AST metadata codegen, JSON/BEVE serialization, `BinaryDDC` |

15-minute end-to-end workflow:

```text
Launch Editor → Project Hub (open sample or scaffold from 4 templates) → Import assets (GLB/PNG/VRM)
→ Assemble scene & presets → Author graphs/timelines or C++ module
→ Play-In-Editor (F5) → File > Build & Package… → Run standalone Client from an external folder
```

## 2. Binary Distribution Quickstart (3-Minute Launch)

On a clean Windows 10/11 machine without Visual Studio, vcpkg, or LLVM installed:

1. Extract the release archive into any local folder (Unicode/Korean and space-containing paths are supported). Confirm `LICENSE` and `THIRD_PARTY_NOTICES.txt` are present at the root.
2. Launch `Editor.exe` to open **Project Hub**, then open a sample project or create a new project from a template.
3. Press **Play (`F5`)** to verify Play-In-Editor, and inspect version/license attributions under `Help > About BamEngine...`.
4. Use `File > Build & Package…` to export a standalone Windows Client folder; the packager automatically bundles legal notices and verifies zero `.pdb`/Editor DLL/personal path leaks.

## 3. Source Build Prerequisites

- **Core Tools**: Windows 10/11 x64, Visual Studio 2026 (MSVC x64 & Windows SDK), CMake 3.24+, Ninja, Git, Python 3.10+
- **Dependencies & SDKs**:
  - `vcpkg` manifest mode (`vcpkg.json`: installs EnTT, SDL3, Dear ImGui + FreeType, Jolt Physics, Box2D v3, enkiTS, Glaze, GLM, Assimp, DirectXTex, LZ4, etc.)
  - **LLVM/Clang 20.1.8** development libraries and Clang resource directory (for `ReflectionGenerator`)
  - **Vulkan SDK** and bundled **Slang** shader compiler (`Tools/Slang/bin/slangc.exe` for unified DXIL/SPIR-V/WGSL compilation)
  - **Local FMOD SDK** binaries placed in `ThirdParty/FMOD/lib/x64/` matching `ThirdParty/FMOD/inc`:

| Configuration | Required files in `ThirdParty/FMOD/lib/x64/` |
| :--- | :--- |
| **Debug** | `fmodL_vc.lib`, `fmodL.dll` |
| **Release / Shipping** | `fmod_vc.lib`, `fmod.dll` |

*(Note: Qt hybrid editor experiments remain deferred with `BAM_ENABLE_QT_EDITOR=OFF` by default, so Qt6 is not required for standard builds. Node graphs use `imgui-node-editor` fetched automatically via CMake.)*

## 4. Overriding Local Paths (`CMakeUserPresets.json`)

`CMakePresets.json` references a baseline toolchain path (`I:/vcpkg/scripts/buildsystems/vcpkg.cmake`). **Do not commit machine-specific paths into `CMakePresets.json`**; instead create an untracked `CMakeUserPresets.json` (already listed in `.gitignore`) at the repository root:

```json
{
  "version": 3,
  "configurePresets": [
    {
      "name": "local-ninja-debug",
      "inherits": "x64-ninja-debug",
      "cacheVariables": {
        "CMAKE_TOOLCHAIN_FILE": "C:/vcpkg/scripts/buildsystems/vcpkg.cmake"
      }
    }
  ]
}
```

## 5. Build, Run & Audit Commands

From an active x64 MSVC developer shell (`Launch-VsDevShell.ps1 -Arch amd64 -HostArch amd64`) at the repository root:

```powershell
cmake --preset x64-ninja-debug
cmake --build --preset x64-ninja-debug --target Editor Client
.\out\build\x64-ninja-debug\bin\Editor.exe
```

To build and run automated CTests and static release audits:

```powershell
cmake --build --preset x64-ninja-debug
ctest --preset x64-ninja-debug --output-on-failure --no-tests=error
python Tools/Audit/LocalizationAuditor/audit_localization.py --root . --strict
python Tools/Audit/ArchitectureAuditor/audit_layer_boundaries.py
python Tools/Audit/ReleaseAuditor/audit_release_readiness.py --root .
```

## 6. Related Guides

- [v0.1.0-alpha Release Notes & Known Issues](../ReleaseNotes_v0.1_Alpha.md)
- [Editor Workflow](EditorWorkflow.en.md)
- [Client Build & Packaging Plan](../Build/BuildAndPackagingPlan.md)
- [Plugin & MCP Extension Guide](PluginDevelopment.md)
