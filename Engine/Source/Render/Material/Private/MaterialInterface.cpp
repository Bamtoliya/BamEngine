#pragma once
#include "MaterialInterface.h"
#include "AssetIdResolver.h"
#include "SamplerManager.h"
#include "ResourceManager.h"
#include "ResourceStreamer.h"
#include "Renderer.h"
#include <archive/JsonArchive.h>
#include <algorithm>
#include <array>
#include <iterator>
#include <string_view>

namespace
{
	bool EqualsIgnoreCaseAscii(std::string_view a, std::string_view b)
	{
		if (a.size() != b.size()) return false;
		for (size_t i = 0; i < a.size(); ++i)
		{
			unsigned char ca = static_cast<unsigned char>(a[i]);
			unsigned char cb = static_cast<unsigned char>(b[i]);
			if (ca >= 'A' && ca <= 'Z') ca = static_cast<unsigned char>(ca + ('a' - 'A'));
			if (cb >= 'A' && cb <= 'Z') cb = static_cast<unsigned char>(cb + ('a' - 'A'));
			if (ca != cb) return false;
		}
		return true;
	}
}

const MaterialParameterEntry* MaterialBufferLayout::Find(const string& name) const
{
	for (const auto& entry : Entries)
	{
		if (EqualsIgnoreCaseAscii(entry.Name, name))
			return &entry;
	}
	return nullptr;
}

#pragma region Cosntructor&Destructor
void MaterialInterface::Free()
{
	m_TextureBindings.clear();
	m_TextureNameToIndex.clear();
	m_TextureSlotToIndex.clear();
	m_Parameters.clear();
	m_ShaderGraphPath.clear();
	m_ShaderGraphPathIdentity.reset();
	m_BufferLayout.Clear();
	m_TextureDescriptors.clear();
	m_SamplerDescriptors.clear();
	m_CachedConstantBlob.clear();
	m_CachedConstantVersion = 0;
	m_CachedTextureFlagMask = UINT32_MAX;
	MarkConstantBlobDirty();
}

EResult MaterialInterface::Reload(const std::filesystem::path& filePath)
{
    const auto result = Resource::Reload(filePath);
    if (result != EResult::FileNotFound)
        return result;

    const auto& storedPath = m_Path.empty() ? m_Key : m_Path;
    auto fallbackPath = filePath.empty() ? std::filesystem::path(storedPath) : filePath;
    fallbackPath += L".json";
    return Resource::Reload(fallbackPath);
}
#pragma endregion

archive::ArchiveResult MaterialInterface::WriteArchive(archive::IArchive& ar) const
{
	auto result = Resource::WriteArchive(ar);
	if (!result || m_ShaderGraphPath.empty())
		return result;

	ShaderGraphPathIdentity reference;
	bool foundId = false;
	if (auto* resolver = Engine::GetAssetIdResolver())
	{
		std::wstring path;
		if (!Engine::Unicode::TryUtf8ToWide(m_ShaderGraphPath, path))
			return { archive::ArchiveErrorCode::InvalidValue, "AssetPathReferences.AssetPath" };
		foundId = resolver->FindId(path, reference.Id) && reference.Id.IsValid();
	}
	if (foundId)
	{
		reference.AssetPath = m_ShaderGraphPath;
	}
	else if (m_ShaderGraphPathIdentity && m_ShaderGraphPathIdentity->AssetPath == m_ShaderGraphPath)
	{
		reference = *m_ShaderGraphPathIdentity;
	}
	else if (m_ShaderGraphPathIdentity)
	{
		auto* resolver = Engine::GetAssetIdResolver();
		if (!resolver)
			return { archive::ArchiveErrorCode::InvalidValue, "AssetPathReferences.AssetPath" };

		std::wstring currentUri;
		const auto lookup = resolver->FindPath(m_ShaderGraphPathIdentity->Id, currentUri);
		if (lookup == AssetIdLookup::NotReady)
		{
			if (m_ShaderGraphPathIdentity->AssetPath != m_ShaderGraphPath)
				return { archive::ArchiveErrorCode::InvalidValue, "AssetPathReferences.AssetPath" };
			reference = *m_ShaderGraphPathIdentity;
		}
		else if (lookup != AssetIdLookup::Found)
		{
			return { archive::ArchiveErrorCode::InvalidValue, "AssetPathReferences.AssetId" };
		}
		else
		{
			std::string resolvedPath;
			if (!Engine::Unicode::TryWideToUtf8(currentUri, resolvedPath) || resolvedPath != m_ShaderGraphPath)
				return { archive::ArchiveErrorCode::InvalidValue, "AssetPathReferences.AssetPath" };
			reference = { m_ShaderGraphPath, m_ShaderGraphPathIdentity->Id };
		}
	}
	else
	{
		return {};
	}

	return ar.WriteObjectArray("AssetPathReferences", std::vector<ShaderGraphPathIdentity>{ reference },
		[](archive::IArchive& object, const ShaderGraphPathIdentity& value)
		{
			const std::string fieldPath = "m_ShaderGraphPath";
			auto field = object.Write("FieldPath", fieldPath);
			if (field) field = object.Write("AssetPath", value.AssetPath);
			if (field) field = object.Write("AssetId", value.Id.ToString());
			return field;
		});
}

archive::ArchiveResult MaterialInterface::ReadArchive(const archive::IArchive& ar)
{
	bool hasReferences = false;
	auto result = ar.HasField("AssetPathReferences", hasReferences);
	if (!result)
		return result;

	std::optional<ShaderGraphPathIdentity> identity;
	std::string resolvedPath;
	if (hasReferences)
	{
		std::vector<ShaderGraphPathIdentity> references;
		result = ar.ReadObjectArray("AssetPathReferences", references,
			[](const archive::IArchive& object, ShaderGraphPathIdentity& reference) -> archive::ArchiveResult
			{
				std::string fieldPath;
				auto field = object.Read("FieldPath", fieldPath);
				if (!field) return field;
				if (fieldPath != "m_ShaderGraphPath")
					return { archive::ArchiveErrorCode::InvalidValue, "AssetPathReferences.FieldPath" };
				field = object.Read("AssetPath", reference.AssetPath);
				if (!field) return field;
				std::string id;
				field = object.Read("AssetId", id);
				if (!field) return field;
				if (reference.AssetPath.empty() || !Engine::AssetId::TryParse(id, reference.Id))
					return { archive::ArchiveErrorCode::InvalidValue, "AssetPathReferences.AssetId" };
				return {};
			});
		if (!result)
			return result;
		if (references.size() != 1)
			return { archive::ArchiveErrorCode::InvalidValue, "AssetPathReferences" };

		identity = std::move(references.front());
		result = ar.Read("m_ShaderGraphPath", resolvedPath);
		if (!result)
			return result;
		if (resolvedPath.empty())
			return { archive::ArchiveErrorCode::InvalidValue, "AssetPathReferences.AssetPath" };

		if (auto* resolver = Engine::GetAssetIdResolver())
		{
			std::wstring hintPath;
			if (!Engine::Unicode::TryUtf8ToWide(resolvedPath, hintPath))
				return { archive::ArchiveErrorCode::InvalidValue, "AssetPathReferences.AssetPath" };
			Engine::AssetId hintId;
			if (resolver->FindId(hintPath, hintId) && hintId == identity->Id)
			{
				if (resolvedPath != identity->AssetPath)
					return { archive::ArchiveErrorCode::InvalidValue, "AssetPathReferences.AssetPath" };
			}
			else
			{
				std::wstring currentUri;
				const auto lookup = resolver->FindPath(identity->Id, currentUri);
				if (lookup != Engine::AssetIdLookup::Found && lookup != Engine::AssetIdLookup::NotReady)
					return { archive::ArchiveErrorCode::InvalidValue, "AssetPathReferences.AssetId" };
				if (lookup == Engine::AssetIdLookup::Found)
				{
					if (resolvedPath != identity->AssetPath)
						return { archive::ArchiveErrorCode::InvalidValue, "AssetPathReferences.AssetPath" };
					if (!Engine::Unicode::TryWideToUtf8(currentUri, resolvedPath) || resolvedPath.empty())
						return { archive::ArchiveErrorCode::InvalidValue, "AssetPathReferences.AssetPath" };
				}
			}
		}
	}

	result = Resource::ReadArchive(ar);
	if (!result)
		return result;

	m_ShaderGraphPathIdentity = std::move(identity);
	if (hasReferences)
	{
		m_ShaderGraphPath = std::move(resolvedPath);
		m_ShaderGraphPathIdentity->AssetPath = m_ShaderGraphPath;
		MarkConstantBlobDirty();
	}
	return {};
}

