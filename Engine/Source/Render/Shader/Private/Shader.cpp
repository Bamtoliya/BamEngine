#pragma once

#include "Shader.h"
#include "AssetIdResolver.h"
#include "Renderer.h"
#include "RHIShader.h"
#include "Logger.h"
#include "PipelineManager.h"
#include "Unicode.h"
#include "PlatformPath.h"
#include "PakArchive.h"
#include <archive/JsonArchive.h>
#include <algorithm>
#include <cwctype>
#include <string_view>
#include <utility>

namespace
{
	std::wstring ToLowerWide(std::wstring_view value)
	{
		std::wstring out;
		out.reserve(value.size());
		for (wchar_t ch : value)
			out.push_back(static_cast<wchar_t>(std::towlower(ch)));
		return out;
	}

	// .../Shader/bin/dxil/Material/.../foo.cso 처럼 중첩된 하위 폴더가 있어도
	// 원래 경로 구분자('/' 또는 '\')와 URI 접두사('Engine://')를 보존한 채
	// 'dxil' 세그먼트를 'spirv'(또는 'spirv' -> 'wgsl')로 치환한다.
	std::wstring ReplaceBinarySubdirSegment(
		const std::wstring& sourcePath,
		std::wstring_view fromSegment,
		std::wstring_view toSegment,
		std::wstring_view newExtension)
	{
		std::wstring result = sourcePath;
		const std::wstring lower = ToLowerWide(result);

		size_t segStart = 0;
		const size_t schemePos = lower.find(L"://");
		if (schemePos != std::wstring::npos)
			segStart = schemePos + 3;

		while (segStart < lower.size())
		{
			size_t sepPos = lower.find_first_of(L"/\\", segStart);
			const size_t segEnd = (sepPos == std::wstring::npos) ? lower.size() : sepPos;
			if (segEnd > segStart && sepPos != std::wstring::npos)
			{
				const std::wstring_view segment(lower.data() + segStart, segEnd - segStart);
				if (segment == fromSegment)
				{
					result.replace(segStart, segEnd - segStart, toSegment);
					break;
				}
			}
			if (sepPos == std::wstring::npos)
				break;
			segStart = sepPos + 1;
		}

		const size_t lastSep = result.find_last_of(L"/\\");
		const size_t dotPos = result.find_last_of(L'.');
		if (dotPos != std::wstring::npos && (lastSep == std::wstring::npos || dotPos > lastSep))
			result.replace(dotPos, result.size() - dotPos, newExtension);
		else
			result.append(newExtension);

		return result;
	}

	bool IsMaterialGraphShaderPath(std::wstring_view path)
	{
		const std::wstring lower = ToLowerWide(path);
		return lower.find(L"/material/") != std::wstring::npos ||
			lower.find(L"\\material\\") != std::wstring::npos;
	}

	std::wstring ResolveBuiltInShaderFallback(EShaderType shaderType, std::wstring_view pathOrKey, bool useWgsl)
	{
		const std::wstring lower = ToLowerWide(pathOrKey);
		const std::wstring dir = useWgsl ? L"Engine://Shader/bin/wgsl/" : L"Engine://Shader/bin/spirv/";
		const std::wstring ext = useWgsl ? L".wgsl" : L".spv";
		if (shaderType == EShaderType::Vertex)
		{
			if (lower.find(L"_p6_") != std::wstring::npos)
				return dir + L"fullscreenQuadVS" + ext;
			return dir + L"gbufferVS" + ext;
		}
		if (shaderType == EShaderType::Fragment)
		{
			if (lower.find(L"_p5_") != std::wstring::npos)
				return dir + L"forwardTransparentPS" + ext;
			if (lower.find(L"_p6_") != std::wstring::npos)
				return dir + L"postprocessPS" + ext;
			return dir + L"gbufferPS" + ext;
		}
		return {};
	}
}

