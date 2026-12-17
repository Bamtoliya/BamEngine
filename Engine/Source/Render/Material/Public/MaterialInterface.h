#pragma once

#include "Resource.h"
#include "Shader.h"
#include "Texture.h"
#include "RHITypes.h"
#include "ResourceHandle.h"
#include "AssetId.h"
#include "RHISampler.h"
#include "RenderPassTypes.h"
#include <cstring>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <vector>

BEGIN(Engine)

// 셰이더 그래프가 만드는 표면 종류. 저장값은 정수이므로 순서를 바꾸지 않는다.
ENUM()
enum class EMaterialDomain : uint8
{
	Surface, // 일반 메시: 그래프가 정점·픽셀 셰이더를 모두 만든다
	Terrain, // 지형: 정점 셰이더는 엔진 terrainVS(높이 변위), 그래프는 픽셀 표면만 만든다(Terrain.* 노드 사용 가능)
	Decal,      // 데칼(G11): 정점 셰이더는 엔진 decalVS, 그래프는 디퍼드 데칼 PS의 RT0~2 표면 값만 만든다. DecalComponent만 그린다
	PostProcess,// 후처리(G11b): 정점 셰이더는 FullscreenQuadVS, 그래프는 PostProcess 패스 PS. 후처리 스택의 톤매핑 전 효과로 쓴다
	Particle    // 파티클(E1): 정점 셰이더는 gbufferGpuParticleVS(또는 스프라이트 VS), 그래프는 ForwardTransparent 파티클 PS를 만든다
};

STRUCT()
struct MaterialTextureBinding
{
	REFLECT_BODY()

	PROPERTY(EDITABLE)
	uint32 slot = 0;

	PROPERTY(EDITABLE)
	string name = {};

	PROPERTY(EDITABLE)
	ResourceHandle<Texture> texture;

	PROPERTY(EDITABLE)
	bool hasCustomSampler = false;

	PROPERTY(EDITABLE)
	SamplerDesc samplerDesc = {};

	bool operator==(const MaterialTextureBinding& other) const = default;
};

STRUCT()
struct MaterialPassShader
{
	REFLECT_BODY()
	PROPERTY(EDITABLE)
	ERenderPassType passType = ERenderPassType::Geometry;
	PROPERTY(EDITABLE)
	ResourceHandle<Shader> vertexShader;
	PROPERTY(EDITABLE)
	ResourceHandle<Shader> pixelShader;
	bool operator==(const MaterialPassShader& other) const = default;
};
struct MaterialPassShaderDesc
{
	ERenderPassType PassType = ERenderPassType::Geometry;
	ResourceHandle<Shader> VertexShaderHandle;
	ResourceHandle<Shader> PixelShaderHandle;
};

// 1. 머티리얼 비트 플래그 열거형 정의
ENUM()
enum class EMaterialFeatureFlags : uint32
{
	None = 0,
	HasDiffuse = 1 << 0, // 슬롯 0: Base Color / Albedo Map
	HasNormal = 1 << 1, // 슬롯 1: Normal Map
	HasPBR = 1 << 2, // 슬롯 2: PBR Map (Roughness/Metallic/Cavity/AO)
	HasEmissive = 1 << 3, // 슬롯 3: Emissive Map
	HasRoughnessMap = 1 << 4, // 슬롯 7: 분리 Roughness (R)
	HasMetallicMap = 1 << 5, // 슬롯 8: 분리 Metallic (R)
	HasAOMap = 1 << 6, // 슬롯 9: 분리 AO (R)
	HasCavityMap = 1 << 7, // 슬롯 10: 분리 Cavity (R)
	NormalMapBC5 = 1 << 8, // 슬롯 1: BC5 XY 노멀, 셰이더에서 Z 복원
	Texture0BC5 = 1 << 9,
	Texture2BC5 = 1 << 10,
	Texture3BC5 = 1 << 11,
	HasParallaxHeight = 1 << 12, // 슬롯 4: POM 높이 맵
	HasTexture5 = 1 << 13, // 슬롯 5: 커스텀 텍스처 5
	HasTexture6 = 1 << 14, // 슬롯 6: 커스텀 텍스처 6
	Texture6BC5 = 1 << 15, // 슬롯 6: BC5 노멀
	// 비트 16~19는 셰이딩 모델, 24~31은 알파 기준값. 20~22는 셰이더 그래프 슬롯 4·5·7의 BC5 노멀 표시.
	Texture4BC5 = 1 << 20,
	Texture5BC5 = 1 << 21,
	Texture7BC5 = 1 << 22,
};
ENABLE_BITMASK_OPERATORS(EMaterialFeatureFlags)

