# Tutorial media / 시연 자료

Actual local DemoProject capture on 2026-12-23 (Windows, DX12, Release Editor). The running binary predates some latest source changes; these clips describe the observed build, not a full validation of commit b75a19b5.

| Asset | What was actually observed |
| --- | --- |
| nature-game-view.mp4/.gif/.jpg | PIE Game View, waterfall, lake, foliage; cropped from OBS window capture. PIE returned to Edit. |
| mcp-scene-undo.mp4/.gif | Real MCP stdio session: temporary entity created and selected, one Undo, dirty=false; no scene save. |
| mcp-particle-undo.mp4/.gif | Real MCP stdio session: 76 tools, Particle Editor preview, emission 65 → 195 → 65, dirty=false; no resource save. |
| material-preview.mp4/.gif/.png | Enlarged Material Editor; actual metal-material shaderball, cube, sphere and target focus/zoom; cut from recorded footage, no material edits. |

MP4: H.264 / Rec.709 tagged, silent, 30 fps output (recording was 1080p60; output FPS is not measured engine FPS). GIFs are reduced previews. No artificial motion is added. The Game View is cropped below the demo HUD; colors have not been calibrated against an HDR display. The short nature clip is not an assertion that the intermittent lighting/shadow issue is fixed.

Spout2 DX12 direct game-frame output was attempted, but the Editor reported that the active native device and command queue were unavailable; window capture was used instead. This is not an OBS connection failure.

DemoProject asset credits (according to the project's third-party notices): [Poly Haven](https://polyhaven.com/) — CC0 nature models, HDRI and textures; [Kenney Particle Pack](https://kenney.nl/assets/particle-pack) — CC0 particle textures. [CC0 1.0](https://creativecommons.org/publicdomain/zero/1.0/). Only captured visual output is included here; no third-party raw asset files are redistributed by these clips.

## Recording readability / 촬영 가독성 기준

- Resize actual panel windows and splitters before recording; keep active controls, preview and result visible at the same time. The particle panel was enlarged from roughly 1280×760 to 2820×1630, the material panel to 2836×1666, and the Hierarchy/Inspector widths to roughly 1040/1090 pixels. Increase UI scale and font size temporarily if needed.
- Capture the panel directly; do not substitute post-recording zoom for an enlarged UI layout. Use 1920-wide MP4 and 1200-wide GIF previews for these editor retakes. Check legibility in the exported asset and on mobile playback before publishing; hold before/after values long enough to read, and restore ordinary editor settings afterward.
- 촬영 전 실제 패널·분할 영역을 확대하고 글자 크기를 조절한다. 작업 중인 속성·프리뷰·결과가 한 화면에 보이도록 배치하며, 단순 사후 확대만으로 대체하지 않는다. 1080p급 원본과 삽입 GIF의 가독성을 확인하고 모바일에서도 확인한 뒤 게시한다. 조작 전·후 충분히 정지하고 촬영 후 일상 편집 환경을 복원한다.
