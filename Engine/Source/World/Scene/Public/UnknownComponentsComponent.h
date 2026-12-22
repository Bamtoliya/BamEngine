#pragma once

#include "Macro.h"

#include <string>
#include <vector>

BEGIN(Engine)

// 비활성화되거나 언로드된 플러그인의 미등록 컴포넌트 직렬화 페이로드를
// 엔티티에 무손실 보존하기 위한 레코드.
struct UnknownComponentRecord
{
	std::string Type;
	bool Enabled = true;
	std::string RawDataJson = "{}";
};

// SceneArchive 역직렬화 시 ReflectionRegistry에 등록되지 않은 컴포넌트가 발견되면
// 로드 실패 대신 이 컴포넌트에 원시 JSON 데이터를 보존하고, 재저장 시 그대로 출력한다.
struct UnknownComponentsComponent
{
	std::vector<UnknownComponentRecord> Components;
};

END