// 재질 텍스처 슬롯(t0~t10)에 텍스처가 묶였음을 나타내는 비트. 슬롯마다 비트 위치가 달라(4→12, 7→4 등) 표로 둔다.
// shading_flags.hlsli·ShaderGraphCompiler가 같은 값을 써야 한다(MaterialFeatureFlagsCheck가 검사).
constexpr uint32 MaterialTextureFlag(uint32 slot)
{
	constexpr uint32 bits[] = { 0, 1, 2, 3, 12, 13, 14, 4, 5, 6, 7 };
	return slot < 11u ? 1u << bits[slot] : 0u;
}

// 슬롯의 텍스처가 BC5 노멀(XY만 저장)일 때 켜는 비트. 없는 슬롯(8~10)은 0.
constexpr uint32 MaterialTextureBC5Flag(uint32 slot)
{
	constexpr uint32 bits[] = { 9, 8, 10, 11, 20, 21, 15, 22 };
	return slot < 8u ? 1u << bits[slot] : 0u;
}
ENUM()
enum class EShadingModel : uint8
{
	DefaultLit = 0,
	Unlit = 1,
	Toon = 2,
	Subsurface = 3,
	ClearCoat = 4, // MaterialConstants.shadingParams: x 코트 양, y 코트 거칠기
	Cloth = 5,     // MaterialConstants.shadingParams: 시트(Sheen) 색
	Anisotropic = 6, // MaterialConstants.shadingParams: x 이방성 세기(-1~1, 양수면 접선 방향으로 늘어남). 접선은 메시 접선(그래프는 anisotropyDirection 핀)
	// 7은 엔진 예약. 8~15는 프로젝트 모델(G13): 프로젝트 조명 셰이더(Project://Shader/hlsl/projectLightingPS.hlsl)가 그리고, 없으면 DefaultLit다.
	// shadingParams(RT5 rgb)의 해석은 프로젝트 모델이 정한다(재질 상수 기본값 0).
	Project8 = 8, Project9 = 9, Project10 = 10, Project11 = 11, Project12 = 12, Project13 = 13, Project14 = 14, Project15 = 15,
};

// shading_flags.hlsli의 MATERIAL_SHADING_MODEL_SHIFT 및 SHADING_MODEL_*와 일치한다.
inline constexpr uint32 MATERIAL_SHADING_MODEL_SHIFT = 16u;

// 2. HLSL 16바이트 정렬을 준수하는 머티리얼 상수 버퍼 구조체 (총 64바이트)
struct MaterialConstants
{
	uint32 materialFlags = 0;
	float  roughness = 0.2f;
	float  metallic = 0.0f;
	float  cavity = 0.5f;
	vec4   baseColor = vec4(1.0f);
	vec3   emissiveColor = vec3(0.0f);
	float  ao = 1.0f;
	vec3   shadingParams = vec3(0.0f); // G-Buffer _ShadingData rgb. 의미는 셰이딩 모델마다 다르다(GBufferRedesignPlan.md 3.1).
	float  specularLevel = 0.5f;       // 비금속 F0 = 0.08 × specularLevel. 0.5가 기존 0.04.
};
static_assert(sizeof(MaterialConstants) == 64, "MaterialConstants must be 64 bytes (aligned to 16 bytes)");
// 2026-12 이전 MaterialConstants 크기. 이 오프셋부터 저장된 재질 매개변수(이전 그래프 셰이더가 읽는 위치)를 그대로 쓴다.
inline constexpr uint32 MATERIAL_CONSTANTS_LEGACY_SIZE = 48u;

