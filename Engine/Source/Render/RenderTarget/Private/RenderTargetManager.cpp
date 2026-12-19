#pragma once

#include "RenderTargetManager.h"
#include "EngineServiceSlot.h"
#include "RenderTarget.h"

namespace { Engine::EngineServiceSlot<RenderTargetManager> s_RenderTargetManagerSlot; }

RenderTargetManager* RenderTargetManager::CreateInstance(void* arg)
{
	auto* instance = new RenderTargetManager();
	if (IsFailure(instance->Initialize(arg)))
	{
		delete instance;
		return nullptr;
	}
	return instance;
}
void RenderTargetManager::BindActiveInstance(RenderTargetManager* instance) noexcept { s_RenderTargetManagerSlot.Bind(instance); }
void RenderTargetManager::UnbindActiveInstance(RenderTargetManager* instance) noexcept { s_RenderTargetManagerSlot.Unbind(instance); }
RenderTargetManager* RenderTargetManager::Create(void* arg) { return s_RenderTargetManagerSlot.CreateOrGetActive([arg]() { return CreateInstance(arg); }); }
RenderTargetManager& RenderTargetManager::Get() { return s_RenderTargetManagerSlot.GetRequired(); }
int32_t RenderTargetManager::Destroy() { return s_RenderTargetManagerSlot.DestroyActive(); }
bool RenderTargetManager::IsCreated() noexcept { return s_RenderTargetManagerSlot.IsBound(); }

#pragma region Constructor&Destructor
EResult RenderTargetManager::Initialize(void* arg)
{
	return EResult::Success;
}
void RenderTargetManager::Free()
{
	for (auto& [name, renderTarget] : m_RenderTargets)
	{
		Safe_Release(renderTarget);
	}
	m_RenderTargets.clear();
}
#pragma endregion


#pragma region Render Target Management
RenderTarget* RenderTargetManager::CreateRenderTarget(void* arg)
{
	RenderTarget* renderTarget = RenderTarget::Create(arg);
	if (!renderTarget)
		return nullptr;
	m_RenderTargets[renderTarget->GetName()] = renderTarget;
	return renderTarget;
}

void RenderTargetManager::RemoveRenderTarget(const wstring& name)
{
	auto it = m_RenderTargets.find(name);
	if (it != m_RenderTargets.end())
	{
		Safe_Release(it->second);
		m_RenderTargets.erase(it);
	}
}

RenderTarget* RenderTargetManager::GetRenderTarget(const wstring& name) const
{
	auto it = m_RenderTargets.find(name);
	if (it != m_RenderTargets.end())
	{
		return it->second;
	}
	return nullptr;
}

void RenderTargetManager::ResizeRenderTarget(const wstring& name, uint32 width, uint32 height)
{
	RenderTarget* renderTarget = GetRenderTarget(name);
	if (renderTarget)
	{
		renderTarget->Resize(width, height);
	}
}

void RenderTargetManager::ResizeAllRenderTargets(uint32 width, uint32 height)
{
	for (auto& [name, renderTarget] : m_RenderTargets)
	{
		if (renderTarget)
		{
			renderTarget->Resize(width, height);
		}
	}
}
vector<wstring> RenderTargetManager::GetAllRenderTargetNames() const
{
	vector<wstring> names;
	for (const auto& pair : m_RenderTargets)
		names.push_back(pair.first);
	return names;
}
#pragma endregion
