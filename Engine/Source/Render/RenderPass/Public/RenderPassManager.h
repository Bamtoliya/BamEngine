#pragma once

#include "Base.h"
#include "RenderPass.h"
#include <vector>

BEGIN(Engine)
class ENGINE_API RenderPassManager final : public Base
{
	NO_COPY(RenderPassManager)
private:
	friend class Runtime;
	static RenderPassManager* CreateInstance(void* arg = nullptr);
	static void BindActiveInstance(RenderPassManager* instance) noexcept;
	static void UnbindActiveInstance(RenderPassManager* instance) noexcept;
public:
	static RenderPassManager* Create(void* arg = nullptr);
	static RenderPassManager& Get();
	static int32_t Destroy();
	static bool IsCreated() noexcept;
#pragma region Constructor&Destructor
	private:
	RenderPassManager() {}
	virtual ~RenderPassManager() = default;
	EResult Initialize(void* arg = nullptr);
public:
	virtual void Free() override;
#pragma endregion

#pragma region RenderPass Management
public:
	RenderPassID RegisterRenderPass(RenderPassDesc desc);
	// Remove at a frame boundary, outside render pass execution.
	void RemoveRenderPass(RenderPassID id);
	RenderPassID RegisterRenderPass(
		const wstring& name,
		std::vector<wstring> renderTargetNames,
		const wstring& depthstencilName,
		ERenderPassLoadOperation loadOperation = ERenderPassLoadOperation::RPLO_Load,
		ERenderPassStoreOperation storeOperation = ERenderPassStoreOperation::RPSO_Store,
		ERenderPassLoadOperation stencilLoadOperation = ERenderPassLoadOperation::RPLO_Load,
		ERenderPassStoreOperation stencilStoreOperation = ERenderPassStoreOperation::RPSO_Store,
		vec4 overrideClearColor = vec4(0.0f, 0.0f, 0.0f, -1.0f),
		uint32 priority = 0,
		ERenderSortType sortType = ERenderSortType::None,
		ERenderPassType passType = ERenderPassType::Custom,
		EBlendMode acceptedBlendModes = EBlendMode::Opaque | EBlendMode::AlphaBlend | EBlendMode::Additive | EBlendMode::PureAdditive | EBlendMode::NonPremultiplied | EBlendMode::Masked | EBlendMode::Forward | EBlendMode::Decal
		);
	RenderPassID GetRenderPassIDByName(const wstring& name);
	RenderPass* GetRenderPassByID(RenderPassID id);
	const std::vector<RenderPass*>& GetAllRenderPasses() const { return m_RenderPasses; }
	void SortRenderPasses();
#pragma endregion

#pragma region Variable
private:
	std::vector<RenderPass*> m_RenderPasses;
	uint32 m_NextRenderPassID = { 0 };
#pragma endregion
};
END
