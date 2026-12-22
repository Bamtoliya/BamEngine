# Demo and tutorial index

[User guide (Korean)](README.md) | [한국어](DemoAndTutorials.md) | [Engineering blog](https://bamowl.com/dev)

> Reviewed against `b75a19b5` (2026-12-23 KST). The examples are based on the repository and existing implementation records. Unless explicitly marked as recorded or tested, a workflow is a practice exercise, not a fresh runtime validation.

## Start here

1. Follow [Getting Started](GettingStarted.en.md).
2. Open a scratch project or a project containing the repository samples via Project Hub.
3. Open a scene from Content Browser. Use Save As before editing an original sample.
4. Check the Scene and Game views, PIE start/stop and Undo/Redo.

The sample paths below are relative to `Assets/Samples/` in the engine repository. The separate development DemoProject is not a prerequisite supplied by this repository.

| Feature | Practice exercise | Guide |
| --- | --- | --- |
| Scene editing | Create a Cube, move it, undo and redo, start and stop PIE | [Editor workflow](EditorWorkflow.en.md) |
| Assets and prefabs | Import a model, place two prefab instances and compare overrides | [Assets](AssetWorkflow.md) |
| Rendering | Open `BaselineLab/BL_Material.bamscene.json`; inspect render passes and timings with a fixed camera | [Rendering](Rendering.md) |
| Material graph | Open `ShaderGraphLab/ShaderGraphLab.bamscene.json`; change a test material parameter and compare preview and scene | [Material editor](MaterialEditor.md) |
| Terrain and foliage | Copy `BaselineLab/BL_Terrain.bamscene.json` or `Baseline/NatureValley.bamscene.json`; try a brush or foliage layer and undo the edit | [Terrain](TerrainAndLandscape.md) |
| Water and environment | Inspect water, reflection and foam in `BaselineLab/BL_Water.bamscene.json` or `EnvironmentLab/EnvironmentWater.bamscene.json` | [Rendering](Rendering.md) |
| 2D and UI | Place a sprite, tilemap and canvas, then inspect the Game View | [2D](GameDevelopment2D.md) · [UI](UIWorkflow.md) |
| Physics and animation | Check collisions in PIE; preview Animator transitions and timeline tracks | [Physics](Physics.md) · [Animation](Animation.md) |
| Graphs and VFX | Duplicate a resource, change an event or parameter, check preview or PIE | [Visual scripting](VisualScripting.md) · [VFX](VFX.md) |
| AI and MCP | Confirm live connection, inspect a scene, create a temporary entity, capture and undo; discover dynamic panel commands before editing a copied resource | [MCP guide](TerminalConsoleAndAIGuide.md) |
| Standalone client | Package a Windows Client and confirm startup assets and scene without the editor | [Packaging](BuildAndPackaging.md) |

## Recorded demonstrations

Captured in the Windows DX12 Release Editor on 2026-12-23 using the separate DemoProject. The actual footage is cropped, captioned when appropriate, and silent.

### 1. Nature and water — Game View

![Nature Game View](../Images/Tutorials/nature-game-view.gif)

[MP4 (9 seconds)](../Images/Tutorials/nature-game-view.mp4) · [Rendering guide](Rendering.md). PIE Game View only, cropped from the recorded editor window; this short demonstration does not prove that the intermittent lighting artifact is resolved.

### 2. Scene creation and Undo

![MCP creates a temporary entity and undoes it](../Images/Tutorials/mcp-scene-undo.gif)

[MP4 (10 seconds)](../Images/Tutorials/mcp-scene-undo.mp4) · [Editor workflow](EditorWorkflow.en.md). An actual MCP stdio session created a temporary entity and selected in the Hierarchy, then one Undo restored the scene to dirty=false. No scene save was performed.

### 3. MCP dynamic tools — Particle Editor

![Emission rate changed from 65 to 195, then undone](../Images/Tutorials/mcp-particle-undo.gif)

[MP4 (13 seconds)](../Images/Tutorials/mcp-particle-undo.mp4) · [MCP guide](TerminalConsoleAndAIGuide.md). An actual MCP stdio connection listed 76 tools in this particular project (59 static and 17 dynamic). Call particle_get_state to inspect the emitter, particle_transport to play, particle_edit_emitter to change emitter 1 from 65 to 195, and editor_ui_history to Undo. The original rate 65 and dirty=false were confirmed; no resource save was performed.

### 4. Material Editor preview

![Material editor preview shapes and pipeline settings](../Images/Tutorials/material-preview.gif)

[MP4 (20 seconds, edited highlights)](../Images/Tutorials/material-preview.mp4) · [Full-resolution still](../Images/Tutorials/material-preview.png)

[Material guide](MaterialEditor.md). Open a material resource from Content Browser or with editor_ui_open_asset to inspect the preview and pipeline settings. The retake compares shaderball, cube, sphere, and shaderball again, including target focus and zoom, without modifying the material. The editor panels and splitters were physically enlarged before recording; use full-screen MP4 playback on small displays.

[Capture notes and credits](../Images/Tutorials/README.md)

Most detailed system guides are currently in Korean. A demonstration of one scene or build is not a claim of platform-wide support. Compare performance only under matched build, scene, camera, resolution and settings; distinguish actual recording from still images.