#pragma region Internal Helpers
void MaterialInterface::RebuildTextureBindingCache()
{
    m_TextureNameToIndex.clear();
    m_TextureSlotToIndex.clear();

    for (uint32 i = 0; i < m_TextureBindings.size(); ++i)
    {
        auto& binding = m_TextureBindings[i];

        if (binding.name.empty())
        {
            binding.name = std::to_string(binding.slot);
        }

        m_TextureNameToIndex[binding.name] = i;
        m_TextureSlotToIndex[binding.slot] = i;
    }
    MarkConstantBlobDirty();
}

int32 MaterialInterface::FindTextureBindingIndexByName(const string& name) const
{
    auto it = m_TextureNameToIndex.find(name);
    if (it != m_TextureNameToIndex.end())
    {
        return static_cast<int32>(it->second);
    }
    return -1;
}

int32 MaterialInterface::FindTextureBindingIndexBySlot(uint32 slot) const
{
    auto it = m_TextureSlotToIndex.find(slot);
    if (it != m_TextureSlotToIndex.end())
    {
        return static_cast<int32>(it->second);
    }
    return -1;
}

EResult MaterialInterface::OnPostLoad()
{
    RebuildTextureBindingCache();

    // 레거시 에셋(.bammat.json) 하위 호환: m_PrimaryPassType 필드가 없어 기본값(Geometry)으로 로드된
    // 특수 패스 머티리얼(UI, PostProcess, 반투명 ForwardTransparent)의 주 패스를 안전하게 보정한다.
    if (m_PrimaryPassType == ERenderPassType::Geometry)
    {
        auto shaderKeyLower = [](const ResourceHandle<Shader>& handle) -> string
        {
            if (auto* s = handle.Get())
                return Engine::ToLowerStr(Engine::Unicode::WideToUtf8(s->GetKey()));
            return {};
        };

        const string psKey = shaderKeyLower(m_PixelShaderHandle);
        const string vsKey = shaderKeyLower(m_VertexShaderHandle);

        if (psKey.find("uips") != string::npos || vsKey.find("uivs") != string::npos)
        {
            m_PrimaryPassType = ERenderPassType::UI;
        }
        else if (psKey.find("postprocess") != string::npos || vsKey.find("fullscreenquad") != string::npos)
        {
            m_PrimaryPassType = ERenderPassType::PostProcess;
        }
        else if (m_BlendMode == EBlendMode::Forward || psKey.find("skyps") != string::npos || vsKey.find("skyvs") != string::npos)
        {
            m_PrimaryPassType = ERenderPassType::Forward;
        }
        else if (m_BlendMode == EBlendMode::Distortion)
        {
            m_PrimaryPassType = ERenderPassType::Distortion;
        }
        else if (m_BlendMode == EBlendMode::AlphaBlend || m_BlendMode == EBlendMode::Additive ||
                 m_BlendMode == EBlendMode::PureAdditive ||
                 m_BlendMode == EBlendMode::NonPremultiplied || m_BlendMode == EBlendMode::Decal)
        {
            const bool isGBufferPs = (psKey.find("gbuffer") != string::npos);
            if (!isGBufferPs)
                m_PrimaryPassType = ERenderPassType::ForwardTransparent;
        }
    }

    return EResult::Success;
}
#pragma endregion

#pragma region Parameter Interface

uint32 MaterialInterface::CalculateNextOffset(size_t typeSize, size_t alignment) const
{
    size_t currentEnd = 0;
    for (const auto& [name, param] : m_Parameters)
    {
        const size_t end = param.offset + param.data.size();
        if (end > currentEnd) currentEnd = end;
    }

    // 1. 기본 정렬 올림 (4B, 8B, 16B)
    size_t alignedOffset = (currentEnd + (alignment - 1)) & ~(alignment - 1);

    // 2. HLSL 16바이트 경계 넘침(Crossing 16-byte boundary) 방지 검사
    if ((alignedOffset / 16) != ((alignedOffset + typeSize - 1) / 16))
    {
        alignedOffset = (alignedOffset + 15) & ~15; // 다음 16바이트 경계로 점프
    }

    return static_cast<uint32>(alignedOffset);
}

void MaterialInterface::AddFloat(const string& name, f32 defaultValue, float min, float max, const string& localKey)
{
    uint32 offset = CalculateNextOffset(sizeof(f32), 4);
    m_Parameters[name] = MaterialParameter(EMaterialParameterType::Float, &defaultValue, sizeof(f32), offset, min, max, localKey, false);
    MarkConstantBlobDirty();
}

void MaterialInterface::AddFloat2(const string& name, const vec2& defaultValue, float min, float max, const string& localKey)
{
    uint32 offset = CalculateNextOffset(sizeof(vec2), 8);
    m_Parameters[name] = MaterialParameter(EMaterialParameterType::Float2, &defaultValue, sizeof(vec2), offset, min, max, localKey, false);
    MarkConstantBlobDirty();
}

void MaterialInterface::AddFloat3(const string& name, const vec3& defaultValue, float min, float max, const string& localKey)
{
    uint32 offset = CalculateNextOffset(sizeof(vec3), 16);
    m_Parameters[name] = MaterialParameter(EMaterialParameterType::Float3, &defaultValue, sizeof(vec3), offset, min, max, localKey, false);
    MarkConstantBlobDirty();
}

void MaterialInterface::AddColor3(const string& name, const vec3& defaultColor, const string& localKey)
{
    uint32 offset = CalculateNextOffset(sizeof(vec3), 16);
    m_Parameters[name] = MaterialParameter(EMaterialParameterType::Float3, &defaultColor, sizeof(vec3), offset, 0.0f, 1.0f, localKey, true);
    MarkConstantBlobDirty();
}