// Masked 재질의 알파 기준값을 materialFlags의 상위 8비트에 담는다. 0은 Masked가 아니라는 뜻이며
// shading_flags.hlsli의 GetAlphaDiscardThreshold와 일치해야 한다.
inline constexpr uint32 MATERIAL_ALPHA_CUTOFF_SHIFT = 24u;
inline constexpr f32 DEFAULT_ALPHA_CUTOFF = 0.5f;
constexpr uint32 PackMaterialAlphaCutoff(uint32 materialFlags, bool masked, f32 cutoff)
{
	materialFlags &= (1u << MATERIAL_ALPHA_CUTOFF_SHIFT) - 1u;
	if (!masked) return materialFlags;
	const f32 clamped = cutoff >= 0.0f ? (cutoff <= 1.0f ? cutoff : 1.0f) : 0.0f; // NaN은 0으로 처리
	const uint32 encoded = static_cast<uint32>(clamped * 255.0f + 0.5f);
	return materialFlags | ((encoded > 0u ? encoded : 1u) << MATERIAL_ALPHA_CUTOFF_SHIFT);
}

ENUM()
enum class EMaterialParameterType
{
	Float,
	Float2,
	Float3,
	Float4,
	Int,
	Bool,
	Matrix,
};

STRUCT()
struct MaterialParameter
{
	REFLECT_BODY()

	PROPERTY()
	EMaterialParameterType type = EMaterialParameterType::Float;

	PROPERTY()
	uint32 offset = 0;

	PROPERTY()
	std::vector<uint8> data;

	PROPERTY()
	std::vector<uint8> defaultValue;

	PROPERTY()
	f32 minValue = 0.0f;

	PROPERTY()
	f32 maxValue = 1.0f;

	PROPERTY()
	string displayNameKey;

	PROPERTY()
	bool isColor = false;

	MaterialParameter() = default;
	MaterialParameter(EMaterialParameterType t, const void* ptr, size_t size, uint32 inOffset = 0,
		f32 inMin = 0.0f, f32 inMax = 1.0f, const string& inKey = "", bool inIsColor = false)
		: type(t), offset(inOffset), data(size), defaultValue(size),
		minValue(inMin), maxValue(inMax), displayNameKey(inKey), isColor(inIsColor)
	{
		std::memcpy(data.data(), ptr, size);
		std::memcpy(defaultValue.data(), ptr, size);
	}

	bool operator==(const MaterialParameter& other) const = default;
};

enum class EMaterialParameterCategory : uint8
{
	Surface = 0,
	ShadingModel = 1,
	Blend = 2,
	Custom = 3,
};

struct BuiltInMaterialParameterSpec
{
	const char* name = "";
	EMaterialParameterType type = EMaterialParameterType::Float;
	EMaterialParameterCategory category = EMaterialParameterCategory::Surface;
	vec4 defaultValue = vec4(0.0f);
	f32 minValue = 0.0f;
	f32 maxValue = 1.0f;
	bool isColor = false;
};

// 현재 도메인·주 패스·셰이딩 모델·블렌드 모드에서 엔진이 소비하는 내장 파라미터 스키마 목록을 반환한다.
ENGINE_API std::vector<BuiltInMaterialParameterSpec> GetBuiltInMaterialParameterSpecs(
	EMaterialDomain domain, ERenderPassType primaryPass, EShadingModel shadingModel, EBlendMode blendMode);

// 이름으로 내장 파라미터 스키마를 조회한다(대소문자 무시, Color/Emission 등 별칭 포함).
ENGINE_API const BuiltInMaterialParameterSpec* FindBuiltInMaterialParameterSpec(std::string_view name);

// 스키마 기본값과 메타데이터(min/max/isColor)로 MaterialParameter 인스턴스를 생성한다.
ENGINE_API MaterialParameter MakeMaterialParameterFromSpec(const BuiltInMaterialParameterSpec& spec);

