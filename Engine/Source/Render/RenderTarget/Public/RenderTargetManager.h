#pragma once

#include "RenderTarget.h"
#include <unordered_map>
#include <vector>

BEGIN(Engine)
class ENGINE_API RenderTargetManager final : public Base
{
	NO_COPY(RenderTargetManager)
private:
	friend class Runtime;
	static RenderTargetManager* CreateInstance(void* arg = nullptr);
	static void BindActiveInstance(RenderTargetManager* instance) noexcept;
	static void UnbindActiveInstance(RenderTargetManager* instance) noexcept;
public:
	static RenderTargetManager* Create(void* arg = nullptr);
	static RenderTargetManager& Get();
	static int32_t Destroy();
	static bool IsCreated() noexcept;
#pragma region Constructor&Destructor
private:
	RenderTargetManager() {}
	virtual ~RenderTargetManager() = default;
	EResult Initialize(void* arg = nullptr);
public:
	virtual void Free() override;
#pragma endregion

#pragma region Render Target Management
public:
	RenderTarget* CreateRenderTarget(void* arg = nullptr);
	void RemoveRenderTarget(const wstring& name);
	RenderTarget* GetRenderTarget(const wstring& name) const;
	void ResizeRenderTarget(const wstring& name, uint32 width, uint32 height);
	void ResizeAllRenderTargets(uint32 width, uint32 height);
	std::vector<wstring> GetAllRenderTargetNames() const;
#pragma endregion


#pragma region Members
private:
	std::unordered_map<wstring, RenderTarget*> m_RenderTargets;
#pragma endregion
};

END