#pragma region Constructor&Destructor
EResult Shader::Initialize(void* arg)
{
	if (IsFailure(Resource::Initialize(arg))) return EResult::Fail;
	CAST_DESC
	
	m_ShaderType = desc->shaderType;
	m_EntryPoint = desc->entryPoint;
	m_DxilPath = desc->dxilPath;
	m_SpirvPath = desc->spirvPath;
	m_WgslPath = desc->wgslPath;
	ResolveLegacyBinaryPaths();
	UpdateKeyFlags();
	m_NumSamplers = desc->numSamplers;
	m_NumStorageTextures = desc->numStorageTextures;
	m_NumStorageBuffers = desc->numStorageBuffers;
	m_NumUniformBuffers = desc->numUniformBuffers;

	m_UniformBuffers = desc->uniformBuffers;
	m_StorageBuffers = desc->storageBuffers;
	m_Samplers = desc->samplers;
	m_StorageTextures = desc->storageTextures;
	m_StageInputs = desc->stageInputs;
	m_StageOutputs = desc->stageOutputs;


	RHI* rhi = Renderer::IsCreated() ? Renderer::Get().GetRHI() : nullptr;
	if (!rhi) return EResult::Success;
	RHIShaderDesc rhiShaderDesc = BuildRHIShaderDesc();
	m_RHIShader = rhi->CreateShader(rhiShaderDesc);

	return m_RHIShader ? EResult::Success : EResult::Fail;
}

Shader* Shader::Create(void* arg)
{
	Shader* instance = new Shader();
	if(IsFailure(instance->Initialize(arg)))
	{
		delete instance;
		return nullptr;
	}
	return instance;
}

void Shader::Free()
{
	Safe_Release(m_RHIShader);
	m_ShaderBinaryPathIdentities.clear();
	m_PendingShaderBinaryPathIdentities.clear();
	m_HasPendingShaderBinaryPathIdentities = false;
}
#pragma endregion

archive::ArchiveResult Shader::WriteArchive(archive::IArchive& ar) const
{
	auto result = Resource::WriteArchive(ar);
	if (!result)
		return result;

	const std::pair<std::string_view, const std::wstring*> fields[] = {
		{ "m_DxilPath", &m_DxilPath },
		{ "m_SpirvPath", &m_SpirvPath },
		{ "m_WgslPath", &m_WgslPath }
	};
	auto* resolver = Engine::GetAssetIdResolver();
	std::vector<ShaderBinaryPathIdentity> references;
	for (const auto& [fieldPath, path] : fields)
	{
		if (path->empty())
			continue;

		ShaderBinaryPathIdentity reference;
		reference.FieldPath = fieldPath;
		reference.AssetPath = *path;
		const auto cached = std::find_if(m_ShaderBinaryPathIdentities.begin(), m_ShaderBinaryPathIdentities.end(),
			[fieldPath](const ShaderBinaryPathIdentity& value) { return value.FieldPath == fieldPath; });
		bool hasId = false;
		if (cached != m_ShaderBinaryPathIdentities.end() && cached->AssetPath == *path)
		{
			reference = *cached;
			hasId = true;
			if (resolver)
			{
				Engine::AssetId pathId;
				const bool pathHasId = resolver->FindId(*path, pathId);
				if (!pathHasId || pathId != cached->Id)
				{
					std::wstring currentUri;
					const auto lookup = resolver->FindPath(cached->Id, currentUri);
					if (lookup != Engine::AssetIdLookup::Found && lookup != Engine::AssetIdLookup::NotReady)
						return { archive::ArchiveErrorCode::InvalidValue, "AssetPathReferences.AssetId" };
				}
			}
		}
		else if (resolver)
		{
			hasId = resolver->FindId(*path, reference.Id);
			if (hasId && !reference.Id.IsValid())
				return { archive::ArchiveErrorCode::InvalidValue, "AssetPathReferences.AssetId" };
			if (!hasId && cached != m_ShaderBinaryPathIdentities.end())
				return { archive::ArchiveErrorCode::InvalidValue, "AssetPathReferences.AssetPath" };
		}
		else if (cached != m_ShaderBinaryPathIdentities.end())
		{
			return { archive::ArchiveErrorCode::InvalidValue, "AssetPathReferences.AssetPath" };
		}
		if (!hasId)
			continue;
		references.push_back(std::move(reference));
	}

	if (references.empty())
		return {};

	return ar.WriteObjectArray("AssetPathReferences", references,
		[](archive::IArchive& object, const ShaderBinaryPathIdentity& value)
		{
			auto field = object.Write("FieldPath", value.FieldPath);
			std::string assetPath;
			if (field && !Engine::Unicode::TryWideToUtf8(value.AssetPath, assetPath))
				return archive::ArchiveResult{ archive::ArchiveErrorCode::InvalidValue, "AssetPath" };
			if (field) field = object.Write("AssetPath", assetPath);
			if (field) field = object.Write("AssetId", value.Id.ToString());
			return field;
		});
}