// HLSL 16바이트 패킹 규칙에 맞춘 동적 상수 버퍼 파라미터 엔트리
STRUCT()
struct MaterialParameterEntry
{
	REFLECT_BODY()

	PROPERTY()
	string Name;
	PROPERTY()
	EMaterialParameterType Type = EMaterialParameterType::Float;
	PROPERTY()
	uint32 Offset = 0;
	PROPERTY()
	uint32 Size = 0;
};

struct ReflectedMaterialTextureSlot
{
	uint32 slot = 0;
	string name = {};
};

struct ReflectedMaterialSchema
{
	std::vector<MaterialParameterEntry> customParameters;
	std::vector<ReflectedMaterialTextureSlot> textureSlots;
};

// 머티리얼의 주 패스 셰이더(SPIR-V 리플렉션)에서 커스텀 cbuffer(b0, space3) 파라미터와 텍스처 슬롯(t*, space1)을 추출한다.
ENGINE_API ReflectedMaterialSchema ReflectMaterialShaders(const class MaterialInterface& material);

// 셰이더 그래프에서 수집된 텍스처 슬롯/파라미터 디스크립터
STRUCT()
struct ENGINE_API MaterialTextureDescriptor
{
	REFLECT_BODY()

	PROPERTY()
	uint32 Slot = 0;

	PROPERTY()
	string Name;

	PROPERTY()
	uint64 NodeId = 0;

	string DefaultTextureUri;

	bool operator==(const MaterialTextureDescriptor& other) const = default;
};

// 셰이더 그래프의 Shader.Sampler 노드가 정한 고정 샘플러. 재질 샘플러 표(s0-s7, space1)의 Register 칸에 묶는다.
STRUCT()
struct ENGINE_API MaterialSamplerDescriptor
{
	REFLECT_BODY()

	PROPERTY()
	uint32 Register = 0;

	PROPERTY()
	SamplerDesc Desc;

	PROPERTY()
	uint64 NodeId = 0;

	bool operator==(const MaterialSamplerDescriptor& other) const = default;
};

// 셰이더 그래프에서 산출되는 동적 상수 버퍼 레이아웃 (앞 48바이트는 표준 MaterialConstants 유지)
STRUCT()
struct ENGINE_API MaterialBufferLayout
{
	REFLECT_BODY()

	static constexpr uint32 MaxBufferSize = 64u * 1024u;

	PROPERTY()
	std::vector<MaterialParameterEntry> Entries;
	PROPERTY()
	uint32 TotalBufferSize = sizeof(MaterialConstants);

	const MaterialParameterEntry* Find(const string& name) const;
	bool HasCustomParameters() const { return !Entries.empty(); }
	void Clear()
	{
		Entries.clear();
		TotalBufferSize = sizeof(MaterialConstants);
	}
};


struct MaterialDesc : public ResourceCreateDesc
{
	ResourceHandle<Shader> VertexShaderHandle;
	ResourceHandle<Shader> PixelShaderHandle;
	std::vector<MaterialPassShaderDesc> PassShaders = {};
	ERenderPassType PrimaryPassType = ERenderPassType::Geometry;
	EBlendMode BlendMode = EBlendMode::Opaque;
	ECullMode CullMode = ECullMode::Back;
	EFillMode FillMode = EFillMode::Solid;
	EFrontFace FrontFace = EFrontFace::Clockwise;
	EDepthMode DepthMode = EDepthMode::None;
	ECompareOp DepthCompareOp = ECompareOp::Less;
};

