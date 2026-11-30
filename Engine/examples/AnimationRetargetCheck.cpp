// 애니메이션 리타게팅의 이름 매칭, 매칭 실패 본, 회전 변화량·이동량 전달에 대한 순수 로직 검사.
#include "AnimationEvaluator.h"
#include "AnimationRetarget.h"
#include "ResourceManager.h"
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <cmath>
#include <iostream>
#include <string>
#include <vector>

namespace
{
	using namespace Engine;

	bool Near(float a, float b, float eps = 1e-4f) { return std::abs(a - b) <= eps; }
	bool NearVec(const vec3& a, const vec3& b) { return Near(a.x, b.x) && Near(a.y, b.y) && Near(a.z, b.z); }
	bool NearQuat(const quat& a, const quat& b) { return Near(std::abs(glm::dot(a, b)), 1.0f); }

	bool Fail(const char* message)
	{
		std::cerr << "[FAIL] " << message << '\n';
		return false;
	}

	struct BoneSpec { const wchar_t* Name; int32 Parent; vec3 Pos; quat Rot; };

	ResourceHandle<Skeleton> MakeSkeleton(ResourceManager& manager, const std::wstring& key, const std::vector<BoneSpec>& specs)
	{
		SkeletonCreateDesc desc{};
		desc.Key = key;
		desc.Path = key;
		for (const auto& spec : specs)
		{
			Bone bone{};
			bone.Name = spec.Name;
			bone.ParentIndex = spec.Parent;
			bone.LocalTransform = glm::translate(mat4(1.0f), spec.Pos) * glm::mat4_cast(spec.Rot);
			desc.Bones.push_back(bone);
		}
		auto* skeleton = Skeleton::Create(&desc);
		return skeleton ? manager.AddResource<Skeleton>(key, skeleton) : ResourceHandle<Skeleton>{};
	}

	const AnimationTrack* FindTrack(const AnimationCreateDesc& desc, const std::wstring& name)
	{
		for (const auto& track : desc.Tracks)
		{
			if (track.TargetBoneName == name) return &track;
		}
		return nullptr;
	}
}

