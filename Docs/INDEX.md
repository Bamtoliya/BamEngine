# BamEngine 문서 색인

AI 에이전트와 개발자를 위한 로컬 우선 탐색 경로. 먼저 작업 영역 하나를 선택하고 관련 절만 읽는다. 전체 문서 일괄 로딩은 피한다. 권한 규칙은 [AGENTS.md](../AGENTS.md)를 따른다.

| 작업 영역 | 진입점 |
| --- | --- |
| 도메인 온톨로지·코드 인덱스 | [Ontology](./Ontology/README.md) · [domain_ontology.json](./Ontology/domain_ontology.json) |
| 개발 규칙·모듈 경계·리플렉션 | [Guidelines](./Guidelines/INDEX.md) |
| 현행 구조·기술 계약 | [Technical](./Technical/INDEX.md) |
| 개발 계획·요구사항·우선순위 | [Plans](./Plans/INDEX.md) |
| 구성·패키징·플랫폼 | [Build](./Build/INDEX.md) |
| 검증 절차·기준 장면·복구 | [Testing](./Testing/INDEX.md) |
| 기술 연구 원본(필요할 때만) | [Research](./Research/INDEX.md) |
| 구현 기록·과거 평가 | [History](./History/INDEX.md) |
| 공개 API | [APIReference](APIReference/README.md) |
| 사용자·제작 흐름 | [UserGuide](UserGuide/README.md) |
| 셰이더 ABI·슬롯 | [Shader](Shader/BINDING_LAYOUT.md) |
| 실행 샘플 | [Samples](Samples/) |
| 문서 이미지 | [Images](Images/README.md) |
| ProjectSlime 개발 | [Stage plan](ProjectSlimeStageDevelopmentPlan.md) |
| v0.1 Alpha 릴리즈 노트·제약 | [ReleaseNotes_v0.1_Alpha.md](ReleaseNotes_v0.1_Alpha.md) |

- [문서 최신화·검증 범위 기록 (2026-12-23)](History/DocumentationSync-2026-12-23.md)

## 탐색 규칙

- 넓은 구조 파악·기능 위치 탐색: `python Tools/Ontology/bam_ontology.py query "<키워드>"` 또는 [Ontology](./Ontology/README.md)로 도메인·문서·진입 파일을 먼저 압축한다.
- 구현·버그·리뷰: 관련 지침 → 기술 명세/활성 계획 → API/코드 → 검증 기준.
- 구현 이력은 기능명·날짜·커밋으로 검색하고 관련 구간만 읽는다. 예: `rg -n "RenderGraph" Docs/History/ImplementationLog.md`.
- Notion은 설계·연구·우선순위·게임 기획이 필요한 경우에만 조회한다. Git의 구현 계약과 검증 기록을 우선 확인하고 불일치는 명시한다.
- [설계 문서 DB](https://app.notion.com/p/43190b2f7c8f81aab22bd242703b99fa) · [기술 연구 DB](https://app.notion.com/p/43190b2f7c8f8196a4bfd54425508ad9) · [Git/Notion 경로 대응](https://app.notion.com/p/43190b2f7c8f818bbca4d9ce11cc4752)
- 문서 운영의 결정과 배경은 [Notion 문서 운영 정책](https://app.notion.com/p/43190b2f7c8f81c68d33d0e561022dd7)에서 확인한다. 협업 규칙의 적용 기준은 [AGENTS.md 13절](../AGENTS.md#13-연속-작업의-진행-보고와-마무리), 제안 배경은 [제작자 코드 이해 및 통제력 회복](https://app.notion.com/p/43390b2f7c8f81ee9acee6831931a298)에서 확인한다.
- 한국어 [README](README.md) / English [README](README.en.md). 새 문서 또는 이동 경로는 해당 색인과 참조 링크를 함께 갱신한다.
