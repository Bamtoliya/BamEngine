# BamEngine

[한국어](README.md) | [English](README.en.md)

[![C++](https://img.shields.io/badge/C%2B%2B-20%20%2F%2023-blue.svg)](https://isocpp.org/)
[![CMake](https://img.shields.io/badge/CMake-3.21%2B-064F8C.svg)](https://cmake.org/)
[![vcpkg](https://img.shields.io/badge/vcpkg-manifest-5C2D91.svg)](https://github.com/microsoft/vcpkg)
[![Graphics](https://img.shields.io/badge/Graphics-DirectX%2012-A41E22.svg)](Engine/Source/Render/RHI)
[![Platform](https://img.shields.io/badge/Platform-Windows-informational.svg)](CMakePresets.json)
[![Status](https://img.shields.io/badge/Status-WIP-orange.svg)](Docs/Plans/Roadmap/DevelopmentPriorities.md)

**BamEngine** is a custom C++ 2D/3D game engine and editor. It brings together DirectX 12 and Vulkan 1.3 renderer implementations, EnTT-based ECS, custom Reflection and Archive libraries, content-authoring tools, and a standalone game client.

The immediate goal is a shared foundation for creating and shipping games. Long-term goals extend to AI reinforcement-learning simulation and 2D/3D avatar runtime and authoring tools.

## Demo

https://github.com/user-attachments/assets/905b768b-487f-4b3b-8b1d-44f6cb54f924

> This is an earlier demonstration. See the feature-specific guides below for current workflows and demonstrations.

| Explore | Try it yourself |
| --- | --- |
| [Engineering blog and portfolio](https://bamowl.com/dev) | [Getting started](Docs/UserGuide/GettingStarted.en.md) |
| [Demo and tutorial index](Docs/UserGuide/DemoAndTutorials.en.md) | [Basic editor workflow](Docs/UserGuide/EditorWorkflow.en.md) |
| [Rendering](Docs/UserGuide/Rendering.md) · [Terrain and foliage](Docs/UserGuide/TerrainAndLandscape.md) (Korean) | [Material graph](Docs/UserGuide/MaterialEditor.md) · [Animation](Docs/UserGuide/Animation.md) (Korean) |
| [AI agent MCP](Tools/MCP/README.md) (Korean) | [Console and MCP workflows](Docs/UserGuide/TerminalConsoleAndAIGuide.md) (Korean) |

**Live demonstrations — Windows DX12 Release, 2026-12-23**

[![Nature Game View — waterfall and lake](Docs/Images/Tutorials/nature-game-view.jpg)](Docs/UserGuide/DemoAndTutorials.en.md#recorded-demonstrations)

**Editor + MCP: live particle emission editing and panel Undo**

![MCP changes the emission rate from 65 to 195, then Undo restores 65](Docs/Images/Tutorials/mcp-particle-undo.gif)

[Recorded clips and walkthroughs](Docs/UserGuide/DemoAndTutorials.en.md#recorded-demonstrations) include Game View, scene creation and Undo, particle editing and a material preview. See [capture notes](Docs/Images/Tutorials/README.md) for conditions and limitations.

## Features

The following features have implementation paths in the repository. See [Current Status](#current-status) and the linked design documents for verification coverage and limitations.

### Rendering and Graphics

| Area | Implementation scope |
| --- | --- |
| Rendering architecture | DirectX 12 + Vulkan 1.3 Explicit RHI 2.0 (`RHICommandList`, Enhanced Barriers/Sync2, full Bindless), RenderGraph 2.0 physical heap aliasing (`RGTransientHeapAllocator`), `RenderThread`, unified Slang shader toolchain (DXIL/SPIR-V/WGSL), lightweight compatibility backends (`SDLGPU`/`WebGPU` `[Experimental]`) |
| Materials and lighting | PBR, IBL, HDR, CSM/VSM (`[Experimental]`), point-light shadows, tiled light culling, `r.LightingDebug` live diagnostics, shader graphs |
| Advanced rendering | DXR shadows and reflections, Probe GI, ReSTIR GI/DI (`[Experimental]`), TAA and motion vectors, native TSR, CAS, optional FidelityFX SDK 2.4.0 DX12 FSR, dynamic resolution, GTAO/RTAO, deferred decals |
| Environment, water and post-processing | Atmospheric scattering, volumetric clouds/fog/3D Euler fluid smoke, `UnifiedWaterPipeline` (GPU FFT ocean, 2D SWE, PBF liquid/SSFR), WeatherMap snow/wetness, AgX tone mapping, GPU foliage culling & impostors |
| Performance and GPU resources | `enkiTS` work-stealing `JobSystem`, Meshlet/VisBuffer (`[Experimental]`), GPU skinning, `BinaryDDC` (LZ4+CRC32+BEVE) & `PSOPrewarm`, `VkPipelineCache`, built-in CPU×GPU timeline profiler & Size Map |

### Game Runtime

| Area | Implementation scope |
| --- | --- |
| World and execution | EnTT ECS, 12-byte value `EntityHandle`, isolated multi-`World` runtime, `SystemScheduler` DAG, LWC/World Partition (`[Experimental]`), game-module DLLs and `IRuntimePlugin` SDK |
| Physics and characters | **Jolt Physics 5.7.0 (3D)** + **Box2D v3 (2D)**, constraints/CCD/heightfields, raycast/sweep/overlap, kinematic character controller |
| Animation and sequencing | Skeletal & sparse morph targets, animator state machines & blend trees, dual-clock action timelines (31 GLM easings, notify ripple retiming, monotonic `FloatCurve` tracks), splines |
| 2D and UI | 2D Lit Sprites / normal atlases / 2D lights & occlusion, tilemaps/autotiling, pixel-perfect camera, OneWay UI data binding, virtualized lists, themes & RichText |
| Game systems | Input, FMOD audio/occlusion/footstep mapping, hierarchical `GameplayTag`, `BamGameplay` (`SmartObject`, `GameplayAbility`, RPG, dialogue), NavGrid/NavMesh, AI FSM/BT |
| Avatar (`BamAvatar`) | **`[Experimental]`** Direct `.vrm` import, VMC/iFacialMocap OSC tracking, 2-Bone Arm IK, SpringBone auto-chains, mic lip-sync, 2D deformers/clipping masks, `D3D11On12` Spout2 broadcast output |
| Networking | **`[Experimental]`** Socket transport, reliable UDP ACK/retransmit, spawn/destroy and `DirtyMask` delta replication (validated via loopback `NetworkRpcCheck`; WAN/multi-process validation pending) |

### Editor and Authoring

| Area | Implementation scope |
| --- | --- |
| Scene authoring | Scene/Game View, hierarchy, inspector, multi-selection, gizmos, picking, Play In Editor |
| Editing data | Property-Diff unified Undo/Redo (10K-entity p95 `< 1.0ms`), 5 pure C++ panel ViewModels, missing-plugin/component recovery modals, isolated prefab editing & `PrefabOverrideDiff` |
| Content creation | Out-of-process `BamAssetWorker`, model/VRM/`TextureArrayBuilder` import & live 3D previews, sprite slicing, tile palette |
| Graphs and timelines | Shared graph canvas (`GraphCommon`) for Logic/Animator/Shader/AI, unified `CurveCanvasWidget`, action timelines, Particle & Composite VFX editors |
| Developer tools & Live MCP | FreeType/Per-Monitor DPI/IME UI, Developer Console (CVar) & ConPTY Terminal, multi-module `PluginManager` & C ABI (`BamGetPluginV2`, `BamPlugin_GetBridgeApiV1`), **live `Tools/MCP` bridge (one verified configuration: 59 core + 29 dynamically promoted native tools = 88 tools)** |
| Build and delivery | `BuildTarget`, Windows client build/export, incremental hardlink staging, `.bampak`, automatic `LICENSE`/`THIRD_PARTY_NOTICES.txt` bundling and `.pdb`/Editor DLL/personal path leak verification (`ClientPackageHygiene`) |

### Reflection and Data Pipeline

- Clang-based C++ reflection generation from CLASS, STRUCT, ENUM, PROPERTY and FUNCTION annotations.
- Independent [Reflection](Projects/Reflection), [Archive](Projects/Archive) and [ReflectionArchive](Projects/ReflectionArchive) libraries integrated with the engine and editor.
- Shared type metadata for inspectors, ECS components, scene/prefab persistence, graphs and editing history.
- ResourceHandle (index + generation), Engine:// and Project:// virtual URIs, asynchronous loading, preloading, streaming and a separate AssetWorker process.
- CMake-based HLSL compilation to DXIL/SPIR-V, localization CSV-to-JSON conversion and code generation.

### AI Reinforcement Learning (`[Experimental]`)

- Generalized `--rl-env` CLI, `BamVectorRLEnv` and [Gymnasium-compatible Python adapter](Tools/RL/bam_gym_env.py).
- Jolt PD-motor `ArticulatedRig`, DeepMimic-style `ArticulatedMotionRLEnvironment`, dependency-free `MlpRLPolicy` + optional `OnnxRLPolicy` inference, and non-destructive `.bamrigopt.json` rig parameter optimization.
- Unit environment training and policy inference CTests pass; large-scale parallel long-run training remains under stabilization.

## Architecture

```mermaid
flowchart TD
    Editor[Editor / ImGui] --> Runtime[Engine Runtime]
    Client[Standalone Client] --> Runtime
    Game[GameModule / Plugins] --> Runtime
    Runtime --> World[World / ECS / Gameplay Systems]
    Runtime --> Renderer[Renderer / Render Pipeline]
    Runtime --> Resource[Resource / Streaming]
    World --> Data[Reflection / Archive]
    Editor --> Data
    Resource --> Data
    Renderer --> RHI[RHI]
    RHI --> DX12[DirectX 12 - primary]
    RHI --> SDL[SDL GPU - partial]
```

- **Engine** owns runtime systems and rendering/resource contracts.
- **Editor** owns scene and asset authoring, property editing, debugging, building and packaging.
- **Client** hosts games without the editor.
- **GameModule / Plugins** provide extension points for game-specific code and tools.

See the [architecture overview](Docs/Technical/Core/Architecture.en.md) and [Engine/Editor/Client guidelines](Docs/Guidelines/EngineEditorClientGuidelines.md).

## Project Structure

```text
BamEngine/
├── Engine/         # Runtime, rendering, ECS, built-in resources
├── Editor/         # Content authoring and development tools
├── Client/         # Standalone game host and Web preview
├── Projects/       # Reflection, Archive, GameModule, plugins
├── Tools/          # AssetWorker, converters, RL adapter, scripts
├── Assets/         # Project asset location
├── Config/         # Project configuration
├── Plugins/        # Plugin examples
├── Docs/           # Guides, architecture, plans, verification records
└── CMakeLists.txt
```

## Tech Stack and Environment

| Area | Technology |
| --- | --- |
| Language/build | C++20 baseline, selected C++23 targets, CMake 3.21+, vcpkg manifest |
| Development | Windows, Visual Studio 18 2026, MSVC, Windows SDK |
| Graphics/shaders | DirectX 12, Vulkan 1.3, Slang (`slangc` DXIL/SPIR-V/WGSL), DXC, SPIRV-Cross, optional AMD FidelityFX SDK 2.4.0 |
| Core/physics/data | EnTT, enkiTS (`JobSystem`), Jolt Physics 5.7.0, Box2D v3, GLM, Glaze, fmt, LZ4 |
| Editor | Dear ImGui + FreeType (`FTL`), ImGuizmo, imgui-node-editor, libvterm (`ConPTY`) |
| Assets | Assimp, DirectXTex, stb, meshoptimizer, efsw |
| Scripting/codegen/audio | Lua, LLVM/Clang 20.1.8, Python 3, Node.js (`Tools/MCP`), FMOD SDK |

For source builds, override local toolchain paths via an untracked `CMakeUserPresets.json` (git-ignored) rather than modifying `CMakePresets.json`. See [Getting Started](Docs/UserGuide/GettingStarted.en.md) and the [v0.1.0-alpha Release Notes](Docs/ReleaseNotes_v0.1_Alpha.md) for binary quickstart and build setup.

## Build and Run

### Editor

```powershell
git clone --recursive https://github.com/Bamtoliya/BamEngine.git
cd BamEngine
cmake --preset x64-debug
cmake --build --preset x64-debug --target Editor
.\out\build\x64-debug\bin\Debug\Editor.exe
```

Run from the repository root. Windows Ninja presets (x64-ninja-debug and x64-ninja-release) are also available. See the [Reflection/Archive build guide](Docs/Build/ReflectionArchiveBuild.md) for independent library builds and installation.

### Client and Shipping

The Editor Build Profile can build and export a Windows client to a deployment folder. Editor-free shipping uses BAMENGINE_WITH_EDITOR=OFF and BAMENGINE_SHIPPING=ON. See the [build and packaging plan](Docs/Build/BuildAndPackagingPlan.md) for .bampak and launch policies.

### Selected Checks

```powershell
cmake --preset x64-debug -DBAMENGINE_BUILD_REFLECTION_CHECK=ON -DBAMENGINE_BUILD_GRAPH_CHECK=ON -DBUILD_TESTING=ON
cmake --build --preset x64-debug --target SceneReflectionCheck SceneArchiveCheck GpuHeapPageAllocatorCheck TemporalAACheck
ctest --test-dir out/build/x64-debug -C Debug -R '^(SceneReflection|SceneArchive|GpuHeapPageAllocator|TemporalAA)Check$' --output-on-failure
```

These commands illustrate selected checks; they do not replace the full suite or manual GPU/UI testing.

## Current Status

**As of 2026-12-23 · `v0.1.0-alpha` (Developer Preview preparation)** — see [v0.1.0-alpha Release Notes](Docs/ReleaseNotes_v0.1_Alpha.md) for system requirements and known issues

| Area | Status |
| --- | --- |
| Windows / DirectX 12 | **Alpha Core** — primary authoring, PIE, and standalone Windows Client packaging path |
| Vulkan 1.3 RHI | **Preview** — Explicit RHI 2.0, Sync2, Bindless, `DrawIndexedInstancedIndirect`, Slang SPIR-V 160/160, and Release benchmarks verified |
| Architecture · Plugin SDK | 0 cyclic SCCs across all 26 modules (`.cpp` & headers), Engine singletons reduced `23→4`, 12B `EntityHandle`, Runtime/Editor modular plugin SDK (`P0~P4`) completed |
| Editor · Live MCP (`Tools/MCP`) | FreeType/DPI/IME UI, Property-Diff Undo, 5 pure C++ ViewModels, `EditorBridgeCommandRegistry` + `PluginBridgeApiV1` + **88 native MCP tools observed in one configuration** ([M0–M5 record](Docs/Plans/Editor/EditorBridgeAndPluginMcpPlan.md)) live-verified |
| Physics · Animation · Gameplay | Jolt 5.7.0 (3D) + Box2D v3 (2D), dual-clock timeline timing warp & curve tracks (`T1~T4`), `BamGameplay` (GAS/SmartObject/RPG/Dialogue), 2D Lit Sprites implemented |
| Graphics Quality · Water · Diagnostics | UR-11 rounds 1–22, `UnifiedWaterPipeline` (FFT Ocean, 2D SWE, PBF liquid/SSFR, river cross-sections), WeatherMap snow/wetness; intermittent outdoor lighting flicker remains under investigation via `r.LightingDebug` ([diagnostics](Docs/Testing/RenderingFlickerDiagnostics.md)) |
| Windows Client Packaging | `.bampak` 2-pak, incremental hardlink staging, automatic `LICENSE`/`THIRD_PARTY_NOTICES.txt` bundling, and `.pdb`/Editor DLL/personal path leak verification (`ClientPackageHygiene`) integrated |
| `BamAvatar` (3D VRM / 2D / Spout2) | **`[Experimental]`** Direct `.vrm` import, VMC/iFacialMocap OSC, mic lip-sync, 2D clipping masks, and `D3D11On12` Spout2 broadcast output implemented |
| AI Reinforcement Learning (`Track A`) | **`[Experimental]`** Jolt PD-motor `ArticulatedRig`, MLP/ONNX policy inference, and rig parameter optimization CTests pass (long-run parallel training stabilization ongoing) |
| Networking · Large World (`Phase 4`) · Web/SDLGPU | **`[Experimental]`** Loopback UDP RPC and Meshlet/VSM/ReSTIR/LWC core CTests pass (WAN multi-process, 50km open-world tuning, and full Wasm Client pending) |

See [Development Priorities §11.10](Docs/Plans/Roadmap/DevelopmentPriorities.md), [Implementation Log](Docs/History/ImplementationLog.md), and [v0.1.0-alpha Release Notes](Docs/ReleaseNotes_v0.1_Alpha.md) for detailed validation records and remaining manual QA items.

## Development Direction

- Game creation: real 2D/3D content, editing-data protection, runtime stability and deployment validation.
- Graphics: GPU-driven rendering, advanced culling, probe GI quality/performance and backend coverage. Mesh shaders and virtualized geometry remain conditional research goals.
- Reinforcement learning: scene-based environments, external training, parallel execution and policy playback validation.
- Avatar and authoring: long-term VRM, tracking, lip sync, 2D deformation, broadcast output, mesh/rig and weight editing.

The design documents below define scope and priorities.

## Documentation

| Document | Purpose |
| --- | --- |
| [Documentation index](Docs/README.en.md) · [Agent navigation](Docs/INDEX.md) | User/developer entry point and local-first agent navigation |
| [User Guide Index](Docs/UserGuide/README.md) · [Getting Started](Docs/UserGuide/GettingStarted.md) · [Editor Workflow](Docs/UserGuide/EditorWorkflow.md) | System guides (Korean), setup, builds and authoring |
| [C++ API Reference](Docs/APIReference/README.md) | Per-system public C++ API reference (Korean) |
| [Architecture](Docs/Technical/Core/Architecture.en.md) · [Scene Persistence](Docs/Technical/Core/ScenePersistence.en.md) | Internal structure and data contracts |
| [Engine Development Plan](Docs/Plans/Roadmap/EngineDevelopmentPlan.md) · [Rendering Development Plan](Docs/Plans/Rendering/RenderingDevelopmentPlan.md) | Final goals and graphics roadmap |
| [Editor Development Plan](Docs/Plans/Editor/ImGuiDevelopmentPlan.md) · [Build and Packaging](Docs/Build/BuildAndPackagingPlan.md) | Authoring and delivery |
| [Development Priorities](Docs/Plans/Roadmap/DevelopmentPriorities.md) · [Implementation Log](Docs/History/ImplementationLog.md) | Current tasks, validation and remaining work |
| [Reflection Integration](Docs/Technical/Core/EngineReflectionIntegration.md) · [Reflection/Archive Build](Docs/Build/ReflectionArchiveBuild.md) | Code generation and independent libraries |

Detailed development plans are primarily written in Korean.

## Contributing and License

Issues and pull requests are welcome. Follow the existing C++ style, module boundaries and [project guidelines](Docs/Guidelines/EngineEditorClientGuidelines.md). Discuss significant design changes first.

First-party BamEngine code, tools, and documentation are governed by the root [LICENSE](LICENSE) (`Copyright (c) 2025-2026 Bamtoliya. All Rights Reserved.` Developer Preview notice). Third-party open-source and proprietary SDK attributions (FreeType FTL, Slang Apache-2.0, Jolt/Box2D MIT, enkiTS/SDL3 zlib, FMOD EULA, etc.) are documented in [THIRD_PARTY_NOTICES.txt](THIRD_PARTY_NOTICES.txt) and accessible in the Editor under `Help > About BamEngine...`.