void MaterialInterface::AddFloat4(const string& name, const vec4& defaultValue, float min, float max, const string& localKey)
{
    uint32 offset = CalculateNextOffset(sizeof(vec4), 16);
    m_Parameters[name] = MaterialParameter(EMaterialParameterType::Float4, &defaultValue, sizeof(vec4), offset, min, max, localKey, false);
    MarkConstantBlobDirty();
}

void MaterialInterface::AddColor4(const string& name, const vec4& defaultColor, const string& localKey)
{
    uint32 offset = CalculateNextOffset(sizeof(vec4), 16);
    m_Parameters[name] = MaterialParameter(EMaterialParameterType::Float4, &defaultColor, sizeof(vec4), offset, 0.0f, 1.0f, localKey, true);
    MarkConstantBlobDirty();
}

void MaterialInterface::AddInt(const string& name, int32 defaultValue, int32 min, int32 max, const string& localKey)
{
    uint32 offset = CalculateNextOffset(sizeof(int32), 4);
    m_Parameters[name] = MaterialParameter(EMaterialParameterType::Int, &defaultValue, sizeof(int32), offset, static_cast<float>(min), static_cast<float>(max), localKey, false);
    MarkConstantBlobDirty();
}

void MaterialInterface::AddBool(const string& name, bool defaultValue, const string& localKey)
{
    uint32 offset = CalculateNextOffset(sizeof(bool), 4);
    m_Parameters[name] = MaterialParameter(EMaterialParameterType::Bool, &defaultValue, sizeof(bool), offset, 0.0f, 1.0f, localKey, false);
    MarkConstantBlobDirty();
}

void MaterialInterface::SetFloat(const string& name, f32 value)
{
    auto it = m_Parameters.find(name);
    if (it != m_Parameters.end())
    {
        if (it->second.data.size() >= sizeof(value))
            memcpy(it->second.data.data(), &value, sizeof(value));
        MarkConstantBlobDirty();
        return;
    }
    AddFloat(name, value);
}

void MaterialInterface::SetFloat2(const string& name, const vec2& value)
{
    auto it = m_Parameters.find(name);
    if (it != m_Parameters.end())
    {
        if (it->second.data.size() >= sizeof(value))
            memcpy(it->second.data.data(), &value, sizeof(value));
        MarkConstantBlobDirty();
        return;
    }
    AddFloat2(name, value);
}

void MaterialInterface::SetFloat3(const string& name, const vec3& value)
{
    auto it = m_Parameters.find(name);
    if (it != m_Parameters.end())
    {
        if (it->second.data.size() >= sizeof(value))
            memcpy(it->second.data.data(), &value, sizeof(value));
        MarkConstantBlobDirty();
        return;
    }
    AddFloat3(name, value);
}

void MaterialInterface::SetFloat4(const string& name, const vec4& value)
{
    auto it = m_Parameters.find(name);
    if (it != m_Parameters.end())
    {
        if (it->second.data.size() >= sizeof(value))
            memcpy(it->second.data.data(), &value, sizeof(value));
        MarkConstantBlobDirty();
        return;
    }
    AddFloat4(name, value);
}

void MaterialInterface::SetInt(const string& name, int32 value)
{
    auto it = m_Parameters.find(name);
    if (it != m_Parameters.end())
    {
        if (it->second.data.size() >= sizeof(value))
            memcpy(it->second.data.data(), &value, sizeof(value));
        MarkConstantBlobDirty();
        return;
    }
    AddInt(name, value);
}

void MaterialInterface::SetBool(const string& name, bool value)
{
    auto it = m_Parameters.find(name);
    if (it != m_Parameters.end())
    {
        if (it->second.data.size() >= sizeof(value))
            memcpy(it->second.data.data(), &value, sizeof(value));
        MarkConstantBlobDirty();
        return;
    }
    AddBool(name, value);
}

void MaterialInterface::SetMatrix(const string& name, const mat4& value)
{
    auto it = m_Parameters.find(name);
    if (it != m_Parameters.end())
    {
        if (it->second.data.size() >= sizeof(value))
            memcpy(it->second.data.data(), &value, sizeof(value));
        MarkConstantBlobDirty();
        return;
    }
    uint32 offset = CalculateNextOffset(sizeof(mat4), 16);
    m_Parameters[name] = MaterialParameter(EMaterialParameterType::Matrix, &value, sizeof(mat4), offset);
    MarkConstantBlobDirty();
}

void MaterialInterface::ResetParameter(const string& name)
{
    auto it = m_Parameters.find(name);
    if (it != m_Parameters.end() && !it->second.defaultValue.empty())
    {
        it->second.data = it->second.defaultValue;
        MarkConstantBlobDirty();
    }
}

void MaterialInterface::ResetAllParameters()
{
    for (auto& [name, param] : m_Parameters)
    {
        if (!param.defaultValue.empty())
            param.data = param.defaultValue;
    }
    MarkConstantBlobDirty();
}

std::optional<f32> MaterialInterface::FindAlphaCutoffParameter() const
{
    for (const auto& [key, param] : m_Parameters)
    {
        if (param.type == EMaterialParameterType::Float && param.data.size() >= sizeof(f32) && EqualsIgnoreCaseAscii(key, "AlphaCutoff"))
            return *reinterpret_cast<const f32*>(param.data.data());
    }
    return std::nullopt;
}

f32 MaterialInterface::GetAlphaCutoff() const
{
    return FindAlphaCutoffParameter().value_or(DEFAULT_ALPHA_CUTOFF);
}

void MaterialInterface::SetAlphaCutoff(f32 cutoff)
{
    for (const auto& [key, param] : m_Parameters)
    {
        if (param.type == EMaterialParameterType::Float && EqualsIgnoreCaseAscii(key, "AlphaCutoff"))
        {
            const string existing = key;
            SetFloat(existing, cutoff);
            return;
        }
    }
    AddFloat("AlphaCutoff", DEFAULT_ALPHA_CUTOFF);
    SetFloat("AlphaCutoff", cutoff);
}