CLASS()
class ENGINE_API MaterialInterface : public Resource
{
	REFLECT_CLASS()
	DECLARE_RESOURCE(MaterialInterface)
#pragma region Constructor&Destructor
protected:
	using DESC = MaterialDesc;
	MaterialInterface() : Resource(EResourceType::Material) {}
	MaterialInterface(EResourceType type) : Resource(type) {}
public:
	virtual ~MaterialInterface() = default;
	virtual void Free() override;
	virtual EResult Reload(const std::filesystem::path& filePath = {}) override;
#pragma endregion

#pragma region Bind
public:
	virtual EResult Bind(uint32 slot) override;
#pragma endregion

#pragma region Parameter Interface
public:
	const std::unordered_map<string, MaterialParameter>& GetParameters() const { return m_Parameters; }
	bool HasParameter(const string& name) const { return m_Parameters.find(name) != m_Parameters.end(); }
	bool RemoveParameter(const string& name)
	{
		if (m_Parameters.erase(name) > 0)
		{
			MarkConstantBlobDirty();
			return true;
		}
		return false;
	}
	void ClearParameters()
	{
		if (!m_Parameters.empty())
		{
			m_Parameters.clear();
			MarkConstantBlobDirty();
		}
	}

	// 셰이더 레이아웃 순서대로 파라미터를 등록하는 자동 오프셋 누적 API (메타데이터 지원)
	void AddFloat(const string& name, f32 defaultValue = 0.0f, float min = 0.0f, float max = 1.0f, const string& localKey = "");
	void AddFloat2(const string& name, const vec2& defaultValue = vec2(0.0f), float min = 0.0f, float max = 1.0f, const string& localKey = "");
	void AddFloat3(const string& name, const vec3& defaultValue = vec3(0.0f), float min = 0.0f, float max = 1.0f, const string& localKey = "");
	void AddColor3(const string& name, const vec3& defaultColor = vec3(1.0f), const string& localKey = "");
	void AddFloat4(const string& name, const vec4& defaultValue = vec4(0.0f), float min = 0.0f, float max = 1.0f, const string& localKey = "");
	void AddColor4(const string& name, const vec4& defaultColor = vec4(1.0f), const string& localKey = "");
	void AddInt(const string& name, int32 defaultValue = 0, int32 min = 0, int32 max = 100, const string& localKey = "");
	void AddBool(const string& name, bool defaultValue = false, const string& localKey = "");

	// 파라미터 값 설정 (이미 등록된 파라미터면 기존 오프셋을 100% 보존하고 값만 갱신!)
	void SetFloat(const string& name, f32 value);
	void SetFloat2(const string& name, const vec2& value);
	void SetFloat3(const string& name, const vec3& value);
	void SetFloat4(const string& name, const vec4& value);
	void SetInt(const string& name, int32 value);
	void SetBool(const string& name, bool value);
	void SetMatrix(const string& name, const mat4& value);

public:
	virtual void BuildMaterialConstants(MaterialConstants& outConstants) const;
	virtual void BuildConstantBufferBlob(std::vector<uint8>& outBlob) const;
	virtual const std::vector<uint8>& GetOrBuildConstantBufferBlob(uint32 liveTextureFlagMask) const;

	uint64 GetConstantVersion() const { return m_ConstantVersion; }
	void MarkConstantBlobDirty() { ++m_ConstantVersion; }

	// Masked 재질이 이 값보다 알파가 작은 픽셀을 버린다. "AlphaCutoff" 파라미터로 저장하며 없으면 DEFAULT_ALPHA_CUTOFF.
	virtual f32 GetAlphaCutoff() const;
	void SetAlphaCutoff(f32 cutoff);

	void SetBufferLayout(const MaterialBufferLayout& layout) { m_BufferLayout = layout; MarkConstantBlobDirty(); }
	const MaterialBufferLayout& GetBufferLayout() const { return m_BufferLayout; }

	template<typename T>
	T GetParameter(const string& name, const T& defaultValue = T{}) const
	{
		auto it = m_Parameters.find(name);
		if (it != m_Parameters.end() && it->second.data.size() >= sizeof(T))
		{
			return *reinterpret_cast<const T*>(it->second.data.data());
		}
		return defaultValue;
	}

