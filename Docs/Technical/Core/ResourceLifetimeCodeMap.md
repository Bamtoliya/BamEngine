# 리소스 수명 코드 지도

**마지막 `ResourceHandle<T>`를 놓아도 리소스가 남는 이유**는 등록 시 매니저가 기본 참조 하나를 갖기 때문이다. 반대로 강제 삭제가 일어나면 핸들 변수가 남아 있어도 객체에 접근할 수 없다. 씬 파일에서 어떤 리소스를 선택하는지는 [씬 리소스 참조 지도](SceneResourceReferenceCodeMap.md)를 본다.

## 메시 하나를 따라 읽기

1. [ResourceManager.inl](../../../Engine/Source/Resource/Public/ResourceManager.inl)의 `LoadResource<Mesh>`는 소유 스레드에서 정규화한 키로 기존 슬롯을 찾는다. 적중하면 타입과 참조 획득을 확인한다. 실패하면 빈 핸들을 반환한다. 키가 없으면 아카이브를 시도하고, 결과가 없을 때 원본에서 생성한다.
2. [ResourceManager.cpp](../../../Engine/Source/Resource/Private/ResourceManager.cpp)의 `AddResourceInternal → AllocateSlot`은 슬롯에 새 세대를 부여하고 기본 참조 1개를 설정한다. 등록 키·포인터·타입별 색인이 같은 슬롯을 가리킨다. `Handle`은 슬롯 번호와 세대를 담으며 복사해도 참조 수가 늘지 않는다.
3. [ResourceHandle.inl](../../../Engine/Source/Resource/Public/ResourceHandle.inl)의 `ResourceHandle<Mesh>(handle)`은 `TryAddRefResource`에서 세대와 실제 타입 등을 확인한 뒤 참조를 추가한다. 최초 반환 시 2개, 한 번 복사하면 3개다. 이동은 참조를 넘긴다. 두 핸들을 모두 `Reset()`하면 기본 참조 1개가 남고 유휴 시간이 시작된다.
4. `ReleaseManagerReference`는 소유 스레드에서 기본 참조를 한 번만 제거한다. 외부 참조가 남으면 슬롯도 유지된다. 일반 `ReleaseResource`로는 기본 참조를 제거할 수 없다. `GetResource`는 소유 스레드 밖에서 null을 반환하므로 핸들 유효성만으로 포인터 접근을 판단하지 않는다.

## 수거 허용 수와 실제 삭제 수가 다를 때

[ResourceDiagnostics.cpp](../../../Engine/Source/Resource/Private/ResourceDiagnostics.cpp)의 `GetMetrics`는 슬롯 단위로 센다. 핸들을 복사해도 `ReferencedResources`는 그대로다. [ResourceSlot](../../../Engine/Source/Resource/Public/ResourceManager.h)의 `GetExternalRefCount`는 매니저 기본 참조를 제외하고, `IsManagerOnly`는 기본 참조 하나만 남았는지 판정한다.

| 메시 하나의 상태 | CacheEvictableResources 기여분 | CollectUnusedResources 결과 |
| --- | --- | --- |
| 수거 허용, 외부 핸들 보유 | 0 | 유지 |
| 마지막 외부 핸들 반납, 최소 유휴 시간 미달 | 1 | 유지 |
| 최소 유휴 시간 충족, 스트림 슬롯 1 | 1 | 유지 |
| 최소 유휴 시간 충족, 스트림 슬롯 0 | 1 | 수거 한도 안에서 재검사 후 삭제 |

키 변경이나 수거 허용 설정이 거부되면 `FindActiveSlotLocked`에서 인덱스 범위, 활성 상태, 세대, 객체 포인터를 확인한다. 조회·참조 획득·반납도 이 판정을 거친다. 잠금과 소유 스레드 제한은 각 호출부에서 확인한다. 기본 참조를 이미 제거했다면 외부 핸들로 접근할 수 있어도 수거 허용 설정은 거부된다.

## 삭제 시점을 찾는 법