archive::ArchiveResult Shader::ReadArchive(const archive::IArchive& ar)
{
	bool hasReferences = false;
	auto result = ar.HasField("AssetPathReferences", hasReferences);
	if (!result)
		return result;

	std::vector<ShaderBinaryPathIdentity> references;
	if (hasReferences)
	{
		result = ar.ReadObjectArray("AssetPathReferences", references,
			[](const archive::IArchive& object, ShaderBinaryPathIdentity& reference) -> archive::ArchiveResult
			{
				auto field = object.Read("FieldPath", reference.FieldPath);
				if (!field) return field;
				if (reference.FieldPath != "m_DxilPath" && reference.FieldPath != "m_SpirvPath" &&
					reference.FieldPath != "m_WgslPath")
					return { archive::ArchiveErrorCode::InvalidValue, "AssetPathReferences.FieldPath" };
				std::string assetId;
				field = object.Read("AssetId", assetId);
				if (!field) return field;
				if (assetId.empty() || !Engine::AssetId::TryParse(assetId, reference.Id))
					return { archive::ArchiveErrorCode::InvalidValue, "AssetPathReferences.AssetId" };
				std::string assetPath;
				field = object.Read("AssetPath", assetPath);
				if (!field) return field;
				if (!Engine::Unicode::TryUtf8ToWide(assetPath, reference.AssetPath) || reference.AssetPath.empty())
					return { archive::ArchiveErrorCode::InvalidValue, "AssetPathReferences.AssetPath" };
				return {};
			});
		if (!result)
			return result;
		if (references.empty())
			return { archive::ArchiveErrorCode::InvalidValue, "AssetPathReferences" };
		for (std::size_t index = 0; index < references.size(); ++index)
		{
			if (std::find_if(references.begin(), references.begin() + index,
				[&references, index](const ShaderBinaryPathIdentity& value)
				{
					return value.FieldPath == references[index].FieldPath;
				}) != references.begin() + index)
				return { archive::ArchiveErrorCode::InvalidValue, "AssetPathReferences.FieldPath" };
		}

		auto* resolver = Engine::GetAssetIdResolver();
		for (auto& reference : references)
		{
			std::wstring archivedPath;
			result = ar.Read(reference.FieldPath, archivedPath);
			if (!result)
				return result;
			if (archivedPath.empty())
				return { archive::ArchiveErrorCode::InvalidValue, "AssetPathReferences.AssetPath" };

			std::string archivedPathUtf8;
			if (!Engine::Unicode::TryWideToUtf8(archivedPath, archivedPathUtf8))
				return { archive::ArchiveErrorCode::InvalidValue, "AssetPathReferences.AssetPath" };
			std::string identityPath;
			if (!Engine::Unicode::TryWideToUtf8(reference.AssetPath, identityPath) ||
				archivedPathUtf8 != identityPath)
				return { archive::ArchiveErrorCode::InvalidValue, "AssetPathReferences.AssetPath" };
			if (resolver)
			{
				Engine::AssetId hintId;
				if (!resolver->FindId(archivedPath, hintId) || hintId != reference.Id)
				{
					std::wstring currentUri;
					const auto lookup = resolver->FindPath(reference.Id, currentUri);
					if (lookup != Engine::AssetIdLookup::Found && lookup != Engine::AssetIdLookup::NotReady)
						return { archive::ArchiveErrorCode::InvalidValue, "AssetPathReferences.AssetId" };
					if (lookup == Engine::AssetIdLookup::Found)
					{
						const auto resolvedPath = Engine::PlatformPath::ResolveUri(currentUri);
						if (resolvedPath.empty())
							return { archive::ArchiveErrorCode::InvalidValue, "AssetPathReferences.AssetPath" };
						reference.AssetPath = resolvedPath.wstring();
					}
					else
					{
						reference.AssetPath = archivedPath;
					}
				}
			}
			else
			{
				reference.AssetPath = std::move(archivedPath);
			}
		}
	}

	m_PendingShaderBinaryPathIdentities = std::move(references);
	m_HasPendingShaderBinaryPathIdentities = true;
	result = Resource::ReadArchive(ar);
	if (m_HasPendingShaderBinaryPathIdentities)
	{
		m_PendingShaderBinaryPathIdentities.clear();
		m_HasPendingShaderBinaryPathIdentities = false;
	}
	return result;
}

