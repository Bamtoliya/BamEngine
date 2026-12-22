#pragma once

#include "AvatarTrackingTypes.h"
#include "Engine_API.h"
#include "Types.h"

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace Engine::Avatar
{
	struct ENGINE_API Avatar2DParameterDesc
	{
		std::string id;
		f32 minVal = 0.0f;
		f32 maxVal = 1.0f;
		f32 defaultVal = 0.0f;
	};

	// 특정 파라미터 값에서의 정점 변위 키 형태.
	struct ENGINE_API Avatar2DKeyform
	{
		f32 paramValue = 0.0f;
		std::vector<vec2> vertexOffsets;
	};

	// 계층형 회전 디포머 (예: 머리 기울기, 팔 회전).
	struct ENGINE_API Avatar2DRotationDeformer
	{
		std::string id;
		std::string parentDeformerId;
		vec2 pivot = vec2(0.0f);
		std::string driverParamId;
		f32 minAngleRad = -0.5f;
		f32 maxAngleRad = 0.5f;
	};

	// 2x2 쌍선형 케이지 워프 디포머 (예: 2.5D 좌우 고개 돌리기, 볼 눌림).
	// cornerDeltas 순서: [0]=BL(0,0), [1]=BR(1,0), [2]=TL(0,1), [3]=TR(1,1).
	struct ENGINE_API Avatar2DWarpDeformer
	{
		std::string id;
		std::string parentDeformerId;
		vec2 boundsMin = vec2(-1.0f);
		vec2 boundsMax = vec2(1.0f);
		std::string driverParamId;
		std::array<vec2, 4> cornerDeltas = { vec2(0.0f), vec2(0.0f), vec2(0.0f), vec2(0.0f) };
	};

	// 2D 아바타 파츠 1개(메시, 그리기 순서, 클리핑 마스크, 파라미터별 키 형태).
	struct ENGINE_API Avatar2DPartDesc
	{
		std::string id;
		std::string texturePath;
		std::string parentDeformerId;
		int32 drawOrder = 0;
		f32 opacity = 1.0f;
		std::string clippingMaskPartId;
		bool visible = true;

		std::vector<vec2> baseVertices;
		std::vector<vec2> uvs;
		std::vector<uint32> indices;
		std::unordered_map<std::string, std::vector<Avatar2DKeyform>> paramKeyforms;
	};

	// 공통 AvatarTrackingFrame(3D와 공유)의 블렌드쉐이프 또는 머리 오일러 각을 2D 파라미터로 연결한다.
	struct ENGINE_API Avatar2DTrackingBinding
	{
		// "headYaw", "headPitch", "headRoll" 또는 임의 블렌드쉐이프 이름("eyeBlinkLeft", "jawOpen" 등)
		std::string sourceKey;
		std::string targetParamId;
		f32 scale = 1.0f;
		f32 offset = 0.0f;
		bool invert = false;
	};

	// 독자 2D 아바타 에셋 포맷 (.bamavatar2d.json, 제작 원본과 실행 데이터 분리).
	struct ENGINE_API Avatar2DModelAsset
	{
		std::string format = "bam_avatar2d_v1";
		std::string name;
		std::vector<Avatar2DParameterDesc> parameters;
		std::vector<Avatar2DRotationDeformer> rotationDeformers;
		std::vector<Avatar2DWarpDeformer> warpDeformers;
		std::vector<Avatar2DPartDesc> parts;
		std::vector<Avatar2DTrackingBinding> trackingBindings;

		[[nodiscard]] bool Validate(std::string& outError) const;
		bool SaveToJsonString(std::string& outJson, std::string& outError) const;
		bool LoadFromJsonString(std::string_view jsonText, std::string& outError);
		bool SaveToFile(std::string_view filePath, std::string& outError) const;
		bool LoadFromFile(std::string_view filePath, std::string& outError);
	};

	// 매 프레임 변형 평가 후 렌더러에 제출할 2D 파츠 결과.
	struct ENGINE_API Avatar2DEvaluatedPart
	{
		std::string id;
		std::string texturePath;
		std::string clippingMaskPartId;
		int32 drawOrder = 0;
		f32 opacity = 1.0f;
		std::vector<vec2> deformedVertices;
		std::vector<vec2> uvs;
		std::vector<uint32> indices;
	};

	// 독자 2D 아바타 런타임 평가기 (파라미터 보간 + 계층 회전/워프 디포머 + 숨김 파츠 생략).
	class ENGINE_API Avatar2DRuntime
	{
	public:
		Avatar2DRuntime() = default;

		bool LoadAsset(const Avatar2DModelAsset& asset, std::string& outError);
		[[nodiscard]] bool IsLoaded() const { return m_Loaded; }

		void ResetParametersToDefault();
		bool SetParameter(std::string_view paramId, f32 value);
		[[nodiscard]] f32 GetParameter(std::string_view paramId) const;
		bool SetPartVisible(std::string_view partId, bool visible);

		// 3D 아바타와 동일한 공통 AvatarTrackingFrame을 2D 파라미터로 변환해 적용한다.
		void ApplyTrackingFrame(const AvatarTrackingFrame& frame);

		// drawOrder 오름차순으로 숨김/투명 파츠를 생략하고 변형된 2D 정점을 평가한다.
		void Evaluate(std::vector<Avatar2DEvaluatedPart>& outParts) const;

	private:
		vec2 ApplyDeformerChain(vec2 p, const std::string& deformerId) const;

	private:
		bool m_Loaded = false;
		Avatar2DModelAsset m_Asset{};
		std::unordered_map<std::string, f32> m_ParamValues;
		std::unordered_map<std::string, Avatar2DParameterDesc> m_ParamDescs;
		std::unordered_map<std::string, std::size_t> m_RotDeformerById;
		std::unordered_map<std::string, std::size_t> m_WarpDeformerById;
		std::unordered_map<std::string, bool> m_PartVisibility;
	};
}
