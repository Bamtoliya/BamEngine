#pragma once

#include "Animation.h"
#include "Skeleton.h"
#include <unordered_map>
#include <vector>

BEGIN(Engine)

enum class ERetargetTranslation
{
	Ignore,				// 위치 키를 만들지 않아 대상 바인드 위치를 유지한다.
	ScaleByBoneLength	// 바인드 대비 이동량을 (대상 본 길이 / 원본 본 길이)로 스케일한다.
};

struct RetargetOptions
{
	// 대상 본 이름 -> 원본 본 이름. 정규화(소문자, 접두사 제거) 후 비교하며 이름 비교보다 우선한다.
	std::unordered_map<wstring, wstring> explicitMap;
	// 비교 전에 이름 앞에서 제거할 접두사(예: L"mixamorig:"). 대소문자 무시.
	std::vector<wstring> stripPrefixes;
	ERetargetTranslation translation = ERetargetTranslation::ScaleByBoneLength;
};

struct RetargetResult
{
	// Animation::Create(&desc)에 그대로 넘길 수 있다. Key/Path는 호출자가 채운다.
	AnimationCreateDesc desc;
	// 원본 클립에서 대응 트랙을 찾지 못해 바인드 포즈로 남는 대상 본 이름.
	std::vector<wstring> unmatchedBones;
};

// 원본 클립을 대상 스켈레톤의 본 이름으로 다시 쓴 클립 데이터를 만든다. 평가기는 이름으로 트랙을 찾으므로
// 결과 클립은 기존 재생 경로(AnimationEvaluator, AnimatorComponent)를 수정 없이 사용한다.
class ENGINE_API AnimationRetarget
{
public:
	static RetargetResult Build(const Animation& source, const Skeleton& sourceSkeleton, const Skeleton& targetSkeleton, const RetargetOptions& options = {});
};

END