void MaterialInterface::ApplyParameterConstants(MaterialConstants& outConstants) const
{
    if (m_Parameters.empty()) return;

    const MaterialParameter* baseColorParam = nullptr;
    const MaterialParameter* colorParam = nullptr;
    const MaterialParameter* emissiveColorParam = nullptr;
    const MaterialParameter* emissionParam = nullptr;
    const MaterialParameter* emissiveParam = nullptr;
    const MaterialParameter* emissivePowerParam = nullptr;
    const MaterialParameter* subsurfaceColorParam = nullptr;
    const MaterialParameter* subsurfaceStrengthParam = nullptr;
    const MaterialParameter* sheenColorParam = nullptr;
    const MaterialParameter* clearCoatParam = nullptr;
    const MaterialParameter* clearCoatRoughnessParam = nullptr;
    const MaterialParameter* anisotropyParam = nullptr;
    const MaterialParameter* shadingParamsParam = nullptr;

    // 단일 순회 + 무할당 대소문자 무시 비교로 드로우콜당 문자열 할당 제거
    for (const auto& [key, param] : m_Parameters)
    {
        if (EqualsIgnoreCaseAscii(key, "BaseColor"))
            baseColorParam = &param;
        else if (EqualsIgnoreCaseAscii(key, "Color"))
            colorParam = &param;
        else if (EqualsIgnoreCaseAscii(key, "Roughness") && param.data.size() >= sizeof(float))
            outConstants.roughness = *reinterpret_cast<const float*>(param.data.data());
        else if (EqualsIgnoreCaseAscii(key, "Metallic") && param.data.size() >= sizeof(float))
            outConstants.metallic = *reinterpret_cast<const float*>(param.data.data());
        else if (EqualsIgnoreCaseAscii(key, "Cavity") && param.data.size() >= sizeof(float))
            outConstants.cavity = *reinterpret_cast<const float*>(param.data.data());
        else if (EqualsIgnoreCaseAscii(key, "AO") && param.data.size() >= sizeof(float))
            outConstants.ao = *reinterpret_cast<const float*>(param.data.data());
        else if (EqualsIgnoreCaseAscii(key, "SpecularLevel") && param.data.size() >= sizeof(float))
            outConstants.specularLevel = *reinterpret_cast<const float*>(param.data.data());
        else if (EqualsIgnoreCaseAscii(key, "SubsurfaceColor"))
            subsurfaceColorParam = &param;
        else if (EqualsIgnoreCaseAscii(key, "SubsurfaceStrength"))
            subsurfaceStrengthParam = &param;
        else if (EqualsIgnoreCaseAscii(key, "SheenColor"))
            sheenColorParam = &param;
        else if (EqualsIgnoreCaseAscii(key, "ClearCoat"))
            clearCoatParam = &param;
        else if (EqualsIgnoreCaseAscii(key, "ClearCoatRoughness"))
            clearCoatRoughnessParam = &param;
        else if (EqualsIgnoreCaseAscii(key, "Anisotropy"))
            anisotropyParam = &param;
        else if (EqualsIgnoreCaseAscii(key, "ShadingParams"))
            shadingParamsParam = &param;
        else if (EqualsIgnoreCaseAscii(key, "EmissiveColor"))
            emissiveColorParam = &param;
        else if (EqualsIgnoreCaseAscii(key, "Emission"))
            emissionParam = &param;
        else if (EqualsIgnoreCaseAscii(key, "Emissive"))
            emissiveParam = &param;
        else if (EqualsIgnoreCaseAscii(key, "EmissivePower") || EqualsIgnoreCaseAscii(key, "EmissiveIntensity"))
            emissivePowerParam = &param;
    }

    if (baseColorParam && baseColorParam->data.size() >= sizeof(vec4))
        outConstants.baseColor = *reinterpret_cast<const vec4*>(baseColorParam->data.data());
    else if (colorParam && colorParam->data.size() >= sizeof(vec4))
        outConstants.baseColor = *reinterpret_cast<const vec4*>(colorParam->data.data());

    // 셰이딩 모델별 _ShadingData rgb. 해당 모델의 매개변수만 읽는다.
    const auto readFloat = [](const MaterialParameter* param, float& out)
    {
        if (param && param->data.size() >= sizeof(float)) out = *reinterpret_cast<const float*>(param->data.data());
    };
    const auto readColor = [](const MaterialParameter* param, vec3& out)
    {
        if (param && param->data.size() >= sizeof(vec3)) out = *reinterpret_cast<const vec3*>(param->data.data());
    };
    switch (GetShadingModel())
    {
    case EShadingModel::Subsurface:
    {
        // 색에 세기를 곱해 RT5 rgb에 담는다. 세기 1이 기존 결과이고, 조명 셰이더는 이 값을 0~4로 제한한다.
        readColor(subsurfaceColorParam, outConstants.shadingParams);
        float strength = 1.0f;
        readFloat(subsurfaceStrengthParam, strength);
        outConstants.shadingParams *= std::clamp(strength, 0.0f, 4.0f);
        break;
    }
    case EShadingModel::Cloth: readColor(sheenColorParam, outConstants.shadingParams); break;
    case EShadingModel::ClearCoat:
        readFloat(clearCoatParam, outConstants.shadingParams.x);
        readFloat(clearCoatRoughnessParam, outConstants.shadingParams.y);
        break;
    case EShadingModel::Anisotropic:
        readFloat(anisotropyParam, outConstants.shadingParams.x);
        outConstants.shadingParams.x = std::clamp(outConstants.shadingParams.x, -1.0f, 1.0f);
        break;
    default:
        // 프로젝트 모델(G13): RT5 rgb를 매개변수 ShadingParams(float3) 그대로 쓴다. 해석은 프로젝트 조명 셰이더가 정한다.
        if (GetShadingModel() >= EShadingModel::Project8) readColor(shadingParamsParam, outConstants.shadingParams);
        break;
    }

    const MaterialParameter* emissive = emissiveColorParam ? emissiveColorParam : (emissionParam ? emissionParam : emissiveParam);
    if (emissive)
    {
        if (emissive->data.size() >= sizeof(vec4))
            outConstants.emissiveColor = vec3(*reinterpret_cast<const vec4*>(emissive->data.data()));
        else if (emissive->data.size() >= sizeof(vec3))
            outConstants.emissiveColor = *reinterpret_cast<const vec3*>(emissive->data.data());
    }
    float emissivePower = 1.0f;
    readFloat(emissivePowerParam, emissivePower);
    outConstants.emissiveColor *= std::max(0.0f, emissivePower);
}

void MaterialInterface::ApplyCustomParametersToBlob(vector<uint8>& outBlob, const MaterialBufferLayout& layout) const
{
    if (!layout.HasCustomParameters() || m_Parameters.empty()) return;

    const auto findParamCaseInsensitive = [this](std::string_view name) -> const MaterialParameter*
    {
        for (const auto& [key, param] : m_Parameters)
        {
            if (EqualsIgnoreCaseAscii(key, name))
                return &param;
        }
        return nullptr;
    };

    for (const auto& entry : layout.Entries)
    {
        // 이전 레이아웃(48부터)은 새 필드(48~63) 위에 덮어쓴다. 그 레이아웃으로 컴파일된 셰이더는 새 필드를 읽지 않는다.
        if (entry.Offset < MATERIAL_CONSTANTS_LEGACY_SIZE || entry.Offset > outBlob.size() ||
            entry.Size > outBlob.size() - entry.Offset) continue;

        const auto* param = findParamCaseInsensitive(entry.Name);
        if (!param || param->type != entry.Type || param->data.empty()) continue;

        if (entry.Type == EMaterialParameterType::Bool && entry.Size == sizeof(uint32))
        {
            const uint32 boolVal = (param->data[0] != 0) ? 1u : 0u;
            memcpy(outBlob.data() + entry.Offset, &boolVal, sizeof(uint32));
        }
        else
        {
            const size_t copySize = (std::min)(static_cast<size_t>(entry.Size), param->data.size());
            memcpy(outBlob.data() + entry.Offset, param->data.data(), copySize);
        }
    }
}

void MaterialInterface::BuildConstantBufferBlob(vector<uint8>& outBlob) const
{
    const size_t totalSize = std::clamp<size_t>(m_BufferLayout.TotalBufferSize,
        sizeof(MaterialConstants), MaterialBufferLayout::MaxBufferSize);
    const size_t alignedSize = (totalSize + 15u) & ~static_cast<size_t>(15u);
    outBlob.assign(alignedSize, 0u);

    MaterialConstants baseConstants;
    BuildMaterialConstants(baseConstants);
    memcpy(outBlob.data(), &baseConstants, sizeof(MaterialConstants));

    ApplyCustomParametersToBlob(outBlob, m_BufferLayout);
}