	// 파라미터 초기값 복원(Reset) API
	void ResetParameter(const string& name);
	void ResetAllParameters();

protected:
	friend class MaterialInstance;
	// texture가 없으면 슬롯을 비울 때 사용할 전체 비트 마스크를 반환한다.
	static uint32 TextureFeatureFlags(uint32 slot, const Texture* texture);
	// 셰이더 그래프 Shader.Sampler 노드의 고정 샘플러를 재질 샘플러 표 칸에 묶는다. 텍스처 바인딩 뒤에 불러 같은 칸을 덮는다.
	static EResult BindGraphSamplers(const std::vector<MaterialSamplerDescriptor>& samplers);
	void ApplyParameterConstants(MaterialConstants& outConstants) const;
	std::optional<f32> FindAlphaCutoffParameter() const;
	void ApplyCustomParametersToBlob(std::vector<uint8>& outBlob, const MaterialBufferLayout& layout) const;

private:
	struct ShaderGraphPathIdentity
	{
		string AssetPath;
		AssetId Id;
	};
	std::optional<ShaderGraphPathIdentity> m_ShaderGraphPathIdentity;

	// 다음 파라미터가 배치될 최적의 정렬 오프셋을 계산하는 내부 헬퍼
	uint32 CalculateNextOffset(size_t typeSize, size_t alignment) const;
#pragma endregion


#pragma region Texture Binding Interface
public:
	void SetTexture(const string& name, const ResourceHandle<Texture>& texture);
	void SetTextureBySlot(uint32 slot, const ResourceHandle<Texture>& texture);		
	void SetTextureBinding(const string& name, uint32 slot, const ResourceHandle<Texture>& texture);

	void SetSamplerDesc(const string& name, const SamplerDesc& desc);
	void SetSamplerDescBySlot(uint32 slot, const SamplerDesc& desc);

	Texture* GetTexture(const string& name) const;
	Texture* GetTextureBySlot(uint32 slot) const;
	ResourceHandle<Texture> GetTextureHandle(const string& name) const;
	ResourceHandle<Texture> GetTextureHandleBySlot(uint32 slot) const;

	const SamplerDesc* GetSamplerDesc(const string& name) const;
	const SamplerDesc* GetSamplerDescBySlot(uint32 slot) const;

	bool HasTextureBinding(const string& name) const;
	bool HasTextureBindingBySlot(uint32 slot) const;

	void RemoveTextureBinding(const string& name);
	void RemoveTextureBindingBySlot(uint32 slot);
	void ClearTextureBindings();

	void SyncTextureBindings(const std::vector<MaterialTextureDescriptor>& descriptors);
	const std::vector<MaterialTextureDescriptor>& GetTextureDescriptors() const { return m_TextureDescriptors; }
	void SetTextureDescriptors(const std::vector<MaterialTextureDescriptor>& descriptors) { m_TextureDescriptors = descriptors; }
	const std::vector<MaterialSamplerDescriptor>& GetSamplerDescriptors() const { return m_SamplerDescriptors; }
	void SetSamplerDescriptors(const std::vector<MaterialSamplerDescriptor>& descriptors) { m_SamplerDescriptors = descriptors; }

