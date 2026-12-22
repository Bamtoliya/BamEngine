# Tutorial media / 시연 자료

Actual local DemoProject capture on 2026-12-23 (Windows, DX12, Release Editor). The running binary predates some latest source changes; these clips describe the observed build, not a full validation of commit b75a19b5.

| Asset | What was actually observed |
| --- | --- |
| nature-game-view.mp4/.gif/.jpg | PIE Game View, waterfall, lake, foliage; cropped from OBS window capture. PIE returned to Edit. |
| mcp-scene-undo.mp4/.gif | Local Editor Bridge: temporary entity created and selected, one Undo, dirty=false; no scene save. |
| mcp-particle-undo.mp4/.gif | Real MCP stdio session: 76 tools, Particle Editor preview, emission 65 → 195 → 65, dirty=false; no resource save. |
| material-preview.png | Actual Material Editor metal-material preview and pipeline settings, cropped still; no edits. |

MP4: H.264 / Rec.709 tagged, silent, 30 fps output (recording was 1080p60; output FPS is not measured engine FPS). GIFs are reduced previews. No artificial motion is added. The Game View is cropped below the demo HUD; colors have not been calibrated against an HDR display. The short nature clip is not an assertion that the intermittent lighting/shadow issue is fixed.

Spout2 DX12 direct game-frame output was attempted, but the Editor reported that the active native device and command queue were unavailable; window capture was used instead. This is not an OBS connection failure.

DemoProject asset credits (according to the project's third-party notices): [Poly Haven](https://polyhaven.com/) — CC0 nature models, HDRI and textures; [Kenney Particle Pack](https://kenney.nl/assets/particle-pack) — CC0 particle textures. [CC0 1.0](https://creativecommons.org/publicdomain/zero/1.0/). Only captured visual output is included here; no third-party raw asset files are redistributed by these clips.
