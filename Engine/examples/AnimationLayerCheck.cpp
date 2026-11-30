// 애니메이션 노티파이 검출, 본 마스크 가중치, 레이어 합성, 레이어 제어 API의 순수 로직 검사.
#include "AnimationEvaluator.h"
#include "AnimatorComponent.h"
#include "AnimatorPoseUpdate.h"
#include "AnimatorStateMachine.h"
#include "BoneMask.h"
#include "ResourceManager.h"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace
{
	using namespace Engine;

	bool Near(float a, float b, float eps = 1e-4f) { return std::abs(a - b) <= eps; }

	bool Fail(const char* message)
	{
		std::cerr << "[FAIL] " << message << '\n';
		return false;
	}

	bool WeightsEqual(const std::vector<float>& actual, const std::vector<float>& expected)
	{
		if (actual.size() != expected.size()) return false;
		for (size_t i = 0; i < actual.size(); ++i)
		{
			if (!Near(actual[i], expected[i])) return false;
		}
		return true;
	}

	// 모든 뼈에 같은 X 위치를 주는 상수 클립. 길이는 1초(TicksPerSecond 1, Duration 1)다.
	ResourceHandle<Animation> MakeClip(ResourceManager& manager, const std::wstring& key, float x)
	{
		AnimationCreateDesc desc{};
		desc.Key = key;
		desc.Path = key;
		desc.Name = key;
		desc.Duration = 1.0;
		desc.TicksPerSecond = 1.0;
		for (const wchar_t* bone : { L"Root", L"Spine", L"Arm", L"Leg" })
		{
			AnimationTrack track{};
			track.TargetBoneName = bone;
			VectorKeyframe position{};
			position.Value = vec3(x, 0.0f, 0.0f);
			track.PositionKeyframes.push_back(position);
			desc.Tracks.push_back(track);
		}

		auto* clip = Animation::Create(&desc);
		return clip ? manager.AddResource<Animation>(key, clip) : ResourceHandle<Animation>{};
	}

	std::string EventNames(std::vector<AnimNotifyEvent> events)
	{
		std::vector<std::string> names;
		for (const auto& event : events) names.push_back(event.notifyName);
		std::ranges::sort(names);
		std::string joined;
		for (const auto& name : names) joined += (joined.empty() ? "" : ",") + name;
		return joined;
	}

	std::vector<float> TranslationX(const std::vector<mat4>& matrices)
	{
		std::vector<float> values;
		for (const auto& matrix : matrices) values.push_back(matrix[3].x);
		return values;
	}

	bool CheckBoneMask(const Skeleton& skeleton)
	{
		BoneMask mask;
		mask.rootBoneName = L"Spine";
		mask.includeChildren = true;
		mask.BuildWeights(skeleton);
		if (!WeightsEqual(mask.boneWeights, { 0.0f, 1.0f, 1.0f, 0.0f }))
			return Fail("Mask with children must cover the root bone and its descendants only.");

		mask.includeChildren = false;
		mask.BuildWeights(skeleton);
		if (!WeightsEqual(mask.boneWeights, { 0.0f, 1.0f, 0.0f, 0.0f }))
			return Fail("Mask without children must cover only the root bone.");

		mask.rootBoneName = L"Missing";
		mask.BuildWeights(skeleton);
		if (!WeightsEqual(mask.boneWeights, { 0.0f, 0.0f, 0.0f, 0.0f }))
			return Fail("A missing root bone must produce an all-zero mask.");

		mask.rootBoneName.clear();
		mask.BuildWeights(skeleton);
		if (!WeightsEqual(mask.boneWeights, { 0.0f, 0.0f, 0.0f, 0.0f }))
			return Fail("An empty root bone name must produce an all-zero mask.");

		// 설정이 바뀌면 같은 스켈레톤에서도 가중치를 다시 만들어야 한다. 에디터는 루트 뼈 이름을 재생 중에 바꾼다.
		mask.rootBoneName = L"Spine";
		mask.includeChildren = true;
		mask.EnsureWeights(skeleton);
		if (!WeightsEqual(mask.boneWeights, { 0.0f, 1.0f, 1.0f, 0.0f }))
			return Fail("EnsureWeights did not build the initial mask.");

		mask.rootBoneName = L"Leg";
		mask.EnsureWeights(skeleton);
		if (!WeightsEqual(mask.boneWeights, { 0.0f, 0.0f, 0.0f, 1.0f }))
			return Fail("EnsureWeights kept stale weights after the root bone changed.");

		mask.rootBoneName = L"Spine";
		mask.includeChildren = false;
		mask.EnsureWeights(skeleton);
		if (!WeightsEqual(mask.boneWeights, { 0.0f, 1.0f, 0.0f, 0.0f }))
			return Fail("EnsureWeights kept stale weights after includeChildren changed.");
		return true;
	}

	bool CheckMaskedPose(const Skeleton& skeleton, const Animation& base, const Animation& layer)
	{
		std::vector<BoneLocalPose> pose;
		const std::vector<float> weights{ 0.0f, 1.0f, 0.5f, 0.0f };

		AnimationEvaluator::EvaluateLocalPose(base, skeleton, 0.0f, pose);
		AnimationEvaluator::ApplyMaskedLocalPose(layer, 0.0f, weights, 0.5f, skeleton, pose);
		const float half[] = { 0.0f, 5.0f, 2.5f, 0.0f };
		for (size_t i = 0; i < 4; ++i)
		{
			if (pose.size() != 4 || !Near(pose[i].Position.x, half[i]))
				return Fail("Layer alpha and mask weight must multiply when blending a bone.");
		}

		AnimationEvaluator::EvaluateLocalPose(base, skeleton, 0.0f, pose);
		AnimationEvaluator::ApplyMaskedLocalPose(layer, 0.0f, weights, 0.0f, skeleton, pose);
		for (const auto& bone : pose)
		{
			if (!Near(bone.Position.x, 0.0f)) return Fail("A zero layer alpha must leave the base pose untouched.");
		}

		AnimationEvaluator::EvaluateLocalPose(base, skeleton, 0.0f, pose);
		AnimationEvaluator::ApplyMaskedLocalPose(layer, 0.0f, weights, 7.0f, skeleton, pose);
		if (!Near(pose[1].Position.x, 10.0f) || !Near(pose[2].Position.x, 5.0f))
			return Fail("A layer alpha above one must clamp to one.");

		std::vector<BoneLocalPose> wrongSize(2);
		AnimationEvaluator::ApplyMaskedLocalPose(layer, 0.0f, weights, 1.0f, skeleton, wrongSize);
		if (!wrongSize.empty()) return Fail("A pose that does not match the skeleton must be rejected.");

		std::vector<mat4> matrices;
		AnimationEvaluator::EvaluateMaskedSkinningMatrices(base, 0.0f, layer, 0.0f, { 0.0f, 1.0f, 1.0f, 0.0f }, 1.0f, skeleton, matrices);
		if (!WeightsEqual(TranslationX(matrices), { 0.0f, 10.0f, 20.0f, 0.0f }))
			return Fail("Masked skinning matrices must accumulate the overridden parent offsets.");
		return true;
	}

	bool CheckLayerApi(const ResourceHandle<Animation>& layerClip)
	{
		AnimatorComponent animator;
		if (animator.FindLayer("Upper") || !Near(animator.GetLayerWeight("Upper"), 0.0f))
			return Fail("An unknown layer must not be found and must report weight zero.");

		animator.PlayLayer("Upper", layerClip, 0.8f, false);
		const auto* layer = animator.FindLayer("Upper");
		if (!layer || !layer->isPlaying || !Near(layer->weight, 0.8f) || !Near(layer->currentTime, 0.0f))
			return Fail("PlayLayer must create a playing layer with the requested weight.");

		animator.SetLayerWeight("Upper", 3.0f);
		if (!Near(animator.GetLayerWeight("Upper"), 1.0f)) return Fail("SetLayerWeight must clamp above one.");
		animator.SetLayerWeight("Upper", -2.0f);
		if (!Near(animator.GetLayerWeight("Upper"), 0.0f)) return Fail("SetLayerWeight must clamp below zero.");
		animator.SetLayerWeight("Missing", 1.0f);
		if (animator.layers.size() != 1) return Fail("SetLayerWeight must not create layers.");

		animator.FindLayer("Upper")->currentTime = 0.5f;
		animator.StopLayer("Upper");
		if (animator.FindLayer("Upper")->isPlaying || !Near(animator.FindLayer("Upper")->currentTime, 0.0f))
			return Fail("StopLayer must stop playback and rewind the layer.");

		animator.FindLayer("Upper")->currentTime = 0.5f;
		animator.PlayLayer("Upper", layerClip, 1.0f, true);
		const auto* replayed = animator.FindLayer("Upper");
		if (animator.layers.size() != 1 || !replayed->isPlaying || !replayed->isLooping || !Near(replayed->currentTime, 0.0f))
			return Fail("PlayLayer on an existing layer must restart it without adding another.");
		return true;
	}

	bool CheckLayerSkinning(const Skeleton& skeleton, const Animation& base, const ResourceHandle<Animation>& layerClip)
	{
		AnimatorComponent animator;
		animator.PlayLayer("Upper", layerClip, 1.0f, false);
		animator.FindLayer("Upper")->mask.rootBoneName = L"Spine";

		const auto frame = [&](float dt)
		{
			AnimationEvaluator::EvaluateLocalPose(base, skeleton, 0.0f, animator.localBonePose);
			UpdateAnimatorSkinning(animator, skeleton, dt);
			return TranslationX(animator.finalBoneMatrices);
		};

		if (!WeightsEqual(frame(0.25f), { 0.0f, 10.0f, 20.0f, 0.0f }))
			return Fail("A playing layer must override the masked bones.");

		animator.FindLayer("Upper")->mask.rootBoneName = L"Leg";
		if (!WeightsEqual(frame(0.1f), { 0.0f, 0.0f, 0.0f, 10.0f }))
			return Fail("Changing the mask root while playing must change the masked bones.");

		animator.SetLayerWeight("Upper", 0.0f);
		if (!WeightsEqual(frame(0.1f), { 0.0f, 0.0f, 0.0f, 0.0f }))
			return Fail("A zero-weight layer must not affect the pose.");

		// 반복하지 않는 레이어는 클립 끝에서 멈추고, 그 프레임까지는 적용한 뒤 다음 프레임부터 기본 포즈로 돌아간다.
		animator.PlayLayer("Upper", layerClip, 1.0f, false);
		animator.FindLayer("Upper")->mask.rootBoneName = L"Spine";
		if (!WeightsEqual(frame(0.6f), { 0.0f, 10.0f, 20.0f, 0.0f }) || !animator.FindLayer("Upper")->isPlaying)
			return Fail("A non-looping layer must keep playing before the clip ends.");
		if (!WeightsEqual(frame(0.6f), { 0.0f, 10.0f, 20.0f, 0.0f }) || animator.FindLayer("Upper")->isPlaying ||
			!Near(animator.FindLayer("Upper")->currentTime, 1.0f))
			return Fail("A non-looping layer must clamp to the clip end and stop.");
		if (!WeightsEqual(frame(0.1f), { 0.0f, 0.0f, 0.0f, 0.0f }))
			return Fail("A finished layer must leave the base pose.");

		// 페이드: 가중치 0에서 올라가고, 내릴 때는 도착한 뒤 멈추며, 직접 가중치를 지정하면 페이드가 취소된다.
		animator.PlayLayer("Upper", layerClip, 1.0f, true);
		animator.RestartLayer("Upper", 1.0f, 1.0f);
		if (!Near(animator.GetLayerWeight("Upper"), 0.0f)) return Fail("A fade-in must start from weight zero.");
		frame(0.5f);
		if (!Near(animator.GetLayerWeight("Upper"), 0.5f)) return Fail("A fade-in must reach half weight at half time.");
		frame(0.6f);
		if (!Near(animator.GetLayerWeight("Upper"), 1.0f) || animator.FindLayer("Upper")->fadeTarget >= 0.0f)
			return Fail("A fade-in must stop at the target weight.");
		animator.FadeLayer("Upper", 0.0f, 0.5f, true);
		frame(0.25f);
		if (!Near(animator.GetLayerWeight("Upper"), 0.5f) || !animator.FindLayer("Upper")->isPlaying)
			return Fail("A fade-out must keep playing until it reaches zero.");
		frame(0.3f);
		if (!Near(animator.GetLayerWeight("Upper"), 0.0f) || animator.FindLayer("Upper")->isPlaying)
			return Fail("A fade-out with stopAtEnd must stop the layer at zero.");
		animator.RestartLayer("Upper", 1.0f, 1.0f);
		animator.SetLayerWeight("Upper", 0.7f);
		frame(0.5f);
		if (!Near(animator.GetLayerWeight("Upper"), 0.7f)) return Fail("SetLayerWeight must cancel a running fade.");
		return true;
	}

	AnimState MakeState(const std::string& name, const ResourceHandle<Animation>& clip, bool looping, float playRate)
	{
		AnimState state{};
		state.name = name;
		state.clip = clip;
		state.isLooping = looping;
		state.playRate = playRate;
		const struct { const char* Name; float Time; const char* Payload; } table[] = {
			{ "A", 0.25f, "" }, { "B", 0.75f, "pay" }, { "C", 1.0f, "" }, { "Z", 0.0f, "" } };
		for (const auto& row : table)
		{
			AnimNotify entry{};
			entry.name = row.Name;
			entry.triggerTime = row.Time;
			entry.payload = row.Payload;
			state.notifies.push_back(entry);
		}
		return state;
	}

	bool CheckNotifies(const Skeleton& skeleton, const ResourceHandle<Animation>& clip)
	{
		auto controller = std::make_shared<AnimatorStateMachine>();
		controller->states = {
			MakeState("Loop", clip, true, 1.0f),
			MakeState("Once", clip, false, 1.0f),
			MakeState("Fast", clip, true, 2.0f),
		};

		AnimatorRuntimeState runtime;
		std::vector<BoneLocalPose> pose;
		const auto step = [&](float dt)
		{
			runtime.UpdateLocalPose(dt, skeleton, pose);
			return runtime.PopTriggeredNotifies();
		};
		const auto bind = [&](const char* state)
		{
			controller->defaultState = state;
			runtime.BindStateMachine(controller);
		};

		// 반복 상태: 0.3 -> 0.6 -> 0.9 -> 1.2(래핑, 0.2) -> 0.3
		bind("Loop");
		if (EventNames(step(0.3f)) != "A") return Fail("Loop: crossing 0.25 must fire A once.");
		if (!EventNames(step(0.3f)).empty()) return Fail("Loop: a frame without a notify time must fire nothing.");

		const auto fireB = step(0.3f);
		if (EventNames(fireB) != "B" || fireB[0].payload != "pay" || fireB[0].stateName != "Loop" || !Near(fireB[0].triggerTime, 0.75f))
			return Fail("Loop: B must carry its payload, state name and trigger time.");

		if (EventNames(step(0.3f)) != "C,Z")
			return Fail("Loop: wrapping must fire the end notify and the start notify, and nothing between.");
		if (EventNames(step(0.1f)) != "A")
			return Fail("Loop: playback after a wrap must keep detecting notifies.");

		// 반복하지 않는 상태: 끝에서 멈추고 이미 지난 노티파이를 다시 발동하지 않는다.
		bind("Once");
		if (EventNames(step(0.6f)) != "A") return Fail("Once: first frame must fire A.");
		if (EventNames(step(0.6f)) != "B,C") return Fail("Once: clamping at the end must fire the remaining notifies.");
		if (!EventNames(step(0.6f)).empty() || !Near(runtime.GetStateTime(), 1.0f))
			return Fail("Once: a finished state must not fire notifies again.");

		// 재생 속도가 빠르면 같은 dt에 더 먼 구간을 검사한다.
		bind("Fast");
		if (EventNames(step(0.2f)) != "A") return Fail("Fast: play rate must scale the checked interval.");

		// 다시 연결하면 쌓인 이벤트를 비운다.
		bind("Loop");
		runtime.UpdateLocalPose(0.3f, skeleton, pose);
		bind("Loop");
		if (!runtime.GetTriggeredNotifies().empty()) return Fail("Binding a state machine must clear pending notifies.");
		return true;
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

	SkeletonCreateDesc skeletonDesc{};
	skeletonDesc.Key = L"AnimationLayerCheck_Skeleton";
	skeletonDesc.Path = skeletonDesc.Key;
	// Root(0) -> Spine(1) -> Arm(2), Root(0) -> Leg(3). 부모가 항상 자식보다 앞선다.
	const struct { const wchar_t* Name; int32 Parent; } boneTable[] = {
		{ L"Root", -1 }, { L"Spine", 0 }, { L"Arm", 1 }, { L"Leg", 0 } };
	for (const auto& entry : boneTable)
	{
		Bone bone{};
		bone.Name = entry.Name;
		bone.ParentIndex = entry.Parent;
		skeletonDesc.Bones.push_back(bone);
	}
	auto* skeletonResource = Skeleton::Create(&skeletonDesc);
	if (!skeletonResource) { std::cerr << "[FAIL] Skeleton creation failed.\n"; return 1; }
	auto skeleton = manager.AddResource<Skeleton>(skeletonDesc.Key, skeletonResource);
	if (!skeleton.Get()) { std::cerr << "[FAIL] Skeleton registration failed.\n"; return 1; }

	const auto base = MakeClip(manager, L"AnimationLayerCheck_Base", 0.0f);
	const auto layer = MakeClip(manager, L"AnimationLayerCheck_Layer", 10.0f);
	if (!base.Get() || !layer.Get()) { std::cerr << "[FAIL] Clip creation failed.\n"; return 1; }

	if (!CheckBoneMask(*skeleton.Get())) return 2;
	if (!CheckMaskedPose(*skeleton.Get(), *base.Get(), *layer.Get())) return 3;
	if (!CheckLayerApi(layer)) return 4;
	if (!CheckLayerSkinning(*skeleton.Get(), *base.Get(), layer)) return 5;
	if (!CheckNotifies(*skeleton.Get(), base)) return 6;

	std::cout << "[PASS] AnimationLayerCheck (BoneMask, masked pose, layer API, layer skinning, notifies)\n";
	return 0;
}