const vector<uint8>& MaterialInterface::GetOrBuildConstantBufferBlob(uint32 liveTextureFlagMask) const
{
    if (m_CachedConstantBlob.empty() || m_CachedConstantVersion != m_ConstantVersion ||
        m_CachedTextureFlagMask != liveTextureFlagMask)
    {
        BuildConstantBufferBlob(m_CachedConstantBlob);
        m_CachedConstantVersion = m_ConstantVersion;
        m_CachedTextureFlagMask = liveTextureFlagMask;
    }
    return m_CachedConstantBlob;
}

#pragma endregion

#pragma region Texture Binding Interface
void MaterialInterface::SetTexture(const string& name, const ResourceHandle<Texture>& texture)
{
    int32 index = FindTextureBindingIndexByName(name);
    if (index >= 0)
    {
        m_TextureBindings[index].texture = texture;
        MarkConstantBlobDirty();
        return;
    }

    MaterialTextureBinding binding;
    binding.name = name;
    binding.slot = static_cast<uint32>(m_TextureBindings.size());
    binding.texture = texture;

    m_TextureBindings.push_back(binding);
    RebuildTextureBindingCache();
}

void MaterialInterface::SetTextureBySlot(uint32 slot, const ResourceHandle<Texture>& texture)
{
    int32 index = FindTextureBindingIndexBySlot(slot);
    if (index >= 0)
    {
        m_TextureBindings[index].texture = texture;
        MarkConstantBlobDirty();
        return;
    }

    MaterialTextureBinding binding;
    binding.slot = slot;
    binding.name = std::to_string(slot);
    binding.texture = texture;

    m_TextureBindings.push_back(binding);
    RebuildTextureBindingCache();
}

void MaterialInterface::SetTextureBinding(const string& name, uint32 slot, const ResourceHandle<Texture>& texture)
{
    int32 nameIndex = FindTextureBindingIndexByName(name);
    int32 slotIndex = FindTextureBindingIndexBySlot(slot);

    if (nameIndex >= 0 && slotIndex >= 0)
    {
        if (nameIndex == slotIndex)
        {
            m_TextureBindings[nameIndex].name = name;
            m_TextureBindings[nameIndex].slot = slot;
            m_TextureBindings[nameIndex].texture = texture;
            MarkConstantBlobDirty();
            return;
        }

        m_TextureBindings[nameIndex].name = name;
        m_TextureBindings[nameIndex].slot = slot;
        m_TextureBindings[nameIndex].texture = texture;

        m_TextureBindings.erase(m_TextureBindings.begin() + slotIndex);
        RebuildTextureBindingCache();
        return;
    }

    if (nameIndex >= 0)
    {
        m_TextureBindings[nameIndex].name = name;
        m_TextureBindings[nameIndex].slot = slot;
        m_TextureBindings[nameIndex].texture = texture;
        RebuildTextureBindingCache();
        return;
    }

    if (slotIndex >= 0)
    {
        m_TextureBindings[slotIndex].name = name;
        m_TextureBindings[slotIndex].slot = slot;
        m_TextureBindings[slotIndex].texture = texture;
        RebuildTextureBindingCache();
        return;
    }

    MaterialTextureBinding binding;
    binding.name = name;
    binding.slot = slot;
    binding.texture = texture;

    m_TextureBindings.push_back(binding);
    RebuildTextureBindingCache();
}

void MaterialInterface::SetSamplerDesc(const string& name, const SamplerDesc& desc)
{
    int32 index = FindTextureBindingIndexByName(name);
    if (index < 0)
    {
        MaterialTextureBinding binding;
        binding.name = name;
        binding.slot = static_cast<uint32>(m_TextureBindings.size());
        binding.hasCustomSampler = true;
        binding.samplerDesc = desc;
        m_TextureBindings.push_back(binding);
        RebuildTextureBindingCache();
        return;
    }

    m_TextureBindings[index].hasCustomSampler = true;
    m_TextureBindings[index].samplerDesc = desc;
}

void MaterialInterface::SetSamplerDescBySlot(uint32 slot, const SamplerDesc& desc)
{
    int32 index = FindTextureBindingIndexBySlot(slot);
    if (index < 0)
    {
        MaterialTextureBinding binding;
        binding.slot = slot;
        binding.name = std::to_string(slot);
        binding.hasCustomSampler = true;
        binding.samplerDesc = desc;
        m_TextureBindings.push_back(binding);
        RebuildTextureBindingCache();
        return;
    }

    m_TextureBindings[index].hasCustomSampler = true;
    m_TextureBindings[index].samplerDesc = desc;
}

Texture* MaterialInterface::GetTexture(const string& name) const
{
    int32 index = FindTextureBindingIndexByName(name);
    if (index >= 0)
    {
        return m_TextureBindings[index].texture.Get();
    }
    return nullptr;
}

Texture* MaterialInterface::GetTextureBySlot(uint32 slot) const
{
    int32 index = FindTextureBindingIndexBySlot(slot);
    if (index >= 0)
    {
        return m_TextureBindings[index].texture.Get();
    }
    return nullptr;
}

ResourceHandle<Texture> MaterialInterface::GetTextureHandle(const string& name) const
{
    int32 index = FindTextureBindingIndexByName(name);
    if (index >= 0)
    {
        return m_TextureBindings[index].texture;
    }
    return ResourceHandle<Texture>();
}

ResourceHandle<Texture> MaterialInterface::GetTextureHandleBySlot(uint32 slot) const
{
    int32 index = FindTextureBindingIndexBySlot(slot);
    if (index >= 0)
    {
        return m_TextureBindings[index].texture;
    }
    return ResourceHandle<Texture>();
}

const Engine::SamplerDesc* MaterialInterface::GetSamplerDesc(const string& name) const
{
    int32 index = FindTextureBindingIndexByName(name);
    if (index >= 0 && m_TextureBindings[index].hasCustomSampler)
    {
        return &m_TextureBindings[index].samplerDesc;
    }
    return nullptr;
}

const Engine::SamplerDesc* MaterialInterface::GetSamplerDescBySlot(uint32 slot) const
{
    int32 index = FindTextureBindingIndexBySlot(slot);
    if (index >= 0 && m_TextureBindings[index].hasCustomSampler)
    {
        return &m_TextureBindings[index].samplerDesc;
    }
    return nullptr;
}

bool MaterialInterface::HasTextureBinding(const string& name) const
{
    return FindTextureBindingIndexByName(name) >= 0;
}

bool MaterialInterface::HasTextureBindingBySlot(uint32 slot) const
{
    return FindTextureBindingIndexBySlot(slot) >= 0;
}

void MaterialInterface::RemoveTextureBinding(const string& name)
{
    int32 index = FindTextureBindingIndexByName(name);
    if (index < 0) return;

    m_TextureBindings.erase(m_TextureBindings.begin() + index);
    RebuildTextureBindingCache();
}

void MaterialInterface::RemoveTextureBindingBySlot(uint32 slot)
{
    int32 index = FindTextureBindingIndexBySlot(slot);
    if (index < 0) return;

    m_TextureBindings.erase(m_TextureBindings.begin() + index);
    RebuildTextureBindingCache();
}

