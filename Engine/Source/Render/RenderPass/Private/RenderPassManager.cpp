#pragma once
#include "RenderPassManager.h"
#include "EngineServiceSlot.h"
#include "Renderer.h"
#include <algorithm>
#include <utility>

namespace { Engine::EngineServiceSlot<RenderPassManager> s_RenderPassManagerSlot; }

RenderPassManager* RenderPassManager::CreateInstance(void* arg)
{
	auto* instance = new RenderPassManager();
	if (IsFailure(instance->Initialize(arg)))
	{
		delete instance;
		return nullptr;
	}
	return instance;
}
void RenderPassManager::BindActiveInstance(RenderPassManager* instance) noexcept { s_RenderPassManagerSlot.Bind(instance); }
void RenderPassManager::UnbindActiveInstance(RenderPassManager* instance) noexcept { s_RenderPassManagerSlot.Unbind(instance); }
RenderPassManager* RenderPassManager::Create(void* arg) { return s_RenderPassManagerSlot.CreateOrGetActive([arg]() { return CreateInstance(arg); }); }
RenderPassManager& RenderPassManager::Get() { return s_RenderPassManagerSlot.GetRequired(); }
int32_t RenderPassManager::Destroy() { return s_RenderPassManagerSlot.DestroyActive(); }
bool RenderPassManager::IsCreated() noexcept { return s_RenderPassManagerSlot.IsBound(); }

#pragma region Constructor&Destructor
EResult RenderPassManager::Initialize(void* arg)
{
	return EResult::Success;
}

void RenderPassManager::Free()
{
	for (auto& pass : m_RenderPasses)
	{
		Safe_Release(pass);
	}
	m_RenderPasses.clear();
}
#pragma endregion


#pragma region RenderPass Management
RenderPassID RenderPassManager::RegisterRenderPass(const wstring& name, std::vector<wstring> renderTargetNames, const wstring& depthstencilName,
	ERenderPassLoadOperation loadOperation,
	ERenderPassStoreOperation storeOperation,
	ERenderPassLoadOperation stencilLoadOperation,
	ERenderPassStoreOperation stencilStoreOperation,
	vec4 overrideClearColor,
	uint32 priority, ERenderSortType sortType, ERenderPassType passType, EBlendMode acceptedModes)
{
	RenderPassDesc newPass = {};
	newPass.name = name;
	newPass.renderTargetNames = std::move(renderTargetNames);
	newPass.depthStencilName = depthstencilName;
	newPass.priority = priority;
	newPass.sortType = sortType;
	newPass.loadOperation = loadOperation;
	newPass.storeOperation = storeOperation;
	newPass.stencilLoadOperation = stencilLoadOperation;
	newPass.stencilStoreOperation = stencilStoreOperation;
	newPass.overrideClearColor = overrideClearColor;
	newPass.passType = passType;
	newPass.acceptedBlendModes = acceptedModes;

	return RegisterRenderPass(std::move(newPass));
}

RenderPassID RenderPassManager::RegisterRenderPass(RenderPassDesc desc)
{
	if (m_NextRenderPassID == INVALID_PASS_ID)
		return INVALID_PASS_ID;

	desc.ID = m_NextRenderPassID;
	RenderPass* pass = RenderPass::Create(&desc);
	if (!pass)
		return INVALID_PASS_ID;

	++m_NextRenderPassID;
	m_RenderPasses.push_back(pass);
	SortRenderPasses();
	return desc.ID;
}

void RenderPassManager::RemoveRenderPass(RenderPassID id)
{
	const auto pass = std::ranges::find(m_RenderPasses, id, &RenderPass::GetID);
	if (pass == m_RenderPasses.end())
		return;

	if (Renderer::IsCreated())
		Renderer::Get().ForgetRenderPass(id);
	Safe_Release(*pass);
	m_RenderPasses.erase(pass);
}

RenderPassID RenderPassManager::GetRenderPassIDByName(const wstring& name)
{
	const auto pass = std::ranges::find(m_RenderPasses, name, &RenderPass::GetName);
	return pass == m_RenderPasses.end() ? INVALID_PASS_ID : (*pass)->GetID();
}

RenderPass* RenderPassManager::GetRenderPassByID(RenderPassID id)
{
	const auto pass = std::ranges::find(m_RenderPasses, id, &RenderPass::GetID);
	return pass == m_RenderPasses.end() ? nullptr : *pass;
}

void RenderPassManager::SortRenderPasses()
{
	std::sort(m_RenderPasses.begin(), m_RenderPasses.end(),
		[](const RenderPass* a, const RenderPass* b)
		{
			if (a->GetPriority() != b->GetPriority())
			{
				return a->GetPriority() < b->GetPriority();
			}
			return a->GetID() < b->GetID();
		});
}

#pragma endregion
