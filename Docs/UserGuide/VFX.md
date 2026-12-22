# 파티클 및 VFX

[사용자 가이드 목차](README.md)

> 기준: [main / 770e3adb](https://github.com/Bamtoliya/BamEngine/commit/770e3adb81e3a4e9ea692996df09942e74587f28), 2026-11-28 KST. 정적 조사 기반이며 빌드·실행 검증은 별도다. [상태 표기](README.md#상태-표기)

> **최신 동기화 (2026-12-23):** [현재 변경 대조 및 실습/검증 범위](#2026-12-23-최신-구현-대조-b75a19b5). 이 절이 변경된 부분에 우선하며 아래 원 작성 기준과 과거 검증 기록은 유지한다.

Content Browser의 Create Effect 및 ParticleEditorPanel/VFXEditorPanel 파일이 확인된다. ParticleEmitterComponent, ParticleEffectComponent, CompositeVFXComponent, TrailComponent를 이용하는 제작 경로를 탐색할 수 있다.

권장 실습: 작은 파티클 효과 에셋 하나를 만들고, 수명/방출량/색/크기/속도 등 실제 UI가 제공하는 설정을 조절한 다음 씬 엔티티에 연결한다. 단일 효과 검증 후 다중 효과 및 타임라인을 합친다. 효과 편집 후 저장, 재열기 및 Client 출력까지 확인한다.

## 2026-12-23 최신 구현 대조 (b75a19b5)

- 파티클(.bameffect.json)과 Composite VFX(.bamvfx.json)를 분리해 편집한다. Particle Editor에서 이미터 선택→프리뷰 재생→방출률 변경→Undo로 확인한다. 실제 DemoProject에서 65→195→65, Dirty=false가 확인됐다. [재촬영 영상](DemoAndTutorials.md#3-mcp-동적-도구--particle-editor).
- `1875392b` 구현 기록에는 Composite VFX Light 트랙 6→7→6, 0.300s 시크 및 패널 Undo, Particle Sparks 4→5→4, Dirty=false 검증이 있다. 원본 효과 저장과 전체 Client VFX 품질 검증은 별개.
- MCP에서 실제 제공 명령의 스키마를 조회하고 `particle_get_state`, `particle_edit_emitter`, `editor_ui_history`를 사용한다. [MCP](TerminalConsoleAndAIGuide.md).

## 관련 문서 및 소스

- [전체 근거 및 검토 범위](Sources.md)