void MaterialInterface::ClearTextureBindings()
{
    m_TextureBindings.clear();
    m_TextureNameToIndex.clear();
    m_TextureSlotToIndex.clear();
    MarkConstantBlobDirty();
}

void MaterialInterface::SyncTextureBindings(const vector<MaterialTextureDescriptor>& descriptors)
{
    m_TextureDescriptors = descriptors;
    for (const auto& desc : descriptors)
    {
        int32 existingIndex = FindTextureBindingIndexBySlot(desc.Slot);
        ResourceHandle<Texture> defaultTex;
        if (!desc.DefaultTextureUri.empty() && (existingIndex < 0 || !m_TextureBindings[existingIndex].texture.IsValid()))
        {
            auto& rm = ResourceManager::Get();
            const wstring wUri = Unicode::Utf8ToWide(desc.DefaultTextureUri);
            defaultTex = rm.GetResourceHandle<Texture>(wUri);
            if (!defaultTex.IsValid())
                defaultTex = ResourceHandle<Texture>(rm.LoadFile(wUri));
        }

        if (existingIndex < 0)
        {
            string bindingName = desc.Name.empty() ? ("TextureSlot" + std::to_string(desc.Slot)) : desc.Name;
            SetTextureBinding(bindingName, desc.Slot, defaultTex);
        }
        else
        {
            if (!desc.Name.empty() && (m_TextureBindings[existingIndex].name.empty() ||
                m_TextureBindings[existingIndex].name.rfind("TextureSlot", 0) == 0))
            {
                m_TextureBindings[existingIndex].name = desc.Name;
                RebuildTextureBindingCache();
            }
            if (!m_TextureBindings[existingIndex].texture.IsValid() && defaultTex.IsValid())
            {
                SetTextureBySlot(desc.Slot, defaultTex);
            }
        }
    }
}
#pragma endregion

#pragma region Shader
Shader* MaterialInterface::GetVertexShader(ERenderPassType passType) const
{
    for (const auto& binding : m_PassShaders)
    {
        if (binding.passType == passType && binding.vertexShader.IsValid() &&
            (binding.pixelShader.IsValid() || passType == ERenderPassType::Shadow))
            return binding.vertexShader.Get();
    }
    if (passType == m_PrimaryPassType || m_PrimaryPassType == ERenderPassType::Custom)
        return m_VertexShaderHandle.Get();
    return nullptr;
}

Shader* MaterialInterface::GetPixelShader(ERenderPassType passType) const
{
    for (const auto& binding : m_PassShaders)
    {
        if (binding.passType == passType && binding.pixelShader.IsValid() &&
            (binding.vertexShader.IsValid() || passType == ERenderPassType::Shadow))
            return binding.pixelShader.Get();
    }
    if (passType == m_PrimaryPassType || m_PrimaryPassType == ERenderPassType::Custom)
        return m_PixelShaderHandle.Get();
    return nullptr;
}

void MaterialInterface::SetPassShader(ERenderPassType passType, const ResourceHandle<Shader>& vs, const ResourceHandle<Shader>& ps)
{
    for (auto& binding : m_PassShaders)
    {
        if (binding.passType == passType)
        {
            binding.vertexShader = vs;
            binding.pixelShader = ps;
            return;
        }
    }
    m_PassShaders.push_back({ passType, vs, ps });
}

bool MaterialInterface::HasPassShader(ERenderPassType passType) const
{
    for (const auto& binding : m_PassShaders)
    {
        if (binding.passType == passType)
            return true;
    }
    return false;
}

void MaterialInterface::RemovePassShader(ERenderPassType passType)
{
    std::erase_if(m_PassShaders, [passType](const MaterialPassShader& item) { return item.passType == passType; });
}
#pragma endregion

#pragma region Getter
BlendState MaterialInterface::GetBlendState()
{
    return BlendState(GetBlendMode());
}
#pragma endregion

#pragma region Bind
uint32 MaterialInterface::TextureFeatureFlags(uint32 slot, const Texture* texture)
{
    const auto* rhiTexture = texture ? texture->GetAvailableRHITexture() : nullptr;
    const bool isBC5 = !texture || (rhiTexture && rhiTexture->GetFormat() == ETextureFormat::BC5_RG_UNORM);
    // 슬롯 4 이상은 GPU에 아직 올라가지 않은 텍스처를 없는 것으로 본다(기존 동작 유지).
    if (slot >= 4 && texture && !rhiTexture) return 0u;
    return MaterialTextureFlag(slot) | (isBC5 ? MaterialTextureBC5Flag(slot) : 0u);
}

namespace
{
    const BuiltInMaterialParameterSpec kBuiltInParamTable[] = {
        // Surface (Geometry)
        { "BaseColor",          EMaterialParameterType::Float4, EMaterialParameterCategory::Surface,      vec4(1.0f, 1.0f, 1.0f, 1.0f), 0.0f, 1.0f, true  },
        { "Roughness",          EMaterialParameterType::Float,  EMaterialParameterCategory::Surface,      vec4(0.2f, 0.0f, 0.0f, 0.0f), 0.0f, 1.0f, false },
        { "Metallic",           EMaterialParameterType::Float,  EMaterialParameterCategory::Surface,      vec4(0.0f, 0.0f, 0.0f, 0.0f), 0.0f, 1.0f, false },
        { "SpecularLevel",      EMaterialParameterType::Float,  EMaterialParameterCategory::Surface,      vec4(0.5f, 0.0f, 0.0f, 0.0f), 0.0f, 1.0f, false },
        { "AO",                 EMaterialParameterType::Float,  EMaterialParameterCategory::Surface,      vec4(1.0f, 0.0f, 0.0f, 0.0f), 0.0f, 1.0f, false },
        { "Cavity",             EMaterialParameterType::Float,  EMaterialParameterCategory::Surface,      vec4(0.5f, 0.0f, 0.0f, 0.0f), 0.0f, 1.0f, false },
        { "EmissiveColor",      EMaterialParameterType::Float3, EMaterialParameterCategory::Surface,      vec4(0.0f, 0.0f, 0.0f, 0.0f), 0.0f, 1.0f, true  },
        { "EmissivePower",      EMaterialParameterType::Float,  EMaterialParameterCategory::Surface,      vec4(1.0f, 0.0f, 0.0f, 0.0f), 0.0f, 50.0f, false },
        // Blend (Masked)
        { "AlphaCutoff",        EMaterialParameterType::Float,  EMaterialParameterCategory::Blend,        vec4(DEFAULT_ALPHA_CUTOFF, 0.0f, 0.0f, 0.0f), 0.0f, 1.0f, false },
        // ShadingModel
        { "SubsurfaceColor",    EMaterialParameterType::Float3, EMaterialParameterCategory::ShadingModel, vec4(1.0f, 0.55f, 0.40f, 0.0f), 0.0f, 1.0f, true  },
        { "SubsurfaceStrength", EMaterialParameterType::Float,  EMaterialParameterCategory::ShadingModel, vec4(1.0f, 0.0f, 0.0f, 0.0f),   0.0f, 4.0f, false },
        { "ClearCoat",          EMaterialParameterType::Float,  EMaterialParameterCategory::ShadingModel, vec4(1.0f, 0.0f, 0.0f, 0.0f),   0.0f, 1.0f, false },
        { "ClearCoatRoughness", EMaterialParameterType::Float,  EMaterialParameterCategory::ShadingModel, vec4(0.1f, 0.0f, 0.0f, 0.0f),   0.0f, 1.0f, false },
        { "SheenColor",         EMaterialParameterType::Float3, EMaterialParameterCategory::ShadingModel, vec4(0.5f, 0.5f, 0.5f, 0.0f),   0.0f, 1.0f, true  },
        { "Anisotropy",         EMaterialParameterType::Float,  EMaterialParameterCategory::ShadingModel, vec4(0.0f, 0.0f, 0.0f, 0.0f),  -1.0f, 1.0f, false },
        { "ShadingParams",      EMaterialParameterType::Float3, EMaterialParameterCategory::ShadingModel, vec4(0.0f, 0.0f, 0.0f, 0.0f),   0.0f, 1.0f, false },
    };