#pragma region RHI

EResult Shader::UpdateBytecode(const vector<uint8>& newBytecode)
{
	if (newBytecode.empty() || !m_RHIShader) return EResult::InvalidArgument;

	// 1. 기존 RHIShader의 포인터를 유지한 채 바이트코드만 갱신
	m_RHIShader->UpdateBytecode(newBytecode);

	// 2. 이 RHIShader를 참조하는 모든 파이프라인의 내부 D3D12 PSO만 실시간 Rebuild
	PipelineManager::Get().RebuildPipelinesWithShader(m_RHIShader);
	m_ReflectionLoaded = false;
	m_Reflection = {};

	IncreaseVersion();
	return EResult::Success;
}

const ShaderReflectionInfo& Shader::GetReflection() const
{
	if (m_ReflectionLoaded)
		return m_Reflection;

	m_ReflectionLoaded = true;
	m_Reflection = {};

	std::wstring spirvCandidate = m_SpirvPath;
	if (spirvCandidate.empty() && !m_DxilPath.empty())
	{
		spirvCandidate = ReplaceBinarySubdirSegment(m_DxilPath, L"dxil", L"spirv", L".spv");
	}

	if (!spirvCandidate.empty())
	{
		const auto resolved = PlatformPath::ResolveUri(spirvCandidate);
		const std::wstring targetPath = resolved.empty() ? spirvCandidate : resolved.wstring();
		m_Reflection = ReflectShaderFile(targetPath);
	}
	return m_Reflection;
}
#pragma endregion

#pragma region Getter

RHIShaderDesc Shader::BuildRHIShaderDesc() const
{
	RHIShaderDesc desc;
	desc.shaderType = m_ShaderType;
	desc.entryPoint = m_EntryPoint;

	const ERHIType rhiType = Renderer::IsCreated() ? Renderer::Get().GetRHIType() : DefaultHostRHIType();
	desc.filePath = SelectShaderBinaryPath(rhiType, m_DxilPath, m_SpirvPath, m_WgslPath);

	// DX12 전용으로 저장된 Shader Graph 머티리얼(.cso만 존재하고 .spv/.wgsl 미생성)을 Vulkan/WebGPU에서 열 때
	// 에셋 로드 전체 실패 및 Debug 중단 없이 기본 엔진 SPIR-V/WGSL 셰이더로 안전 폴백한다.
	if ((rhiType == ERHIType::Vulkan || rhiType == ERHIType::SDLGPU || rhiType == ERHIType::WebGPU) &&
		!desc.filePath.empty() &&
		!PakMountManager::Get().ExistsOrOnDisk(desc.filePath) &&
		(IsMaterialGraphShaderPath(desc.filePath) || IsMaterialGraphShaderPath(m_DxilPath)))
	{
		const std::wstring fallbackPath = ResolveBuiltInShaderFallback(m_ShaderType, desc.filePath, rhiType == ERHIType::WebGPU);
		if (!fallbackPath.empty() && PakMountManager::Get().ExistsOrOnDisk(fallbackPath))
		{
			ENGINE_LOG_WARN("Shader: {} binary missing for material graph shader '{}'; falling back to built-in '{}'.",
				rhiType == ERHIType::WebGPU ? "WGSL" : "SPIR-V",
				Engine::Unicode::WideToUtf8(desc.filePath), Engine::Unicode::WideToUtf8(fallbackPath));
			desc.filePath = fallbackPath;
		}
	}

	desc.numSamplers = m_NumSamplers;
	desc.numStorageTextures = m_NumStorageTextures;
	desc.numStorageBuffers = m_NumStorageBuffers;
	desc.numUniformBuffers = m_NumUniformBuffers;
	return desc;
}