| 관찰한 상황 | [ResourceManager.cpp](../../../Engine/Source/Resource/Private/ResourceManager.cpp)에서 따라갈 경로 |
| --- | --- |
| 참조 수가 0이 됨 | `ReleaseReference → FreeSlotInternal`이 잠금 안에서 색인을 지우고 슬롯을 무효화한다. 소유 스레드는 잠금을 푼 뒤 `Free()`와 `delete`를 수행한다. 작업 스레드는 포인터를 `m_DeferredDeletes`에 넣는다. 슬롯을 먼저 재사용해도 새 세대가 부여된다. |
| 작업 스레드에서 놓은 객체가 아직 남음 | 소유 스레드의 `FlushDeferredDeletes`가 대기열을 분리해 잠금 밖에서 삭제한다. [Runtime::Render](../../../Engine/Source/Runtime/Private/Runtime.cpp) 진입부와 [프로젝트 전환](../../../Editor/Source/Project/Private/ProjectSessionManager.cpp)의 `UnloadProjectScopedResources` 전후를 확인한다. |
| 기본 참조만 남음 | 기본값은 수거 제외다. `SetCacheEvictable`로 허용하고 `CollectUnusedResources`를 호출해야 한다. 스트림 슬롯이 0이고 최소 유휴 시간을 채운 후보부터 오래된 순으로 세대·유휴 시작 시각·조건을 다시 확인한다. [선언부](../../../Engine/Source/Resource/Public/ResourceManager.h)의 기본 한도는 64개, 최소 유휴 시간은 30초다. |
| 외부 참조가 있는데 무효화됨 | `DestroyResource`는 지정 객체를, `UnloadProjectScopedResources`는 프로젝트·마운트 범위 객체를 참조 수와 무관하게 제거한다. `ClearResources`와 종료 시 `ReleaseAllResources`는 슬롯과 지연 삭제 대기열을 모두 비운다. 이전 포인터를 재사용하지 않는다. |

## 등록 실패 시 누가 정리하는가

- `CheckRegistrationLocked → CompleteRegistrationDecision`에서 동일 포인터·동일 키는 기존 핸들을 반환한다. 이미 소유한 객체를 다른 키로 등록하거나 삭제 대기 객체를 다시 등록하면 삭제 없이 거부한다.
- 같은 키에 다른 신규 객체가 들어오면 신규 객체를 정리한다. 실제 타입이 같으면 기존 핸들을 주고, 다르면 빈 핸들을 준다. 소유 스레드 밖의 `AddResourceInternal`과 `RegisterPreparedResource`는 이 판정 전에 반환하므로 신규 객체를 정리하지 않는다.
- `RegisterPreparedResource`는 사전 판정 후 잠금 밖에서 GPU 업로드를 수행하고 성공하면 등록 조건을 다시 검사한다.
- 아카이브 객체 복원 실패, GPU 업로드 실패, 슬롯 할당 실패 시 잠금 밖에서 `DestroyUnregisteredResource`를 호출한다. 이미 매니저가 소유한 객체면 삭제를 거부한다. 신규 객체는 `Free()`를 호출하기 전에 소유 표시를 설정해 콜백이 같은 포인터를 다시 등록하거나 삭제하지 못하게 한다. 이때 소유 표시만으로 등록된 슬롯이 있다고 판단하면 안 된다.

## 검사와 미확인 범위

[ResourceHandleCheck.cpp](../../../Engine/examples/ResourceHandleCheck.cpp)에서 증상에 맞는 검사부터 읽는다.

| 확인할 계약 | 검사 함수 |
| --- | --- |
| 기본 참조, 복사 전후의 참조 통계와 무효 핸들 | `CheckReferenceCounting`, `CheckInvalidHandleCopy` |
| 중복 키, 소유권, 키 변경 | `CheckDuplicateRegistration`, `CheckResourceOwnership`, `CheckResourceKeyRename` |
| 작업 스레드 해제와 슬롯 재사용 | `CheckWorkerThreadRelease`, `CheckDeferredDeletionSlotReuse` |
| JSON·BEVE 값 복원 거부 후 해제와 같은 키 재시도 | `CheckResourceArchiveContext` |
| 업로드 실패 후 재등록 거부, 첫 후보 해제 중 다른 후보 재참조 | `CheckResourceCleanupReentry` |
| 유휴 시간, 수거 제외, 외부 참조 유지, 스트림 슬롯 1 → 0 | `CheckResourceCacheCollection` |
| 전체 해제, 종료, 재생성 후 이전 세대의 키·수거 정책 변경 거부 | `CheckManagerClearResources`, `CheckManagerShutdown`, `CheckManagerRecreation` |

정적 확인 범위에서 `Engine/Source`, `Editor/Source`, `Client/Source`에는 `SetCacheEvictable`과 `CollectUnusedResources`의 직접 호출이 없다. 검사는 두 API와 스트림 슬롯 값을 직접 제어한다. 실제 스트리밍 작업과 슬롯 번호·세대 한도 소진은 재현하지 않는다.

`ResourceHandleCheck`에서 잘못된 Value의 복원 실패와 `Cleanup.UploadFailure` 재등록 거부 로그는 의도된 결과다. 두 캐시 후보 중 하나가 해제될 때 다른 하나를 참조하면 첫 수거에서 1개, 그 참조를 놓은 뒤 두 번째 수거에서 1개가 제거되어야 한다.