    const BuiltInMaterialParameterSpec& RequireBuiltInSpec(std::string_view name)
    {
        for (const auto& spec : kBuiltInParamTable)
            if (EqualsIgnoreCaseAscii(spec.name, name)) return spec;
        return kBuiltInParamTable[0];
    }
}

BEGIN(Engine)

std::vector<BuiltInMaterialParameterSpec> GetBuiltInMaterialParameterSpecs(
    EMaterialDomain domain, ERenderPassType primaryPass, EShadingModel shadingModel, EBlendMode blendMode)
{
    std::vector<BuiltInMaterialParameterSpec> result;
    if (domain == EMaterialDomain::Surface && primaryPass == ERenderPassType::Geometry)
    {
        result.push_back(RequireBuiltInSpec("BaseColor"));
        if (shadingModel != EShadingModel::Unlit)
        {
            result.push_back(RequireBuiltInSpec("Roughness"));
            result.push_back(RequireBuiltInSpec("Metallic"));
            result.push_back(RequireBuiltInSpec("SpecularLevel"));
            result.push_back(RequireBuiltInSpec("AO"));
            result.push_back(RequireBuiltInSpec("Cavity"));
        }
        result.push_back(RequireBuiltInSpec("EmissiveColor"));
        result.push_back(RequireBuiltInSpec("EmissivePower"));

        switch (shadingModel)
        {
        case EShadingModel::Subsurface:
            result.push_back(RequireBuiltInSpec("SubsurfaceColor"));
            result.push_back(RequireBuiltInSpec("SubsurfaceStrength"));
            break;
        case EShadingModel::ClearCoat:
            result.push_back(RequireBuiltInSpec("ClearCoat"));
            result.push_back(RequireBuiltInSpec("ClearCoatRoughness"));
            break;
        case EShadingModel::Cloth:
            result.push_back(RequireBuiltInSpec("SheenColor"));
            break;
        case EShadingModel::Anisotropic:
            result.push_back(RequireBuiltInSpec("Anisotropy"));
            break;
        default:
            if (shadingModel >= EShadingModel::Project8)
                result.push_back(RequireBuiltInSpec("ShadingParams"));
            break;
        }
    }

    if (blendMode == EBlendMode::Masked)
        result.push_back(RequireBuiltInSpec("AlphaCutoff"));

    return result;
}

const BuiltInMaterialParameterSpec* FindBuiltInMaterialParameterSpec(std::string_view name)
{
    if (EqualsIgnoreCaseAscii(name, "Color")) return &RequireBuiltInSpec("BaseColor");
    if (EqualsIgnoreCaseAscii(name, "Emission") || EqualsIgnoreCaseAscii(name, "Emissive"))
        return &RequireBuiltInSpec("EmissiveColor");
    if (EqualsIgnoreCaseAscii(name, "EmissiveIntensity"))
        return &RequireBuiltInSpec("EmissivePower");
    for (const auto& spec : kBuiltInParamTable)
        if (EqualsIgnoreCaseAscii(spec.name, name)) return &spec;
    return nullptr;
}

MaterialParameter MakeMaterialParameterFromSpec(const BuiltInMaterialParameterSpec& spec)
{
    switch (spec.type)
    {
    case EMaterialParameterType::Float:
        return MaterialParameter(spec.type, &spec.defaultValue.x, sizeof(f32), 0, spec.minValue, spec.maxValue, "", spec.isColor);
    case EMaterialParameterType::Float3:
    {
        const vec3 v(spec.defaultValue.x, spec.defaultValue.y, spec.defaultValue.z);
        return MaterialParameter(spec.type, &v, sizeof(vec3), 0, spec.minValue, spec.maxValue, "", spec.isColor);
    }
    case EMaterialParameterType::Float4:
        return MaterialParameter(spec.type, &spec.defaultValue, sizeof(vec4), 0, spec.minValue, spec.maxValue, "", spec.isColor);
    default:
        return MaterialParameter(spec.type, &spec.defaultValue.x, sizeof(f32), 0, spec.minValue, spec.maxValue, "", spec.isColor);
    }
}

namespace
{
    bool IsStandardMaterialConstantMember(std::string_view name)
    {
        return EqualsIgnoreCaseAscii(name, "materialFlags") ||
            EqualsIgnoreCaseAscii(name, "roughness") ||
            EqualsIgnoreCaseAscii(name, "metallic") ||
            EqualsIgnoreCaseAscii(name, "cavity") ||
            EqualsIgnoreCaseAscii(name, "baseColor") ||
            EqualsIgnoreCaseAscii(name, "emissiveColor") ||
            EqualsIgnoreCaseAscii(name, "ao") ||
            EqualsIgnoreCaseAscii(name, "shadingParams") ||
            EqualsIgnoreCaseAscii(name, "specularLevel");
    }

    bool IsPaddingMemberName(std::string_view name)
    {
        return name.empty() ||
            (name.size() >= 3 && EqualsIgnoreCaseAscii(name.substr(0, 3), "pad")) ||
            (name.size() >= 4 && EqualsIgnoreCaseAscii(name.substr(0, 4), "_pad"));
    }

    EMaterialParameterType ToMaterialParameterType(const ShaderUniformMemberInfo& member)
    {
        if (member.Columns == 4 && member.VectorSize == 4)
            return EMaterialParameterType::Matrix;
        if (member.BaseType == EShaderMemberBaseType::Bool)
            return EMaterialParameterType::Bool;
        if (member.BaseType == EShaderMemberBaseType::Int || member.BaseType == EShaderMemberBaseType::UInt)
            return EMaterialParameterType::Int;
        if (member.VectorSize == 2) return EMaterialParameterType::Float2;
        if (member.VectorSize == 3) return EMaterialParameterType::Float3;
        if (member.VectorSize == 4) return EMaterialParameterType::Float4;
        return EMaterialParameterType::Float;
    }

    uint32 DefaultSizeForParameterType(EMaterialParameterType type)
    {
        switch (type)
        {
        case EMaterialParameterType::Float: return sizeof(f32);
        case EMaterialParameterType::Float2: return sizeof(vec2);
        case EMaterialParameterType::Float3: return sizeof(vec3);
        case EMaterialParameterType::Float4: return sizeof(vec4);
        case EMaterialParameterType::Int: return sizeof(int32);
        case EMaterialParameterType::Bool: return sizeof(bool);
        case EMaterialParameterType::Matrix: return sizeof(mat4);
        default: return sizeof(f32);
        }
    }
}