EResult Shader::OnPostLoad()
{
	if (m_HasPendingShaderBinaryPathIdentities)
	{
		for (const auto& reference : m_PendingShaderBinaryPathIdentities)
		{
			if (reference.FieldPath == "m_DxilPath") m_DxilPath = reference.AssetPath;
			else if (reference.FieldPath == "m_SpirvPath") m_SpirvPath = reference.AssetPath;
			else if (reference.FieldPath == "m_WgslPath") m_WgslPath = reference.AssetPath;
		}
		m_ShaderBinaryPathIdentities = std::move(m_PendingShaderBinaryPathIdentities);
		m_PendingShaderBinaryPathIdentities.clear();
		m_HasPendingShaderBinaryPathIdentities = false;
	}

	Safe_Release(m_RHIShader);
	m_ReflectionLoaded = false;
	m_Reflection = {};
	ResolveLegacyBinaryPaths();
	UpdateKeyFlags();

	RHI* rhi = Renderer::IsCreated() ? Renderer::Get().GetRHI() : nullptr;
	if (!rhi)
		return EResult::Success;

	m_RHIShader = rhi->CreateShader(BuildRHIShaderDesc());
	return m_RHIShader ? EResult::Success : EResult::Fail;
}

#pragma endregion

#pragma region MyRegion
void Shader::ResolveLegacyBinaryPaths()
{
	std::wstring extension = std::filesystem::path(m_Path).extension().wstring();
	std::transform(extension.begin(), extension.end(), extension.begin(),
		[](wchar_t value) { return static_cast<wchar_t>(std::towlower(value)); });

	if (m_DxilPath.empty() && (extension == L".cso" || extension == L".dxil"))
		m_DxilPath = m_Path;

	if (m_SpirvPath.empty() && extension == L".spv")
		m_SpirvPath = m_Path;
	else if (m_SpirvPath.empty() && !m_DxilPath.empty())
	{
		m_SpirvPath = ReplaceBinarySubdirSegment(m_DxilPath, L"dxil", L"spirv", L".spv");
	}

	if (m_DxilPath.empty() && !m_SpirvPath.empty())
	{
		m_DxilPath = ReplaceBinarySubdirSegment(m_SpirvPath, L"spirv", L"dxil", L".cso");
	}

	if (m_WgslPath.empty())
	{
		if (extension == L".wgsl")
		{
			m_WgslPath = m_Path;
		}
		else if (!m_SpirvPath.empty())
		{
			m_WgslPath = ReplaceBinarySubdirSegment(m_SpirvPath, L"spirv", L"wgsl", L".wgsl");
		}
	}
}

void Shader::UpdateKeyFlags() noexcept
{
	const std::wstring_view key = m_Key;

	const auto contains = [&](std::wstring_view token)
		{
			return std::search(
				key.begin(), key.end(),
				token.begin(), token.end(),
				[](wchar_t lhs, wchar_t rhs)
				{
					return std::towlower(lhs) == std::towlower(rhs);
				}) != key.end();
		};

	m_IsSkinningShader = contains(L"skinning");

	m_IsGBufferVS = m_IsSkinningShader ||
		contains(L"gbuffer");

	m_IsGBufferPS = contains(L"gbuffer") ||
		contains(L"graphmaterial") ||
		contains(L"livepixelshader") ||
		contains(L"materialoutput");

	m_IsDefaultPS = contains(L"defaultps");
}
#pragma endregion