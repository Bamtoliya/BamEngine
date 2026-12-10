# BamEngine Documentation

This index links user and developer documentation based on the current source tree and recorded verification. Code being present and a feature passing runtime verification are distinct claims.

For agent-oriented, local-first navigation, start with [INDEX.md](INDEX.md). Notion is used on demand for design decisions, research and roadmaps; implementation contracts and verification remain in Git.

## User guides

- [User Guide Index (Korean)](UserGuide/README.md): 21 per-system usage guides and troubleshooting checklists
- [Getting Started](UserGuide/GettingStarted.en.md): development environment, dependencies, and building/running the editor
- [Basic Editor Workflow](UserGuide/EditorWorkflow.en.md): scenes, entities, asset browsing, and Undo/Redo

## Developer documentation

- [C++ API Reference (Korean)](APIReference/README.md): public C++ API documents across 24 systems
- [Architecture Overview](Technical/Core/Architecture.en.md): CMake targets, Editor/Client entry points, Runtime, scene/resource/Reflection flows
- [Scene Persistence Architecture](Technical/Core/ScenePersistence.en.md): scene Archive data, Editor save boundary, load validation, and constraints

## Existing design and verification references

- [Engine, Editor, and Client guidelines](Guidelines/EngineEditorClientGuidelines.md)
- [Source organization guidelines](Guidelines/SourceOrganizationGuidelines.md)
- [Reflection / Archive build guide](Build/ReflectionArchiveBuild.md)
- [Shader binding layout](Shader/BINDING_LAYOUT.md)
- [Scene Undo/Redo scope and constraints](Technical/Editor/EditorUndoRedo.md)
- [Editor UX verification criteria](Testing/EditorUXTestGuidelines.md)
- [Render Graph design and roadmap](Plans/Rendering/RenderGraphPlan.md)
- [Temporal Upscaling (TSR / FSR / DLSS) plan](Plans/Rendering/TemporalUpscalingPlan.md)
- [Terrain and Landscape advancement plan](Plans/World/TerrainLandscapeAdvancementPlan.md)
- [AI decision-making (FSM / Behavior Tree) plan](Plans/AI/AIDecisionPlan.md)
- [GraphCommon and AI Graph Editor plan](Plans/Graph/GraphEditorCommonPlan.md)
- [Event binding design](Plans/Graph/EventBindingPlan.md)
- [Network foundation and multiplayer plan](Plans/Network/NetworkFoundationPlan.md)
- [Editor plugin architecture plan](Plans/Editor/EditorPluginArchitecturePlan.md)
- [Multi-platform packaging, RHI, Web and Slang plan](Build/MultiPlatformAndRHIExpansionPlan.md)
- [Client build and packaging plan, including remaining verification](Build/BuildAndPackagingPlan.md)
- [Implementation log](History/ImplementationLog.md)
- [Development priorities](Plans/Roadmap/DevelopmentPriorities.md)

## Status labels

- **Implemented in source** means the path exists in the current source; it does not imply UI, GPU, or deployment validation.
- **Automated verification** means the named CTest or automated check covered that scope.
- **User-run verification** means an execution result is recorded from the user's environment.
- **Unverified / planned** means there is no recorded execution result or the work remains a design/development plan.

The implementation log records a user-confirmed `x64-ninja-debug` build and 44/44 CTest pass on 2026-11-20. Current `x64-debug`/`x64-ninja-debug` CMake configurations register 89 CTest targets with later per-feature check passes recorded in the log, but that does not certify every change in the current worktree, GPU rendering, all UI workflows, or standalone deployment. Check the linked plan and implementation records for each feature's current status.

## 한국어

[한국어 문서 색인](README.md)