	const std::vector<MaterialTextureBinding>& GetTextureBindings() const { return m_TextureBindings; }
#pragma endregion


#pragma region Pipeline
public:
	virtual BlendState GetBlendState();
	virtual ERenderPassType GetPrimaryPassType() const { return m_PrimaryPassType; }
	virtual EMaterialDomain GetDomain() const { return m_Domain; }
	void SetDomain(EMaterialDomain domain) { m_Domain = domain; }
	virtual EShadingModel GetShadingModel() const { return m_ShadingModel; }
	virtual EBlendMode GetBlendMode() const { return m_BlendMode; }
	virtual ECullMode GetCullMode() const { return m_CullMode; }
	virtual EFrontFace GetFrontFace() const { return m_FrontFace; }
	virtual EFillMode GetFillMode() const { return m_FillMode; }
	virtual EDepthMode GetDepthMode() const { return m_DepthMode; }
	virtual ECompareOp GetDepthCompareOp() const { return m_DepthCompareOp; }
public:
	virtual void SetPrimaryPassType(ERenderPassType passType) { m_PrimaryPassType = passType; }
	void SetShadingModel(EShadingModel model) { m_ShadingModel = model; MarkConstantBlobDirty(); }
	virtual void SetBlendMode(EBlendMode mode) { m_BlendMode = mode; MarkConstantBlobDirty(); }
	virtual void SetCullMode(ECullMode mode) { m_CullMode = mode; }
	virtual void SetFrontFace(EFrontFace mode) { m_FrontFace = mode; }
	virtual void SetFillMode(EFillMode mode) { m_FillMode = mode; }
	virtual void SetDepthMode(EDepthMode mode) { m_DepthMode = mode; }
	virtual void SetDepthCompareOp(ECompareOp op) { m_DepthCompareOp = op; }
#pragma endregion

#pragma region Shader
public:
	virtual Shader* GetVertexShader(ERenderPassType passType = ERenderPassType::Geometry) const;
	virtual Shader* GetPixelShader(ERenderPassType passType = ERenderPassType::Geometry) const;
	ResourceHandle<Shader> GetVertexShaderHandle(ERenderPassType passType = ERenderPassType::Geometry) const { return m_VertexShaderHandle; };
	ResourceHandle<Shader> GetPixelShaderHandle(ERenderPassType passType = ERenderPassType::Geometry) const { return m_PixelShaderHandle; };
	virtual string GetShaderGraphPath() const { return m_ShaderGraphPath; }
	virtual void SetShaderGraphPath(const string& path)
	{
		if (path.empty())
			m_ShaderGraphPathIdentity.reset();
		m_ShaderGraphPath = path;
		MarkConstantBlobDirty();
	}
	bool HasShaderGraph() const { return !m_ShaderGraphPath.empty(); }
public:
	virtual void SetVertexShaderHandle(const ResourceHandle<Shader>& shader) { m_VertexShaderHandle = shader; }
	virtual void SetPixelShaderHandle(const ResourceHandle<Shader>& shader) { m_PixelShaderHandle = shader; }
	void SetPassShader(ERenderPassType passType, const ResourceHandle<Shader>& vs, const ResourceHandle<Shader>& ps = {});
	bool HasPassShader(ERenderPassType passType) const;
	void RemovePassShader(ERenderPassType passType);
	const std::vector<MaterialPassShader>& GetPassShaders() const { return m_PassShaders; }
#pragma endregion

#pragma region Save&Load
public:
	archive::ArchiveResult WriteArchive(archive::IArchive& ar) const override;
	archive::ArchiveResult ReadArchive(const archive::IArchive& ar) override;
protected:
	EResult OnPostLoad() override;
	void RebuildTextureBindingCache();
	int32 FindTextureBindingIndexByName(const string& name) const;
	int32 FindTextureBindingIndexBySlot(uint32 slot) const;
#pragma endregion

#pragma region Dependencies
public:
	bool CollectResourceDependencies(std::vector<Handle>& out) const override
	{
		const auto append = [&](const auto& handle)
			{
				if (handle.GetRawHandle().IsValid())
					out.push_back(handle.GetRawHandle());
			};

		append(m_VertexShaderHandle);
		append(m_PixelShaderHandle);

		for (const auto& binding : m_TextureBindings)
			append(binding.texture);

		for (const auto& pass : m_PassShaders)
		{
			append(pass.vertexShader);
			append(pass.pixelShader);
		}

		return true;
	}
#pragma endregion

	


#pragma region Variable
protected:
	PROPERTY(EDITABLE, CATEGORY("CATEGORY_PIPELINE"), DISPLAY_NAME("PROP_PRIMARY_PASS_TYPE"))
	ERenderPassType m_PrimaryPassType = { ERenderPassType::Geometry };
	// 셰이더 그래프가 만드는 표면 종류. 값이 없던 이전 머티리얼은 Surface다.
	PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_PIPELINE"), DISPLAY_NAME("PROP_MATERIAL_DOMAIN"))
	EMaterialDomain m_Domain = { EMaterialDomain::Surface };
	PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_PIPELINE"), DISPLAY_NAME("PROP_MATERIAL_SHADING_MODEL"))
	EShadingModel m_ShadingModel = EShadingModel::DefaultLit;
	PROPERTY(EDITABLE, CATEGORY("CATEGORY_PIPELINE"), DISPLAY_NAME("PROP_BLEND_MODE"))
	EBlendMode m_BlendMode = { EBlendMode::Opaque };
	PROPERTY(EDITABLE, CATEGORY("CATEGORY_PIPELINE"), DISPLAY_NAME("PROP_CULL_MODE"))
	ECullMode m_CullMode = { ECullMode::Back };
	PROPERTY(EDITABLE, CATEGORY("CATEGORY_PIPELINE"), DISPLAY_NAME("PROP_FRONT_FACE"))
	EFrontFace m_FrontFace = { EFrontFace::Clockwise };
	PROPERTY(EDITABLE, CATEGORY("CATEGORY_PIPELINE"), DISPLAY_NAME("PROP_FILL_MODE"))
	EFillMode m_FillMode = { EFillMode::Solid };
	PROPERTY(EDITABLE, CATEGORY("CATEGORY_PIPELINE"), DISPLAY_NAME("PROP_DEPTH_MODE"))
	EDepthMode m_DepthMode = { EDepthMode::None };
	PROPERTY(EDITABLE, CATEGORY("CATEGORY_PIPELINE"), DISPLAY_NAME("PROP_DEPTH_COMPARE_OP"))
	ECompareOp m_DepthCompareOp = { ECompareOp::Less };