ReflectedMaterialSchema ReflectMaterialShaders(const MaterialInterface& material)
{
    ReflectedMaterialSchema schema;
    const ERenderPassType primaryPass = material.GetPrimaryPassType();
    const Shader* shaders[] = { material.GetPixelShader(primaryPass), material.GetVertexShader(primaryPass) };

    const auto hasParam = [&schema](std::string_view name)
    {
        for (const auto& entry : schema.customParameters)
            if (EqualsIgnoreCaseAscii(entry.Name, name)) return true;
        return false;
    };
    const auto hasSlot = [&schema](uint32 slot)
    {
        for (const auto& tex : schema.textureSlots)
            if (tex.slot == slot) return true;
        return false;
    };

    for (const Shader* shader : shaders)
    {
        if (!shader) continue;
        const ShaderReflectionInfo& refl = shader->GetReflection();
        for (const auto& res : refl.Resources)
        {
            if (res.Kind == EShaderResourceKind::UniformBuffer && res.Set == 3u && res.Binding == 0u)
            {
                const bool hasStandardHeader = !res.Members.empty() &&
                    EqualsIgnoreCaseAscii(res.Members[0].Name, "materialFlags");
                for (const auto& member : res.Members)
                {
                    if (IsPaddingMemberName(member.Name)) continue;
                    if (hasStandardHeader && (member.Offset < sizeof(MaterialConstants) || IsStandardMaterialConstantMember(member.Name)))
                        continue;
                    if (hasParam(member.Name)) continue;

                    MaterialParameterEntry entry;
                    entry.Name = member.Name;
                    entry.Type = ToMaterialParameterType(member);
                    entry.Offset = member.Offset;
                    entry.Size = member.Size > 0 ? member.Size : DefaultSizeForParameterType(entry.Type);
                    schema.customParameters.push_back(std::move(entry));
                }
            }
            else if ((res.Kind == EShaderResourceKind::SeparateImage || res.Kind == EShaderResourceKind::SampledImage) &&
                res.Set == 1u && res.Binding < 16u)
            {
                if (!hasSlot(res.Binding))
                    schema.textureSlots.push_back({ res.Binding, res.Name });
            }
        }
    }

    std::sort(schema.textureSlots.begin(), schema.textureSlots.end(),
        [](const ReflectedMaterialTextureSlot& a, const ReflectedMaterialTextureSlot& b) { return a.slot < b.slot; });
    return schema;
}

END

void MaterialInterface::BuildMaterialConstants(MaterialConstants& outConstants) const
{
    outConstants = MaterialConstants{};

    // 1. 등록된 유효 텍스처 슬롯에 따라 비트 플래그 설정
    for (const auto& binding : m_TextureBindings)
    {
        if (const auto* texture = binding.texture.Get())
            outConstants.materialFlags |= TextureFeatureFlags(binding.slot, texture);
    }

    const auto shadingModel = GetShadingModel();
    // 모델별 _ShadingData rgb 기본값은 kBuiltInParamTable(단일 진실 원천)에서 가져온다.
    if (shadingModel == EShadingModel::Subsurface)
        outConstants.shadingParams = vec3(RequireBuiltInSpec("SubsurfaceColor").defaultValue);
    else if (shadingModel == EShadingModel::ClearCoat)
        outConstants.shadingParams = vec3(RequireBuiltInSpec("ClearCoat").defaultValue.x, RequireBuiltInSpec("ClearCoatRoughness").defaultValue.x, 0.0f);
    else if (shadingModel == EShadingModel::Cloth)
        outConstants.shadingParams = vec3(RequireBuiltInSpec("SheenColor").defaultValue);
    ApplyParameterConstants(outConstants);
    // Anisotropic의 기본 세기는 0(등방)이다. 회전각(RT5 g)은 G-Buffer PS가 접선에서 계산한다.
    if (shadingModel <= EShadingModel::Project15)
        outConstants.materialFlags |= static_cast<uint32>(shadingModel) << MATERIAL_SHADING_MODEL_SHIFT;
    outConstants.materialFlags = PackMaterialAlphaCutoff(outConstants.materialFlags,
        GetBlendMode() == EBlendMode::Masked, GetAlphaCutoff());
}

EResult MaterialInterface::BindGraphSamplers(const vector<MaterialSamplerDescriptor>& samplers)
{
    RHI* rhi = Renderer::Get().GetRHI();
    if (!rhi) return EResult::Fail;
    for (const auto& descriptor : samplers)
    {
        RHISampler* sampler = SamplerManager::Get().GetOrCreateSampler(descriptor.Desc);
        if (!sampler) return EResult::Fail;
        // 미지원 백엔드(NotImplemented)는 그 칸이 슬롯 텍스처의 샘플러로 남는다.
        if (const EResult result = rhi->BindMaterialSampler(sampler, descriptor.Register); IsFailure(result) && result != EResult::NotImplemented)
            return result;
    }
    return EResult::Success;
}

EResult MaterialInterface::Bind(uint32 slot)
{
    RHI* rhi = Renderer::Get().GetRHI();
    if (!rhi) return EResult::Fail;

    auto* defaultSampler = SamplerManager::Get().GetDefaultSampler();
    std::array<bool, 11> slotBound{}; // gbufferPS가 읽는 t0~t10
    uint32 liveTextureFlagMask = 0u;

    // 1. 등록된 텍스처 바인딩
    for (auto& binding : m_TextureBindings)
    {
        Texture* texture = binding.texture.Get();
        if (!texture) continue;

        RHISampler* sampler = binding.hasCustomSampler
            ? SamplerManager::Get().GetOrCreateSampler(binding.samplerDesc)
            : defaultSampler;
        if (!sampler) return EResult::Fail;

        ResourceStreamer::NoteBound(*texture);
        liveTextureFlagMask |= TextureFeatureFlags(binding.slot, texture);
        RHITexture* rhiTexture = texture->GetAvailableRHITexture();
        if (!rhiTexture) continue;

        if (IsFailure(rhi->BindTextureSampler(rhiTexture, sampler, binding.slot)))
            return EResult::Fail;

        if (binding.slot < slotBound.size())
            slotBound[binding.slot] = true;
    }

    // 2. [상태 누수 방지]: 머티리얼에 지정되지 않은 빈 슬롯을 nullptr로 해제하여 이전 드로우콜 잔류 방지
    for (uint32 s = 0; s < slotBound.size(); ++s)
    {
        if (!slotBound[s])
            (void)rhi->BindTexture(nullptr, s);
    }
    if (IsFailure(BindGraphSamplers(m_SamplerDescriptors)))
        return EResult::Fail;

    // 3. 캐시된 머티리얼 상수 버퍼 바인딩 (무할당 재사용, 변경 시에만 재구성)
    const vector<uint8>& constantBlob = GetOrBuildConstantBufferBlob(liveTextureFlagMask);
    return rhi->BindConstantBuffer(constantBlob.data(), static_cast<uint32>(constantBlob.size()), slot);
}
#pragma endregion
