#pragma once

#include "Base.h"
#include "RHIBlendTypes.h"

BEGIN(Engine)
using RenderPassID = uint32;
constexpr RenderPassID INVALID_PASS_ID = 0xFFFFFFFF;

ENUM()
enum class ERenderSortType
{
	None = 0,
	FrontToBack = 1,
	BackToFront = 2,
};

ENUM()
enum class ERenderPassLoadOperation : uint8
{
	RPLO_Load,
	RPLO_Clear,
	RPLO_Discard,
};

ENUM()
enum class ERenderPassStoreOperation : uint8
{
	RPSO_Store,
	RPSO_Discard,
	RPSO_Resolve,
	RPSO_ResolveAndStore,
};

ENUM()
enum class ERenderPassType : uint8
{
	Custom = 0,
	Geometry,
	Lighting,
	Shadow,
	Forward,
	ForwardTransparent,
	PostProcess,
	UI,
	Distortion,
	WaterPreTAA,
	WaterComposite,
};

ENUM()
enum class EWaterTemporalStage : uint8
{
	None = 0,
	PreTAAVelocityAndRefraction,
	PostTAAWaterSurface,
	PostTAAUnderwaterComposite,
};

ENUM()
enum class ERenderPassClearFlag : uint8
{
	None = 0,
	Color = 1 << 0,
	Depth = 1 << 1,
	Stencil = 1 << 2,
};

ENABLE_BITMASK_OPERATORS(ERenderPassClearFlag)

STRUCT()
struct RenderPassDesc
{
	uint32 priority = { 0 };
	RenderPassID ID = INVALID_PASS_ID;
	wstring name = { L"" };
	wstring depthStencilName = { L"" };
	std::vector<wstring> renderTargetNames;
	ERenderSortType sortType = ERenderSortType::None;
	ERenderPassClearFlag clearFlag = ERenderPassClearFlag::Color | ERenderPassClearFlag::Depth | ERenderPassClearFlag::Stencil;
	ERenderPassLoadOperation loadOperation = ERenderPassLoadOperation::RPLO_Load;
	ERenderPassStoreOperation storeOperation = ERenderPassStoreOperation::RPSO_Store;
	ERenderPassLoadOperation stencilLoadOperation = ERenderPassLoadOperation::RPLO_Load;
	ERenderPassStoreOperation stencilStoreOperation = ERenderPassStoreOperation::RPSO_Store;
	vec4 overrideClearColor = vec4(0.0f, 0.0f, 0.0f, -1.0f);
	ERenderPassType passType = ERenderPassType::Custom;
	EBlendMode acceptedBlendModes = EBlendMode::ALL;
	bool isEnabled = true;
	wstring prePassCopySrcRT = { L"" };
	wstring prePassCopyDstRT = { L"" };
	// 비어 있지 않으면 복사 뒤 prePassCopyDstRT를 줄여 이 타깃의 밉 0~3(1/2~1/16)을 만든다(G9 흐린 굴절, Compute·DX12 전용).
	wstring prePassCopyMipsRT = { L"" };
	// DSV로 바인딩된 깊이를 같은 패스의 SRV(t4, space3)로 읽어야 할 때(반투명·OIT) 사전에 복사하는 깊이 타깃 쌍.
	wstring prePassDepthCopySrcRT = { L"" };
	wstring prePassDepthCopyDstRT = { L"" };
	// INVALID_PASS_ID가 아니면 지정한 패스에 드로우 커맨드가 1건 이상 제출된 프레임에만 이 패스를 실행한다.
	RenderPassID requireNonEmptyPassID = INVALID_PASS_ID;
	// true면 이 패스의 메시를 순서 무관 투명(가중 평균)으로 누적한다. 머티리얼 블렌드 대신 색×알파와 알파를 더하는 블렌드를 쓰고 깊이는 쓰지 않는다.
	bool orderIndependent = false;
	// true면 섀도 패스가 깊이 대신 반투명 캐스터의 투과율(rgb)과 가장 앞 깊이(a, 최솟값 블렌드)를 색 타깃에 기록한다. 깊이 타깃은 불투명 섀도맵을 읽기만 한다.
	bool shadowTransmittance = false;
	// U0: Water temporal stage separation (Pre-TAA velocity/refraction snapshot vs Post-TAA water/underwater composite).
	EWaterTemporalStage waterTemporalStage = EWaterTemporalStage::None;
};
END