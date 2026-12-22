# BamEngine

[한국어](README.md) | [English](README.en.md)

[![C++](https://img.shields.io/badge/C%2B%2B-20%20%2F%2023-blue.svg)](https://isocpp.org/)
[![CMake](https://img.shields.io/badge/CMake-3.21%2B-064F8C.svg)](https://cmake.org/)
[![vcpkg](https://img.shields.io/badge/vcpkg-manifest-5C2D91.svg)](https://github.com/microsoft/vcpkg)
[![Graphics](https://img.shields.io/badge/Graphics-DirectX%2012-A41E22.svg)](Engine/Source/Render/RHI)
[![Platform](https://img.shields.io/badge/Platform-Windows-informational.svg)](CMakePresets.json)
[![Status](https://img.shields.io/badge/Status-WIP-orange.svg)](Docs/Plans/Roadmap/DevelopmentPriorities.md)

**BamEngine** is a custom C++ 2D/3D game engine and editor. It brings together a DirectX 12 renderer, EnTT-based ECS, custom Reflection and Archive libraries, content-authoring tools, and a standalone game client.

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
| Rendering architecture | DirectX 12 RHI, partial SDL GPU backend, deferred/forward rendering, Render Graph (runtime execution, barriers, transient pool), render passes and targets, shared render pipeline profiles |
| Materials and lighting | PBR, IBL, HDR, directional/point-light shadows, tiled light culling, material flags and shader graphs |
| Advanced rendering | DXR shadows and reflections, BLAS/TLAS, probe GI, TAA and motion vectors, Temporal Upscaling (native TSR, CAS sharpening, optional FidelityFX SDK 2.4.0 DX12 FSR, dynamic resolution), FXAA, ambient occlusion, deferred decals |
| Environment and post-processing | Atmospheric scattering, volumetric clouds, volumetric fog/god rays/local fog volumes/lens flare, auto exposure, depth of field, tone mapping, distortion, HDR environment capture, GPU foliage culling |
| Performance and GPU resources | Mesh instancing, screen-size LOD, GPU skinning, PSO cache, dynamic buffers, fence-based deferred release, GPU heap pages, CPU/GPU pass timing, VRAM and descriptor metrics |

### Game Runtime

| Area | Implementation scope |
| --- | --- |
| World and execution | EnTT ECS, scene/entity hierarchy, persistent IDs, fixed/update/late update, game-module DLLs |
| Physics and characters | 2D/3D collision queries, raycast/sweep/overlap, triggers, kinematic character controller |
| Animation and sequencing | Skeletal animation, animator state machines, blend trees, action timelines, camera tracks, splines |
| 2D and UI | Sprite atlases and animation, tilemaps and autotiling, pixel-perfect camera, canvas/rect transforms, UI widgets and layout |
| Game systems | Input, FMOD audio and mixer, save games, runtime settings, async scene loading and streaming, NavGrid/NavMesh and AI perception, AI decision-making (Blackboard, FSM `.bamaifsm.json`, Behavior Tree `.bamaibt.json`) |
| Scripting | Logic graph execution, reflection-backed nodes, inspector event bindings (`EventBindingComponent`), Lua and optional .NET/C# hosting, execution budgets and debugging |
| Networking | Socket transport, packet protocol, connections/sessions, spawn/destroy replication, reliable UDP ACK/retransmit, `DirtyMask` component deltas, client prediction and lobby/scene sync (validated via local loopback `NetworkRpcCheck`; production WAN/multi-process validation pending) |

### Editor and Authoring

| Area | Implementation scope |
| --- | --- |
| Scene authoring | Scene/Game View, hierarchy, inspector, multi-selection, gizmos, picking, Play In Editor |
| Editing data | Reflection-backed property editing, undo/redo, dirty-state tracking, lenient scene loading with missing-resource recovery modal, prefab creation, isolated editing and instance overrides |
| Content creation | Content browser, resource picker, model/texture import and previews, sprite slicing, tile palette |
| Graphs and timelines | Logic, animator, shader and AI (FSM/BT) graphs, shared canvas helpers (`GraphCommon`), material editing, action/animation timelines and CPU/GPU particle/VFX authoring |
| Terrain | Heightmaps and terrain data, layer editing, terrain material graphs, navigation baking and overlays |
| Developer tools | Project hub, project/game-module management, shortcuts and unified settings, Korean/English localization, metrics panel, `RenderGraphViewerPanel`, editor plugins (auto-build on save, external folders, blank/runtime lifecycle modules) |
| Build and delivery | `BuildTarget` table, Windows client build/export, incremental hardlink staging, Web (Preview) export, selective asset packaging, .bampak, shipping configuration |

### Reflection and Data Pipeline

- Clang-based C++ reflection generation from CLASS, STRUCT, ENUM, PROPERTY and FUNCTION annotations.
- Independent [Reflection](Projects/Reflection), [Archive](Projects/Archive) and [ReflectionArchive](Projects/ReflectionArchive) libraries integrated with the engine and editor.
- Shared type metadata for inspectors, ECS components, scene/prefab persistence, graphs and editing history.
- ResourceHandle (index + generation), Engine:// and Project:// virtual URIs, asynchronous loading, preloading, streaming and a separate AssetWorker process.
- CMake-based HLSL compilation to DXIL/SPIR-V, localization CSV-to-JSON conversion and code generation.

### AI Reinforcement Learning (in development)

- Headless CartPole environment and [Gymnasium-compatible Python adapter](Tools/RL/bam_gym_env.py).
- SceneRLEnvironment, VectorizedRLEnvironment, external control server and reset/step interfaces.
- Observation, action, reward and termination contracts, curriculum and save-game integration foundations.
- End-to-end training, policy playback and parallel-environment stability remain under validation.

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
| Graphics/shaders | DirectX 12, SDL3 GPU, HLSL, DXC, Vulkan SDK, glslang, SPIRV-Tools, SPIRV-Cross, optional AMD FidelityFX SDK 2.4.0 |
| ECS/math/data | EnTT, GLM, Glaze, fmt, LZ4 |
| Editor | Dear ImGui, ImGuizmo, imgui-node-editor, Qt6 Widgets (optional, `BAM_ENABLE_QT_EDITOR=OFF` by default) |
| Assets | Assimp, DirectXTex, stb, meshoptimizer, efsw |
| Scripting/codegen/audio | Lua, optional .NET Host (`hostfxr`), LLVM/Clang 20.1.8, Python 3, FMOD SDK |

Before configuring, prepare vcpkg, LLVM/Clang libraries and resource directory, DXC/Vulkan SDK, and local FMOD SDK files. The Windows presets currently use I:/vcpkg/scripts/buildsystems/vcpkg.cmake for CMAKE_TOOLCHAIN_FILE; adjust it for your installation. See [Getting Started](Docs/UserGuide/GettingStarted.en.md) and [CMakePresets.json](CMakePresets.json).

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

**As of 2026-12-18 · Work in progress (`main` `2ca16d66`)**

| Area | Status |
| --- | --- |
| Windows / DirectX 12 | Primary development and validation path |
| Architecture · Layer Separation | 0 header cyclic SCCs across 24 Engine modules, 11 standalone `OBJECT` targets, and 4-layer responsibility separation (`BamAssetTools` extraction, `EngineGameplayCombat`/`EngineRLBenchmarks` isolation) completed |
| 2D/3D game creation and editor | Core authoring features plus Command Palette, Component Preset, 4 Game Templates, Docking Layout Presets, Developer Console (CVar), Embedded ConPTY Terminal, and `bamengine` MCP integration completed |
| Render Graph · Temporal Upscaling | Render Graph enabled by default with live viewer; native TSR, CAS, dynamic resolution and FidelityFX SDK 2.4.0 DX12 FSR (including `resolveCameraMotionCS`) verified (DLSS plugin pending) |
| Graphics Quality · Nature · Weather | UR-11 graphics quality rounds 1–13 (AgX, 6-Mip Bloom, Probe GI indoor reflections/two-sided, GTAO/RTAO, TAA disocclusion & foliage wind motion, static `.hdr` GPU IBL convolution, `CloudSunCache` upgrade, Bindless `GroundWetnessGrid` separation), `NatureValley` foliage/DX12 optimization, WeatherMap W1–W3, GPU particle/material E1–E4, cloud/fog wind advection, smoke self-shadowing, and unified scene wind direction verified via live MCP |
| AI decision-making · Networking | Blackboard, FSM/BT assets and `AIGraphEditor` view (E1) & editing (E2) verified; networking phase 1–2 extensions passed loopback `NetworkRpcCheck` (multi-process/WAN validation pending) |
| Standalone Windows shipping client | Build, export and launch recorded as verified on 2026-11-25 (re-verification pending for `BuildTarget` and incremental staging additions) |
| .bampak packaging | Loading without loose original Assets recorded as verified on 2026-11-25 |
| HDR environment capture | Execution recorded as verified on 2026-11-25 |
| SDL GPU | Partial backend; feature parity including instancing and compute not established |
| Web / WebGPU | Independent web preview (including `Web (Preview)` export plumbing) and shader-conversion draft; full Wasm client and WebGPU renderer unfinished |
| Native Vulkan / Metal | Stubs; Linux/macOS presets do not establish platform support |
| AI reinforcement learning | Environment, external control, vectorization, and Slime RL environment/monitor foundations; user reported `RLSimulationCheck` fix on 2026-11-30, full training and parallel stability validation pending |
| VTuber / model and rig authoring | Long-term goals; VRM, tracking, lip sync, 2D deformation, broadcasting and specialized authoring unfinished |

A user-confirmed `x64-ninja-debug` build and 44/44 CTest pass was recorded on 2026-11-20. The CMake presets (`x64-debug`/`x64-ninja-debug`) now register 89 CTest targets with subsequent feature-level passes (`RenderGraphCheck`, `TemporalUpscalingCheck`, `NetworkRpcCheck`, `AIDecisionCheck`, `GraphLayoutCheck`, etc.) logged in `ImplementationLog.md`, which does not certify a full-suite rerun or all GPU/UI workflows. See [Development Priorities](Docs/Plans/Roadmap/DevelopmentPriorities.md#11-현재-작업-트리-기준-우선순위-재평가-2026-11-14-갱신) and [Implementation Log](Docs/History/ImplementationLog.md) for current checks, failures and pending manual validation.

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

The repository does not currently declare a root-level project license. Confirm licensing before redistribution or commercial use; third-party libraries retain their respective licenses.
