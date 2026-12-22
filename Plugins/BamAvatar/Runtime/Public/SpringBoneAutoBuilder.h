#pragma once

#include "Engine_API.h"
#include "HumanoidBoneMap.h"
#include "Skeleton.h"
#include "SpringBone.h"

#include <string>
#include <vector>

namespace Engine::Avatar
{
	// VRoid/VRM/일반 스켈레톤에서 SpringBone 보조 물리 체인과 신체 충돌체를 자동 구성하거나,
	// 원본 .vrm 파일(VRM 0.x secondaryAnimation / VRM 1.0 VRMC_springBone)의 정확한 메타데이터를 읽어온다.
	class ENGINE_API SpringBoneAutoBuilder
	{
	public:
		// 별도 .vrm 파일 없이 임포트된 Skeleton 본 계층과 명명 규칙(J_Sec_*, Hair*, Skirt* 등)만으로
		// SpringBone 관절 체인과 휴머노이드 신체 충돌체(머리/가슴/골반/팔/다리)를 자동 생성한다.
		static void BuildFromSkeleton(const Skeleton& skeleton, const HumanoidBoneMap& humanoidMap, std::vector<SpringBoneJointDesc>& outJoints, std::vector<SpringBoneCollider>& outColliders);

		// .vrm(GLB) 파일의 JSON 청크에서 VRM 1.0(VRMC_springBone) 또는 VRM 0.x(VRM.secondaryAnimation)를 파싱해
		// Skeleton 본 인덱스와 관절별 colliderMask에 매핑한다.
		static bool LoadFromVrmFile(const std::string& vrmPath, const Skeleton& skeleton, std::vector<SpringBoneJointDesc>& outJoints, std::vector<SpringBoneCollider>& outColliders, std::string& outError);

		// Skeleton 리소스 경로(<Stem>_Skeleton.bamskel 등) 주변에서 동일 스템의 원본 .vrm 파일을 자동 탐색한다.
		// 찾지 못하면 빈 문자열을 반환한다.
		static std::string TryFindCompanionVrmPath(const Skeleton& skeleton);
	};
}