int main()
{
	using namespace Engine;

	if (!ResourceManager::Create())
	{
		std::cerr << "[FAIL] Resource manager initialization failed.\n";
		return 1;
	}
	struct ResourceScope
	{
		~ResourceScope() { ResourceManager::Destroy(); }
	} scope;
	auto& manager = ResourceManager::Get();

	const quat identity = glm::identity<quat>();
	const quat sourceSpineBind = glm::angleAxis(glm::radians(90.0f), vec3(0, 0, 1));
	const quat targetSpineBind = glm::angleAxis(glm::radians(90.0f), vec3(0, 1, 0));
	const quat twist = glm::angleAxis(glm::radians(30.0f), vec3(1, 0, 0));

	// 원본: 접두사가 붙은 이름. 대상: 대소문자가 다른 이름, 명시적 매핑 본(Wing -> Arm), 원본에 없는 본(Tail).
	auto sourceSkeleton = MakeSkeleton(manager, L"AnimationRetargetCheck_Source", {
		{ L"mixamorig:Hips", -1, vec3(0, 1, 0), identity },
		{ L"mixamorig:Spine", 0, vec3(0, 2, 0), sourceSpineBind },
		{ L"mixamorig:Arm", 1, vec3(1, 0, 0), identity } });
	auto targetSkeleton = MakeSkeleton(manager, L"AnimationRetargetCheck_Target", {
		{ L"hips", -1, vec3(0, 1, 0), identity },
		{ L"SPINE", 0, vec3(0, 4, 0), targetSpineBind },
		{ L"Wing", 1, vec3(3, 0, 0), identity },
		{ L"Tail", 0, vec3(0, 0, -5), identity } });
	if (!sourceSkeleton.Get() || !targetSkeleton.Get()) { std::cerr << "[FAIL] Skeleton creation failed.\n"; return 1; }

	AnimationCreateDesc clipDesc{};
	clipDesc.Key = L"AnimationRetargetCheck_Clip";
	clipDesc.Path = clipDesc.Key;
	clipDesc.Name = clipDesc.Key;
	clipDesc.Duration = 1.0;
	clipDesc.TicksPerSecond = 1.0;
	{
		AnimationTrack spine{};
		spine.TargetBoneName = L"mixamorig:Spine";
		QuaternionKeyframe rot{};
		rot.Value = sourceSpineBind * twist; // 원본 바인드 위에 로컬 X축 30도
		spine.RotationKeyframes.push_back(rot);
		VectorKeyframe pos{};
		pos.Value = vec3(0, 3, 0); // 바인드(0,2,0) 대비 +1
		spine.PositionKeyframes.push_back(pos);
		clipDesc.Tracks.push_back(spine);

		AnimationTrack arm{};
		arm.TargetBoneName = L"mixamorig:Arm";
		QuaternionKeyframe armRot{};
		armRot.Value = twist;
		arm.RotationKeyframes.push_back(armRot);
		clipDesc.Tracks.push_back(arm);

		AnimationTrack extra{}; // 대상에 대응 본이 없는 트랙은 버려진다.
		extra.TargetBoneName = L"mixamorig:Head";
		clipDesc.Tracks.push_back(extra);
	}
	auto* sourceClip = Animation::Create(&clipDesc);
	if (!sourceClip) { std::cerr << "[FAIL] Clip creation failed.\n"; return 1; }
	auto source = manager.AddResource<Animation>(clipDesc.Key, sourceClip);

	RetargetOptions options;
	options.stripPrefixes = { L"mixamorig:" };
	options.explicitMap[L"Wing"] = L"Arm";
	auto result = AnimationRetarget::Build(*source.Get(), *sourceSkeleton.Get(), *targetSkeleton.Get(), options);

	// 1. 이름 매칭과 매칭 실패 본
	if (result.unmatchedBones != std::vector<std::wstring>{ L"hips", L"Tail" })
		return Fail("A source bone without a track (Hips) and a missing bone (Tail) must both be unmatched."), 2;
	if (result.desc.Tracks.size() != 2 || !FindTrack(result.desc, L"SPINE") || !FindTrack(result.desc, L"Wing"))
		return Fail("Case-insensitive prefix matching and the explicit map must produce the Spine and Wing tracks."), 3;
	if (FindTrack(result.desc, L"mixamorig:Spine")) return Fail("Output tracks must use the target bone names."), 3;
	if (!Near(static_cast<float>(result.desc.Duration), 1.0f) || !Near(static_cast<float>(result.desc.TicksPerSecond), 1.0f))
		return Fail("Duration and ticks per second must carry over."), 3;

	// 2. 회전 변화량: 대상 바인드 * 원본 바인드 대비 변화량
	const auto* spineTrack = FindTrack(result.desc, L"SPINE");
	if (spineTrack->RotationKeyframes.size() != 1 || !NearQuat(spineTrack->RotationKeyframes[0].Value, targetSpineBind * twist))
		return Fail("Rotation must be the target bind rotation times the delta from the source bind."), 4;
	const auto* wingTrack = FindTrack(result.desc, L"Wing");
	if (wingTrack->RotationKeyframes.size() != 1 || !NearQuat(wingTrack->RotationKeyframes[0].Value, twist))
		return Fail("Identity binds must pass the rotation through unchanged."), 4;

	// 3. 이동량: 본 길이 비율(4/2 = 2)로 스케일. 바인드 대비 +1 -> 대상 바인드 (0,4,0) + 2
	if (spineTrack->PositionKeyframes.size() != 1 || !NearVec(spineTrack->PositionKeyframes[0].Value, vec3(0, 6, 0)))
		return Fail("Translation delta must scale by target/source bone length."), 5;

	options.translation = ERetargetTranslation::Ignore;
	auto noTranslation = AnimationRetarget::Build(*source.Get(), *sourceSkeleton.Get(), *targetSkeleton.Get(), options);
	if (!FindTrack(noTranslation.desc, L"SPINE") || !FindTrack(noTranslation.desc, L"SPINE")->PositionKeyframes.empty())
		return Fail("Ignore policy must not create position keys."), 6;

	// 4. 만든 클립을 대상 스켈레톤에서 재생: 매칭 실패 본은 바인드 포즈, 매칭된 본은 전달된 값
	result.desc.Key = L"AnimationRetargetCheck_Result";
	result.desc.Path = result.desc.Key;
	auto* retargeted = Animation::Create(&result.desc);
	if (!retargeted) { std::cerr << "[FAIL] Retargeted clip creation failed.\n"; return 1; }
	auto target = manager.AddResource<Animation>(result.desc.Key, retargeted);

	std::vector<BoneLocalPose> pose;
	AnimationEvaluator::EvaluateLocalPose(*target.Get(), *targetSkeleton.Get(), 0.0f, pose);
	if (pose.size() != 4 || !NearVec(pose[0].Position, vec3(0, 1, 0)) || !NearVec(pose[3].Position, vec3(0, 0, -5)))
		return Fail("Unmatched bones must keep the target bind pose."), 7;
	if (!NearVec(pose[1].Position, vec3(0, 6, 0)) || !NearQuat(pose[1].Rotation, targetSpineBind * twist))
		return Fail("Matched bones must play the retargeted pose on the target skeleton."), 7;

	// 5. 원본 클립은 변하지 않는다.
	if (source.Get()->GetTracks().size() != 3 || !NearQuat(source.Get()->GetTracks()[0].RotationKeyframes[0].Value, sourceSpineBind * twist))
		return Fail("The source clip must stay untouched."), 8;

	std::cout << "[PASS] AnimationRetargetCheck (name matching, unmatched bones, rotation delta, translation scale, playback)\n";
	return 0;
}