	PROPERTY(EDITABLE, CATEGORY("CATEGORY_SHADER"), DISPLAY_NAME("PROP_VERTEX_SHADER_HANDLE"))
	ResourceHandle<Shader> m_VertexShaderHandle;

	PROPERTY(EDITABLE, CATEGORY("CATEGORY_SHADER"), DISPLAY_NAME("PROP_PIXEL_SHADER_HANDLE"))
	ResourceHandle<Shader> m_PixelShaderHandle;

	PROPERTY(EDITABLE, CATEGORY("CATEGORY_PARAMETER"), DISPLAY_NAME("PROP_PARAMETERS"))
	std::unordered_map<string, MaterialParameter> m_Parameters = {};

	PROPERTY(EDITABLE, CATEGORY("CATEGORY_TEXTURE"), DISPLAY_NAME("PROP_TEXTURE_BINDINGS"))
	std::vector<MaterialTextureBinding> m_TextureBindings = {};

	PROPERTY(EDITABLE, CATEGORY("CATEGORY_SHADER"), DISPLAY_NAME("PROP_PASS_SHADERS"))
	std::vector<MaterialPassShader> m_PassShaders = {};

	PROPERTY(EDITABLE, CATEGORY("CATEGORY_SHADER"), DISPLAY_NAME("PROP_SHADER_GRAPH_PATH"))
	string m_ShaderGraphPath = {};

private:
	std::unordered_map<string, uint32> m_TextureNameToIndex = {};
	std::unordered_map<uint32, uint32> m_TextureSlotToIndex = {};
	PROPERTY()
	MaterialBufferLayout m_BufferLayout = {};
	PROPERTY()
	std::vector<MaterialTextureDescriptor> m_TextureDescriptors = {};
	PROPERTY(ALLOW_MISSING)
	std::vector<MaterialSamplerDescriptor> m_SamplerDescriptors = {};

protected:
	// 비직렬화 상수 버퍼 캐시: 드로우콜마다 동적 할당 및 파라미터 문자열 재스캔을 방지한다.
	uint64 m_ConstantVersion = 1;
	mutable uint64 m_CachedConstantVersion = 0;
	mutable uint32 m_CachedTextureFlagMask = UINT32_MAX;
	mutable std::vector<uint8> m_CachedConstantBlob;
#pragma endregion
};
END
