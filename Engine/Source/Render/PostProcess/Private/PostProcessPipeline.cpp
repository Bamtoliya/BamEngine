#include "PostProcessPipeline.h"
#include "PostProcessMaterialEffect.h"
#include "ResourceManager.h"
#include "Material.h"
#include "RenderTargetManager.h"
#include "RenderPassManager.h"
#include "PostProcessTypes.h"
#include "BloomEffect.h"
#include "AutoExposureEffect.h"
#include "DepthOfFieldEffect.h"
#include "OutlineEffect.h"
#include "AtmosphereEffect.h"
#include "PostProcessOrder.h"
#include "PipelineManager.h"
#include "RenderDomainHooks.h"
#include "Renderer.h"
#include "RHI.h"
#include "SamplerManager.h"
#include <archive/JsonArchive.h>
#include <mutex>

// 슬롯 패스와 동적 화면 이펙트 패스가 UI 패스(200)보다 먼저 실행되어야 한다.
static_assert(PostProcessSlotPriority(PostProcessPipeline::MAX_PP_PASSES) < 200u);
static_assert(ScreenEffectPassPriority(PostProcessPipeline::MAX_PP_PASSES, PostProcessPipeline::MAX_SCREEN_EFFECT_PASSES) < 200u);

namespace
{
	// screenEffectPS.hlsl의 ScreenEffectParams (b0, space3)와 동일한 레이아웃
	struct ScreenEffectGpuParams
	{
		Engine::vec4 Color{ 1.0f };
		Engine::vec4 Timing{ 0.0f };  // x: Intensity, y: Time, z: NormalizedAge, w: Mode
		Engine::vec4 Radial{ 0.5f, 0.5f, 0.35f, 0.95f };
		Engine::vec4 Motion{ 0.0f, 0.0f, 42.0f, 14.0f };
		Engine::vec4 Extra{ 0.15f, 1.7777778f, 0.0f, 0.0f };
	};
	static_assert(sizeof(ScreenEffectGpuParams) == 80);

	void ApplyDynamicScreenEffectParameters(Engine::MaterialInterface& material, const Engine::ScreenEffectDrawItem& item)
	{
		const auto& params = material.GetParameters();
		if (params.contains("Intensity")) material.SetFloat("Intensity", item.intensity);
		if (params.contains("Time")) material.SetFloat("Time", item.time);
		if (params.contains("NormalizedAge")) material.SetFloat("NormalizedAge", item.normalizedAge);
		if (params.contains("CenterUV")) material.SetFloat2("CenterUV", item.centerUV);
		if (params.contains("Direction")) material.SetFloat2("Direction", item.direction);
		if (params.contains("EffectColor")) material.SetFloat4("EffectColor", item.color);
		if (params.contains("InnerRadius")) material.SetFloat("InnerRadius", item.innerRadius);
		if (params.contains("OuterRadius")) material.SetFloat("OuterRadius", item.outerRadius);
		if (params.contains("Density")) material.SetFloat("Density", item.density);
		if (params.contains("Speed")) material.SetFloat("Speed", item.speed);
		if (params.contains("BlurStrength")) material.SetFloat("BlurStrength", item.blurStrength);
	}
	constexpr const char* ToneMappingKey = "EFFECT_POST_PROCESS_TONE_MAPPING";
	constexpr std::wstring_view MaterialEffectPrefix = L"Material:";
	constexpr std::wstring_view ExternalEffectPrefix = L"External:";

	struct ExternalEffectFactoryEntry
	{
		wstring Key;
		PostProcessPipeline::ExternalEffectFactory Factory;
		PostProcessPipeline::ExternalEffectDeleter Deleter = nullptr;
		bool InsertBeforeToneMapping = true;
	};

	struct ExternalPostProcessRegistry
	{
		std::mutex Mutex;
		std::vector<ExternalEffectFactoryEntry> Factories;
		std::vector<PostProcessPipeline*> ActivePipelines;
	};

	ExternalPostProcessRegistry& GetExternalPostProcessRegistry()
	{
		static ExternalPostProcessRegistry registry;
		return registry;
	}

	void DestroyExternalEffectInstance(IPostProcessEffect* effect, PostProcessPipeline::ExternalEffectDeleter deleter)
	{
		if (!effect)
			return;
		if (deleter)
			deleter(effect);
		else
			delete effect;
	}

	// 프리셋에 남긴 경로로 후처리 머티리얼을 찾거나 읽는다.
	ResourceHandle<MaterialInterface> LoadPostProcessMaterial(const wstring& path)
	{
		auto& rm = ResourceManager::Get();
		auto handle = rm.GetResourceHandle<MaterialInterface>(path);
		if (!handle) handle = ResourceHandle<MaterialInterface>(rm.LoadFile(path));
		return handle;
	}
}

PostProcessPipeline::~PostProcessPipeline()
{
	Free();
}

void PostProcessPipeline::Initialize(const wstring& prefix)
{
	m_Prefix = prefix;
	ResourceManager& rm = ResourceManager::Get();

	auto* atmosphere = new AtmosphereEffect();
	atmosphere->Initialize(prefix);
	AddEffect(atmosphere);

	// 0. 자동 노출 등록. 블룸 임계값이 노출을 맞춘 값에 적용되도록 블룸보다 앞에 둔다.
	AutoExposureEffect* autoExposureEffect = new AutoExposureEffect();
	autoExposureEffect->Initialize(prefix);
	autoExposureEffect->SetEnabled(false);
	AddEffect(autoExposureEffect);

	// 1. 피사계 심도 등록. 노출을 맞춘 뒤 흐린다. 톤매핑 전 HDR 색으로 흐려야 밝은 점이 자연스럽게 번지고, 블룸이 흐린 결과를 다시 번지게 한다.
	DepthOfFieldEffect* depthOfFieldEffect = new DepthOfFieldEffect();
	depthOfFieldEffect->Initialize(prefix);
	depthOfFieldEffect->SetEnabled(false);
	AddEffect(depthOfFieldEffect);

	// 2. 블룸(Bloom) 등록 (톤매핑 직전에 배치)
	BloomEffect* bloomEffect = new BloomEffect();
	bloomEffect->Initialize(prefix);
	bloomEffect->SetEnabled(false);
	AddEffect(bloomEffect);

	// 2-1. 선형 HDR 색상 조정 등록 (톤매핑 이전 RGBA16F 구간에서 Rec.709 선형 휘도 및 0.18 중간 회색 기준 적용)
	auto colorMatHandle = rm.GetResourceHandle<Material>(L"Resources/Material/ColorAdjustmentsMaterial");
	if (!colorMatHandle)
	{
		MaterialDesc desc;
		desc.Key = L"Resources/Material/ColorAdjustmentsMaterial";
		desc.VertexShaderHandle = rm.GetResourceHandle<Shader>(L"FullscreenQuadVS");
		desc.PixelShaderHandle = rm.GetResourceHandle<Shader>(L"PostProcess_ColorAdjustmentsPS");
		desc.PrimaryPassType = ERenderPassType::PostProcess;
		desc.CullMode = ECullMode::None;
		desc.DepthMode = EDepthMode::None;

		Material* colorMat = Material::Create(&desc);
		if (colorMat)
		{
			colorMat->AddFloat("Saturation", 1.0f, 0.0f, 2.0f, "PROP_POST_PROCESS_COLOR_ADJUSTMENTS_SATURATION");
			colorMat->AddFloat("Contrast", 1.0f, 0.5f, 2.0f, "PROP_POST_PROCESS_COLOR_ADJUSTMENTS_CONTRAST");
			colorMat->AddFloat("Brightness", 0.0f, -1.0f, 1.0f, "PROP_POST_PROCESS_COLOR_ADJUSTMENTS_BRIGHTNESS");
			colorMatHandle = rm.AddResource<Material>(desc.Key, colorMat);
		}
	}

	if (colorMatHandle)
	{
		PostProcessMaterialEffect* colorEffect = new PostProcessMaterialEffect(L"Color Adjustments", colorMatHandle, "EFFECT_POST_PROCESS_COLOR_ADJUSTMENTS", true);
		colorEffect->Initialize(prefix);
		colorEffect->SetEnabled(false);
		AddEffect(colorEffect);
	}

	// 2-2. 선형 HDR 비네팅 등록 (톤매핑 이전 광량 감쇠 후 톤매핑 TPDF 디더링을 거쳐 암부 밴딩 방지)
	auto vignetteMatHandle = rm.GetResourceHandle<Material>(L"Resources/Material/VignetteMaterial");
	if (!vignetteMatHandle)
	{
		MaterialDesc desc;
		desc.Key = L"Resources/Material/VignetteMaterial";
		desc.VertexShaderHandle = rm.GetResourceHandle<Shader>(L"FullscreenQuadVS");
		desc.PixelShaderHandle = rm.GetResourceHandle<Shader>(L"PostProcess_VignettePS");
		desc.PrimaryPassType = ERenderPassType::PostProcess;
		desc.CullMode = ECullMode::None;
		desc.DepthMode = EDepthMode::None;

		Material* vignetteMat = Material::Create(&desc);
		if (vignetteMat)
		{
			vignetteMat->AddFloat("Intensity", 0.4f, 0.0f, 1.0f, "PROP_POST_PROCESS_VIGNETTE_INTENSITY");
			vignetteMat->AddFloat("Smoothness", 0.5f, 0.01f, 1.0f, "PROP_POST_PROCESS_VIGNETTE_SMOOTHNESS");
			vignetteMat->AddFloat("Roundness", 1.0f, 0.1f, 2.0f, "PROP_POST_PROCESS_VIGNETTE_ROUNDNESS");
			vignetteMatHandle = rm.AddResource<Material>(desc.Key, vignetteMat);
		}
	}

	if (vignetteMatHandle)
	{
		PostProcessMaterialEffect* vignetteEffect = new PostProcessMaterialEffect(L"Vignette", vignetteMatHandle, "EFFECT_POST_PROCESS_VIGNETTE", true);
		vignetteEffect->Initialize(prefix);
		vignetteEffect->SetEnabled(false);
		AddEffect(vignetteEffect);
	}

	// 3. 머티리얼 기반 톤매핑 등록
	auto toneMatHandle = rm.GetResourceHandle<Material>(L"Resources/Material/ToneMappingMaterial");
	if (!toneMatHandle)
	{
		MaterialDesc desc;
		desc.Key = L"Resources/Material/ToneMappingMaterial";
		desc.VertexShaderHandle = rm.GetResourceHandle<Shader>(L"FullscreenQuadVS");
		desc.PixelShaderHandle = rm.GetResourceHandle<Shader>(L"PostProcess_ToneMappingPS");
		desc.PrimaryPassType = ERenderPassType::PostProcess;
		desc.CullMode = ECullMode::None;
		desc.DepthMode = EDepthMode::None;

		Material* toneMat = Material::Create(&desc);
		if (toneMat)
		{
			toneMat->AddFloat("Exposure", 1.0f, 0.1f, 5.0f, "PROP_POST_PROCESS_TONE_MAPPING_EXPOSURE");
			toneMat->AddFloat("Gamma", 2.2f, 1.0f, 3.0f, "PROP_POST_PROCESS_TONE_MAPPING_GAMMA");
			// 셰이더의 Mode, Srgb, LutStrength, LutPreset과 같은 순서. Mode: 0 기존 ACES, 1 ACES Fitted, 2 PBR Neutral, 3 없음, 4 AgX Base, 5 AgX Punchy.
			toneMat->AddInt("Mode", 0, 0, 5, "PROP_POST_PROCESS_TONE_MAPPING_MODE");
			toneMat->AddInt("Srgb", 0, 0, 1, "PROP_POST_PROCESS_TONE_MAPPING_SRGB");
			toneMat->AddFloat("LutStrength", 0.0f, 0.0f, 1.0f, "PROP_POST_PROCESS_TONE_MAPPING_LUT_STRENGTH");
			toneMat->AddInt("LutPreset", 0, 0, 4, "PROP_POST_PROCESS_TONE_MAPPING_LUT_PRESET");
			// 물리 카메라 노출 병행 옵션(P2-2): ExposureMode 0 = 기존 선형 Exposure 배수, 1 = EV100(1 / (1.2 * 2^EV100))
			toneMat->AddFloat("ExposureEV100", 0.0f, -10.0f, 16.0f, "PROP_POST_PROCESS_TONE_MAPPING_EXPOSURE_EV100");
			toneMat->AddInt("ExposureMode", 0, 0, 1, "PROP_POST_PROCESS_TONE_MAPPING_EXPOSURE_MODE");
			toneMatHandle = rm.AddResource<Material>(desc.Key, toneMat);
		}
	}

	if (toneMatHandle)
	{
		PostProcessMaterialEffect* toneEffect = new PostProcessMaterialEffect(L"Tone Mapping (ACES)", toneMatHandle, ToneMappingKey);
		toneEffect->Initialize(prefix);
		toneEffect->SetEnabled(true);
		AddEffect(toneEffect);
	}

	const auto fxaaShader = rm.GetResourceHandle<Shader>(L"PostProcess_FXAAPS");
	if (fxaaShader)
	{
		MaterialDesc desc;
		desc.Key = L"Resources/Material/FXAAMaterial";
		desc.VertexShaderHandle = rm.GetResourceHandle<Shader>(L"FullscreenQuadVS");
		desc.PixelShaderHandle = fxaaShader;
		desc.PrimaryPassType = ERenderPassType::PostProcess;
		desc.CullMode = ECullMode::None;
		desc.DepthMode = EDepthMode::None;

		auto material = rm.GetResourceHandle<Material>(desc.Key);
		if (!material)
		{
			if (auto* created = Material::Create(&desc))
				material = rm.AddResource<Material>(desc.Key, created);
		}
		if (material)
		{
			m_FXAAEffect = std::make_unique<PostProcessMaterialEffect>(L"FXAA", material);
			m_FXAAEffect->Initialize(prefix);
		}
	}

	// 4. 화면 공간 깊이·노멀 아웃라인 등록 (톤매핑 이후, 스타일 후처리 이전)
	OutlineEffect* outlineEffect = new OutlineEffect();
	outlineEffect->Initialize(prefix);
	outlineEffect->SetEnabled(false);
	AddEffect(outlineEffect);

	// 5. 머티리얼 기반 색수차(Chromatic Aberration) 등록
	auto chromaticMatHandle = rm.GetResourceHandle<Material>(L"Resources/Material/ChromaticAberrationMaterial");
	if (!chromaticMatHandle)
	{
		MaterialDesc desc;
		desc.Key = L"Resources/Material/ChromaticAberrationMaterial";
		desc.VertexShaderHandle = rm.GetResourceHandle<Shader>(L"FullscreenQuadVS");
		desc.PixelShaderHandle = rm.GetResourceHandle<Shader>(L"PostProcess_ChromaticAberrationPS");
		desc.PrimaryPassType = ERenderPassType::PostProcess;
		desc.CullMode = ECullMode::None;
		desc.DepthMode = EDepthMode::None;

		Material* chromaticMat = Material::Create(&desc);
		if (chromaticMat)
		{
			chromaticMat->AddFloat("Intensity", 0.005f, 0.0f, 0.05f, "PROP_POST_PROCESS_CHROMATIC_ABERRATION_INTENSITY");
			chromaticMat->AddFloat("Falloff", 1.5f, 0.5f, 3.0f, "PROP_POST_PROCESS_CHROMATIC_ABERRATION_FALLOFF");
			chromaticMatHandle = rm.AddResource<Material>(desc.Key, chromaticMat);
		}
	}

	if (chromaticMatHandle)
	{
		PostProcessMaterialEffect* chromaticEffect = new PostProcessMaterialEffect(L"Chromatic Aberration", chromaticMatHandle, "EFFECT_POST_PROCESS_CHROMATIC_ABERRATION");
		chromaticEffect->Initialize(prefix);
		chromaticEffect->SetEnabled(false);
		AddEffect(chromaticEffect);
	}

	// 6. 머티리얼 기반 필름 그레인(Film Grain) 등록
	auto grainMatHandle = rm.GetResourceHandle<Material>(L"Resources/Material/FilmGrainMaterial");
	if (!grainMatHandle)
	{
		MaterialDesc desc;
		desc.Key = L"Resources/Material/FilmGrainMaterial";
		desc.VertexShaderHandle = rm.GetResourceHandle<Shader>(L"FullscreenQuadVS");
		desc.PixelShaderHandle = rm.GetResourceHandle<Shader>(L"PostProcess_FilmGrainPS");
		desc.PrimaryPassType = ERenderPassType::PostProcess;
		desc.CullMode = ECullMode::None;
		desc.DepthMode = EDepthMode::None;

		Material* grainMat = Material::Create(&desc);
		if (grainMat)
		{
			grainMat->AddFloat("Intensity", 0.05f, 0.0f, 0.5f, "PROP_POST_PROCESS_FILM_GRAIN_INTENSITY");
			grainMat->AddFloat("LuminanceBias", 0.5f, 0.0f, 1.0f, "PROP_POST_PROCESS_FILM_GRAIN_LUMINANCE_BIAS");
			grainMat->AddFloat("Scale", 1.0f, 0.1f, 5.0f, "PROP_POST_PROCESS_FILM_GRAIN_SCALE");
			grainMatHandle = rm.AddResource<Material>(desc.Key, grainMat);
		}
	}

	if (grainMatHandle)
	{
		PostProcessMaterialEffect* grainEffect = new PostProcessMaterialEffect(L"Film Grain", grainMatHandle, "EFFECT_POST_PROCESS_FILM_GRAIN");
		grainEffect->Initialize(prefix);
		grainEffect->SetEnabled(false);
		AddEffect(grainEffect);
	}

	// 7. 머티리얼 기반 렌즈 왜곡(Lens Distortion) 등록
	auto lensMatHandle = rm.GetResourceHandle<Material>(L"Resources/Material/LensDistortionMaterial");
	if (!lensMatHandle)
	{
		MaterialDesc desc;
		desc.Key = L"Resources/Material/LensDistortionMaterial";
		desc.VertexShaderHandle = rm.GetResourceHandle<Shader>(L"FullscreenQuadVS");
		desc.PixelShaderHandle = rm.GetResourceHandle<Shader>(L"PostProcess_LensDistortionPS");
		desc.PrimaryPassType = ERenderPassType::PostProcess;
		desc.CullMode = ECullMode::None;
		desc.DepthMode = EDepthMode::None;

		Material* lensMat = Material::Create(&desc);
		if (lensMat)
		{
			lensMat->AddFloat("Distortion", 0.0f, -1.0f, 1.0f, "PROP_POST_PROCESS_LENS_DISTORTION_INTENSITY");
			lensMat->AddFloat("CubicDistortion", 0.0f, -1.0f, 1.0f, "PROP_POST_PROCESS_LENS_DISTORTION_CUBIC");
			lensMat->AddFloat("Scale", 1.0f, 0.5f, 2.0f, "PROP_POST_PROCESS_LENS_DISTORTION_SCALE");
			lensMatHandle = rm.AddResource<Material>(desc.Key, lensMat);
		}
	}

	if (lensMatHandle)
	{
		PostProcessMaterialEffect* lensEffect = new PostProcessMaterialEffect(L"Lens Distortion", lensMatHandle, "EFFECT_POST_PROCESS_LENS_DISTORTION");
		lensEffect->Initialize(prefix);
		lensEffect->SetEnabled(false);
		AddEffect(lensEffect);
	}

	// 8. 머티리얼 기반 선명화(Sharpen) 등록
	auto sharpenMatHandle = rm.GetResourceHandle<Material>(L"Resources/Material/SharpenMaterial");
	if (!sharpenMatHandle)
	{
		MaterialDesc desc;
		desc.Key = L"Resources/Material/SharpenMaterial";
		desc.VertexShaderHandle = rm.GetResourceHandle<Shader>(L"FullscreenQuadVS");
		desc.PixelShaderHandle = rm.GetResourceHandle<Shader>(L"PostProcess_SharpenPS");
		desc.PrimaryPassType = ERenderPassType::PostProcess;
		desc.CullMode = ECullMode::None;
		desc.DepthMode = EDepthMode::None;

		Material* sharpenMat = Material::Create(&desc);
		if (sharpenMat)
		{
			sharpenMat->AddFloat("Sharpness", 0.5f, 0.0f, 2.0f, "PROP_POST_PROCESS_SHARPEN_SHARPNESS");
			sharpenMatHandle = rm.AddResource<Material>(desc.Key, sharpenMat);
		}
	}

	if (sharpenMatHandle)
	{
		PostProcessMaterialEffect* sharpenEffect = new PostProcessMaterialEffect(L"Sharpen", sharpenMatHandle, "EFFECT_POST_PROCESS_SHARPEN");
		sharpenEffect->Initialize(prefix);
		sharpenEffect->SetEnabled(false);
		AddEffect(sharpenEffect);
	}

	// 외부 플러그인/게임 모듈이 사전 등록한 커스텀 후처리 효과를 부착하고 이 파이프라인을 활성 목록에 등록
	std::vector<ExternalEffectFactoryEntry> factoriesSnapshot;
	{
		auto& reg = GetExternalPostProcessRegistry();
		std::lock_guard<std::mutex> lock(reg.Mutex);
		if (std::find(reg.ActivePipelines.begin(), reg.ActivePipelines.end(), this) == reg.ActivePipelines.end())
			reg.ActivePipelines.push_back(this);
		factoriesSnapshot = reg.Factories;
	}
	for (const auto& entry : factoriesSnapshot)
		AttachExternalEffect(entry.Key, entry.Factory, entry.Deleter, entry.InsertBeforeToneMapping);
}

void PostProcessPipeline::PrepareResources(uint32 width, uint32 height)
{
	if (width == 0 || height == 0) return;
	m_Width = width;
	m_Height = height;

	auto& rtMgr = RenderTargetManager::Get();
	m_PPRTNames[0] = m_Prefix + L"_PP_A";
	m_PPRTNames[1] = m_Prefix + L"_PP_B";

	// 핑퐁 렌더타깃 생성
	for (int i = 0; i < 2; ++i)
	{
		RenderTargetDesc desc = {
			{ width, height, 1, 1, 1, ETextureSampleCount::TextureSampleCount1, ETextureFormat::R8G8B8A8_UNORM,
			  ETextureDimension::Texture2D, ETextureUsage::RenderTarget | ETextureUsage::Sampler, nullptr, 0, false, vec4(0.f, 0.f, 0.f, 1.f) },
			m_PPRTNames[i]
		};
		rtMgr.CreateRenderTarget(&desc);
	}

	// 핑퐁 렌더패스 등록 (MAX_PP_PASSES = 16)
	auto& rpMgr = RenderPassManager::Get();
	m_PassIDs.clear();
	for (uint32 pi = 0; pi < MAX_PP_PASSES; ++pi)
	{
		RenderPassID rpID = rpMgr.RegisterRenderPass(
			m_Prefix + L"_PPPass_" + std::to_wstring(pi), { m_PPRTNames[pi % 2] }, L"",
			ERenderPassLoadOperation::RPLO_Load, ERenderPassStoreOperation::RPSO_Store,
			ERenderPassLoadOperation::RPLO_Load, ERenderPassStoreOperation::RPSO_Store,
			vec4(0.0f, 0.f, 0.f, -1.f), PostProcessSlotPriority(pi), ERenderSortType::None, ERenderPassType::PostProcess, EBlendMode::None);
		m_PassIDs.push_back(rpID);
	}
	if (m_FXAAEffect)
	{
		m_FXAAPassID = rpMgr.RegisterRenderPass(
			m_Prefix + L"_FXAAPass", { m_PPRTNames[0] }, L"",
			ERenderPassLoadOperation::RPLO_Load, ERenderPassStoreOperation::RPSO_Store,
			ERenderPassLoadOperation::RPLO_Load, ERenderPassStoreOperation::RPSO_Store,
			vec4(0.0f, 0.0f, 0.0f, -1.0f), PostProcessSlotPriority(MAX_PP_PASSES), ERenderSortType::None,
			ERenderPassType::PostProcess, EBlendMode::None);
	}

	// 동적 풀스크린 화면 이펙트(ScreenEffect) 전용 패스 등록 (FXAA 뒤, UI 200 앞)
	m_ScreenEffectPassIDs.clear();
	m_ScreenEffectPassIDs.reserve(MAX_SCREEN_EFFECT_PASSES);
	for (uint32 si = 0; si < MAX_SCREEN_EFFECT_PASSES; ++si)
	{
		const RenderPassID seID = rpMgr.RegisterRenderPass(
			m_Prefix + L"_ScreenFXPass_" + std::to_wstring(si), { m_PPRTNames[si % 2] }, L"",
			ERenderPassLoadOperation::RPLO_Load, ERenderPassStoreOperation::RPSO_Store,
			ERenderPassLoadOperation::RPLO_Load, ERenderPassStoreOperation::RPSO_Store,
			vec4(0.0f, 0.0f, 0.0f, -1.0f), ScreenEffectPassPriority(MAX_PP_PASSES, si), ERenderSortType::None,
			ERenderPassType::PostProcess, EBlendMode::None);
		m_ScreenEffectPassIDs.push_back(seID);
	}
}

EResult PostProcessPipeline::Resize(uint32 width, uint32 height)
{
	if (width == 0 || height == 0)
		return EResult::InvalidArgument;

	auto& rtMgr = RenderTargetManager::Get();
	bool succeeded = true;

	for (const auto& name : m_PPRTNames)
	{
		auto* target = rtMgr.GetRenderTarget(name);

		if (!target || target->Resize(width, height) != EResult::Success)
			succeeded = false;
	}

	uint32 activeHdrCount = 0u;
	for (const IPostProcessEffect* effect : m_Effects)
		if (effect && effect->ShouldSubmit() && effect->WritesHdr())
			++activeHdrCount;

	for (uint32 i = 0u; i < 2u; ++i)
	{
		wstring& name = m_HdrRTNames[i];
		if (name.empty())
			continue;
		// 비활성 HDR 후처리 타깃은 리사이즈 시 새 VRAM을 재할당하지 않고 회수한다(다음 활성 시 EnsureHdrTarget이 지연 생성).
		if (i >= activeHdrCount)
		{
			rtMgr.RemoveRenderTarget(name);
			name.clear();
			continue;
		}
		auto* target = rtMgr.GetRenderTarget(name);
		if (!target || target->Resize(width, height) != EResult::Success)
			succeeded = false;
	}

	// 크기가 바뀐 화면의 밝기는 이전 프레임과 다를 수 있다.
	ResetHistory();

	if (!succeeded)
		return EResult::Fail;

	m_Width = width;
	m_Height = height;
	return EResult::Success;
}

const wstring& PostProcessPipeline::EnsureHdrTarget(uint32 index)
{
	wstring& name = m_HdrRTNames[index % 2];
	if (!name.empty() || m_Width == 0 || m_Height == 0)
		return name;

	RenderTargetDesc desc = {
		{ m_Width, m_Height, 1, 1, 1, ETextureSampleCount::TextureSampleCount1, HdrFormat,
		  ETextureDimension::Texture2D, ETextureUsage::RenderTarget | ETextureUsage::Sampler, nullptr, 0, false, vec4(0.f, 0.f, 0.f, 1.f) },
		m_Prefix + (index % 2 == 0 ? L"_PP_HDR" : L"_PP_HDR_B")
	};
	if (RenderTargetManager::Get().CreateRenderTarget(&desc))
		name = desc.name;
	return name;
}

void PostProcessPipeline::ResetHistory()
{
	for (auto* effect : m_Effects)
	{
		if (effect)
			effect->ResetHistory();
	}
}

void PostProcessPipeline::SetHistoryScene(const void* scene)
{
	if (m_HistoryScene == scene)
		return;
	m_HistoryScene = scene;
	ResetHistory();
}

bool PostProcessPipeline::UsesTranslucentDepth() const
{
	for (const IPostProcessEffect* effect : m_Effects)
		if (effect && effect->ShouldSubmit() && effect->UsesTranslucentDepth())
			return true;
	return false;
}

wstring PostProcessPipeline::Execute(f32 dt, const wstring& inputRT, bool useFXAA)
{
	// 장면 입력은 이번 Execute에만 쓴다. 넘기지 않은 프레임에 오래된 G-Buffer 이름을 읽지 않게 한다.
	const bool hadRawSceneInputs = m_HasSceneInputs;
	const bool hasSceneInputs = m_HasSceneInputs && m_SceneInputs.IsValid();
	m_HasSceneInputs = false;

	const auto& vfxHooks = RenderDomainHooks::GetVFXHooks();
	const Scene* sourceScene = hadRawSceneInputs ? m_SceneInputs.SourceScene : nullptr;
	const bool hasActiveScreenEffects = sourceScene && vfxHooks.HasActiveScreenEffects && vfxHooks.CollectScreenEffects
		&& vfxHooks.HasActiveScreenEffects(*sourceScene);

	// 활성화된 정적 후처리와 동적 화면 이펙트가 모두 없으면 입력 RT를 그대로 바이패스 (Zero-Cost)
	// shortcut: 꺼져 있어도 제출하는 효과(물속 매질)는 여기서 세지 않는다. 톤매핑까지 모두 끈 체인은 물속 매질도 건너뛴다.
	bool hasAnyActiveEffect = false;
	for (auto* effect : m_Effects)
	{
		if (effect && effect->IsEnabled())
		{
			hasAnyActiveEffect = true;
			break;
		}
	}

	if (!hasAnyActiveEffect && !hasActiveScreenEffects)
		return inputRT;

	auto& passes = RenderPassManager::Get();
	const PostProcessSceneInputs* sceneInputs = hasSceneInputs ? &m_SceneInputs : nullptr;
	std::vector<RenderPassID> prePasses;
	bool priorityChanged = false;
	bool toneMapped = false;
	wstring currentRT = inputRT;
	uint32 slot = 0;

	bool hdrUsedThisFrame[2] = { false, false };
	for (auto* effect : m_Effects)
	{
		if (!effect || !effect->ShouldSubmit() || slot >= m_PassIDs.size())
			continue;

		wstring writeRT = m_PPRTNames[slot % 2];
		if (effect->WritesHdr())
		{
			// 한 효과가 읽고 쓰는 타깃이 같을 수 없으므로 앞 효과가 쓴 HDR 타깃이 아닌 쪽에 쓴다.
			const uint32 hdrIndex = (currentRT == m_HdrRTNames[0]) ? 1u : 0u;
			writeRT = EnsureHdrTarget(hdrIndex);
			if (writeRT.empty() || writeRT == currentRT)
				continue;
			hdrUsedThisFrame[hdrIndex] = true;
		}

		// 보조 패스는 앞 슬롯 패스 뒤, 이 슬롯 패스 앞에서 실행되어야 앞 효과의 결과를 읽는다.
		prePasses.clear();
		effect->GetPrePasses(prePasses);
		for (const RenderPassID id : prePasses)
		{
			auto* prePass = passes.GetRenderPassByID(id);
			if (prePass && prePass->GetPriority() != PostProcessPrePassPriority(slot))
			{
				prePass->SetPriority(PostProcessPrePassPriority(slot));
				priorityChanged = true;
			}
		}

		if (auto* pass = passes.GetRenderPassByID(m_PassIDs[slot]))
			pass->SetColorAttachments({ writeRT });
		// 제출하지 못한 효과는 출력이 비어 있으므로 건너뛰고 앞 결과를 그대로 넘긴다.
		effect->SetSceneInputs(sceneInputs);
		const EResult result = effect->SubmitPass(dt, m_PassIDs[slot], currentRT);
		effect->SetSceneInputs(nullptr);
		if (!IsSuccess(result))
			continue;

		currentRT = writeRT;
		if (effect->WritesHdr())
			toneMapped = false;
		else if (effect->GetDisplayNameKey() == ToneMappingKey)
			toneMapped = true;
		++slot;
	}

	// 60프레임 연속 미사용된 HDR 중간 핑퐁 타깃은 자동 회수해 유휴 VRAM 점유를 줄인다(다음 활성 시 지연 생성).
	constexpr uint32 HdrIdleReleaseThreshold = 60u;
	auto& rtMgr = RenderTargetManager::Get();
	for (uint32 i = 0u; i < 2u; ++i)
	{
		if (hdrUsedThisFrame[i] || m_HdrRTNames[i].empty())
		{
			m_HdrUnusedFrames[i] = 0u;
		}
		else if (++m_HdrUnusedFrames[i] >= HdrIdleReleaseThreshold)
		{
			rtMgr.RemoveRenderTarget(m_HdrRTNames[i]);
			m_HdrRTNames[i].clear();
			m_HdrUnusedFrames[i] = 0u;
		}
	}

	// 장면 프리셋의 효과 순서와 무관하게 UI 합성 전에 톤매핑된 결과만 필터링한다.
	if (useFXAA && toneMapped && m_FXAAEffect)
	{
		if (auto* pass = passes.GetRenderPassByID(m_FXAAPassID); pass && pass->IsEnabled())
		{
			const auto& writeRT = m_PPRTNames[currentRT == m_PPRTNames[0] ? 1 : 0];
			if (!writeRT.empty())
			{
				pass->SetColorAttachments({ writeRT });
				if (IsSuccess(m_FXAAEffect->SubmitPass(dt, m_FXAAPassID, currentRT)))
					currentRT = writeRT;
			}
		}
	}

	// 동적 화면 이펙트(Screen-Space VFX: 바람 속도선, 방사형 블러, 피격 비네트, 커스텀 머티리얼)
	if (hasActiveScreenEffects && !m_ScreenEffectPassIDs.empty())
	{
		std::vector<ScreenEffectDrawItem> screenEffects;
		vfxHooks.CollectScreenEffects(*sourceScene, m_SceneInputs.Camera.cameraPosition, screenEffects);
		const uint32 maxCount = std::min<uint32>(static_cast<uint32>(screenEffects.size()), static_cast<uint32>(m_ScreenEffectPassIDs.size()));
		for (uint32 i = 0; i < maxCount; ++i)
		{
			const RenderPassID sePassID = m_ScreenEffectPassIDs[i];
			auto* pass = passes.GetRenderPassByID(sePassID);
			if (!pass || !pass->IsEnabled()) continue;

			const auto& writeRT = m_PPRTNames[currentRT == m_PPRTNames[0] ? 1 : 0];
			if (writeRT.empty()) continue;
			pass->SetColorAttachments({ writeRT });
			if (IsSuccess(SubmitScreenEffectItem(screenEffects[i], sePassID, currentRT, hadRawSceneInputs ? &m_SceneInputs : nullptr, hasSceneInputs)))
				currentRT = writeRT;
		}
	}

	// 정렬은 등록 때만 하므로 우선순위를 바꾼 프레임에만 다시 정렬한다.
	if (priorityChanged)
		passes.SortRenderPasses();

	return currentRT;
}

EResult PostProcessPipeline::SubmitScreenEffectItem(const ScreenEffectDrawItem& item, RenderPassID passID,
	const wstring& sourceRT, const PostProcessSceneInputs* sceneInputs, bool hasGBufferInputs)
{
	auto& rm = ResourceManager::Get();

	if (item.mode == EScreenEffectBuiltinMode::CustomMaterial)
	{
		MaterialInterface* material = item.customMaterial;
		if (!material || material->GetDomain() != EMaterialDomain::PostProcess)
			return EResult::Fail;

		Shader* vs = material->GetVertexShader(ERenderPassType::PostProcess);
		if (!vs) vs = rm.GetResourceHandle<Shader>(L"FullscreenQuadVS").Get();
		Shader* ps = material->GetPixelShader(ERenderPassType::PostProcess);
		if (!vs || !ps || !vs->GetRHIShader() || !ps->GetRHIShader())
			return EResult::Fail;

		RHIPipelineDesc pd{};
		pd.pipelineType = EPipelineType::Graphics;
		pd.vertexShader = vs->GetRHIShader();
		pd.pixelShader = ps->GetRHIShader();
		pd.colorAttachmentCount = 1;
		pd.colorAttachmentFormats[0] = ETextureFormat::R8G8B8A8_UNORM;
		pd.depthStencilAttachmentFormat = ETextureFormat::UNKNOWN;
		pd.depthStencilState.depthTestEnable = false;
		pd.depthStencilState.depthWriteEnable = false;
		pd.topology = ETopology::TriangleList;
		pd.cullMode = material->GetCullMode();
		pd.blendState = material->GetBlendState();

		RHIPipeline* pipeline = PipelineManager::Get().GetOrCreatePipeline(pd);
		if (!pipeline) return EResult::Fail;

		ApplyDynamicScreenEffectParameters(*material, item);

		const CameraBuffer camera = sceneInputs ? sceneInputs->Camera : CameraBuffer{};
		const wstring positionRT = (hasGBufferInputs && sceneInputs) ? sceneInputs->PositionRT : wstring{};
		const wstring normalRT = (hasGBufferInputs && sceneInputs) ? sceneInputs->NormalRT : wstring{};

		Renderer::Get().SubmitCustomCommand([pipeline, material, capturedRead = sourceRT, hasGBufferInputs, camera, positionRT, normalRT](f32, RenderPass*) -> EResult
		{
			auto& targets = RenderTargetManager::Get();
			auto* src = targets.GetRenderTarget(capturedRead);
			auto* rhi = Renderer::Get().GetRHI();
			if (!src || !src->GetTexture() || !rhi) return EResult::Fail;

			SamplerDesc clampDesc{};
			clampDesc.AddressU = clampDesc.AddressV = clampDesc.AddressW = ESamplerAddressMode::Clamp;
			auto* sampler = SamplerManager::Get().GetOrCreateSampler(clampDesc);
			const auto* position = hasGBufferInputs && !positionRT.empty() ? targets.GetRenderTarget(positionRT) : nullptr;
			const auto* normal = hasGBufferInputs && !normalRT.empty() ? targets.GetRenderTarget(normalRT) : nullptr;
			const auto bindScene = [&](const RenderTarget* target, uint32 slot)
			{
				return target && target->GetTexture() ? rhi->BindTextureSampler(target->GetTexture(), sampler, slot) : rhi->BindTexture(nullptr, slot);
			};

			if (IsFailure(rhi->BindPipeline(pipeline)) || IsFailure(rhi->BindConstantBuffer(&camera, sizeof(CameraBuffer), 0)) ||
				IsFailure(rhi->BindTextureSampler(src->GetTexture(), sampler, MAX_MATERIAL_TEXTURE_SLOTS)) ||
				IsFailure(bindScene(position, MAX_MATERIAL_TEXTURE_SLOTS + 1)) || IsFailure(bindScene(normal, MAX_MATERIAL_TEXTURE_SLOTS + 2)) ||
				IsFailure(material->Bind(2)))
				return EResult::Fail;
			return rhi->Draw(3);
		}, passID);
		return EResult::Success;
	}

	if (!m_BuiltinScreenEffectPipeline)
	{
		Shader* vs = rm.GetResourceHandle<Shader>(L"FullscreenQuadVS").Get();
		Shader* ps = rm.GetResourceHandle<Shader>(L"PostProcess_ScreenEffectPS").Get();
		if (!vs || !ps || !vs->GetRHIShader() || !ps->GetRHIShader())
			return EResult::Fail;

		RHIPipelineDesc pd{};
		pd.pipelineType = EPipelineType::Graphics;
		pd.vertexShader = vs->GetRHIShader();
		pd.pixelShader = ps->GetRHIShader();
		pd.colorAttachmentCount = 1;
		pd.colorAttachmentFormats[0] = ETextureFormat::R8G8B8A8_UNORM;
		pd.depthStencilAttachmentFormat = ETextureFormat::UNKNOWN;
		pd.depthStencilState.depthTestEnable = false;
		pd.depthStencilState.depthWriteEnable = false;
		pd.topology = ETopology::TriangleList;
		pd.cullMode = ECullMode::None;
		pd.blendState = EBlendMode::None;
		m_BuiltinScreenEffectPipeline = PipelineManager::Get().GetOrCreatePipeline(pd);
	}
	if (!m_BuiltinScreenEffectPipeline)
		return EResult::Fail;

	ScreenEffectGpuParams gpuParams{};
	gpuParams.Color = item.color;
	gpuParams.Timing = vec4(item.intensity, item.time, item.normalizedAge, static_cast<f32>(static_cast<uint32>(item.mode)));
	gpuParams.Radial = vec4(item.centerUV.x, item.centerUV.y, item.innerRadius, item.outerRadius);
	gpuParams.Motion = vec4(item.direction.x, item.direction.y, item.density, item.speed);
	const f32 aspect = (m_Width > 0 && m_Height > 0) ? (static_cast<f32>(m_Width) / static_cast<f32>(m_Height)) : (16.0f / 9.0f);
	gpuParams.Extra = vec4(item.blurStrength, aspect, 0.0f, 0.0f);

	Renderer::Get().SubmitCustomCommand([pipeline = m_BuiltinScreenEffectPipeline, capturedRead = sourceRT, gpuParams](f32, RenderPass*) -> EResult
	{
		auto* src = RenderTargetManager::Get().GetRenderTarget(capturedRead);
		auto* rhi = Renderer::Get().GetRHI();
		if (!src || !src->GetTexture() || !rhi) return EResult::Fail;

		SamplerDesc clampDesc{};
		clampDesc.AddressU = clampDesc.AddressV = clampDesc.AddressW = ESamplerAddressMode::Clamp;
		auto* sampler = SamplerManager::Get().GetOrCreateSampler(clampDesc);
		if (!sampler) return EResult::Fail;

		if (IsFailure(rhi->BindTextureSampler(src->GetTexture(), sampler, MAX_MATERIAL_TEXTURE_SLOTS)))
			return EResult::Fail;
		(void)rhi->BindTexture(nullptr, 0);
		if (IsFailure(rhi->BindConstantBuffer(&gpuParams, sizeof(ScreenEffectGpuParams), 2)))
			return EResult::Fail;
		if (IsFailure(rhi->BindPipeline(pipeline)))
			return EResult::Fail;
		return rhi->Draw(3);
	}, passID);

	return EResult::Success;
}

void PostProcessPipeline::Free()
{
	if (RenderPassManager::IsCreated())
	{
		auto& passes = RenderPassManager::Get();
		for (const auto pass : m_PassIDs)
			passes.RemoveRenderPass(pass);
		if (m_FXAAPassID != INVALID_PASS_ID)
			passes.RemoveRenderPass(m_FXAAPassID);
		for (const auto pass : m_ScreenEffectPassIDs)
			passes.RemoveRenderPass(pass);
	}
	{
		auto& reg = GetExternalPostProcessRegistry();
		std::lock_guard<std::mutex> lock(reg.Mutex);
		auto& active = reg.ActivePipelines;
		active.erase(std::remove(active.begin(), active.end(), this), active.end());
	}
	m_PassIDs.clear();
	m_FXAAPassID = INVALID_PASS_ID;
	m_FXAAEffect.reset();
	m_ScreenEffectPassIDs.clear();
	m_BuiltinScreenEffectPipeline = nullptr;

	for (auto* effect : m_Effects)
		DestroyEffect(effect);
	m_Effects.clear();
	m_ExternalEffects.clear();
	for (auto& name : m_PPRTNames)
	{
		if (!name.empty() && RenderTargetManager::IsCreated())
			RenderTargetManager::Get().RemoveRenderTarget(name);
		name.clear();
	}
	for (auto& name : m_HdrRTNames)
	{
		if (!name.empty() && RenderTargetManager::IsCreated())
			RenderTargetManager::Get().RemoveRenderTarget(name);
		name.clear();
	}
	m_HistoryScene = nullptr;
	m_HasSceneInputs = false;
	m_Width = m_Height = 0;
}

void PostProcessPipeline::AddEffect(IPostProcessEffect* effect)
{
	if (effect)
		m_Effects.push_back(effect);
}

bool PostProcessPipeline::IsMaterialEffect(const IPostProcessEffect* effect)
{
	return effect && effect->GetName().starts_with(MaterialEffectPrefix);
}

bool PostProcessPipeline::IsExternalEffect(const IPostProcessEffect* effect)
{
	return effect && effect->GetName().starts_with(ExternalEffectPrefix);
}

void PostProcessPipeline::DestroyEffect(IPostProcessEffect* effect)
{
	if (!effect)
		return;
	effect->Free();
	ExternalEffectDeleter deleter = nullptr;
	for (auto it = m_ExternalEffects.begin(); it != m_ExternalEffects.end(); ++it)
	{
		if (it->Effect == effect)
		{
			deleter = it->Deleter;
			m_ExternalEffects.erase(it);
			break;
		}
	}
	DestroyExternalEffectInstance(effect, deleter);
}

bool PostProcessPipeline::RequiresBeforeToneMapping(const IPostProcessEffect* effect) const
{
	if (!effect)
		return false;
	if (effect->WritesHdr())
		return true;
	for (const auto& record : m_ExternalEffects)
	{
		if (record.Effect == effect)
			return record.InsertBeforeToneMapping;
	}
	return false;
}

bool PostProcessPipeline::IsValidToneMappingOrder(const std::vector<IPostProcessEffect*>& effects) const
{
	bool seenToneMapping = false;
	for (const IPostProcessEffect* effect : effects)
	{
		if (!effect)
			continue;
		if (effect->GetDisplayNameKey() == ToneMappingKey)
		{
			seenToneMapping = true;
			continue;
		}
		if (seenToneMapping && RequiresBeforeToneMapping(effect))
			return false;
	}
	return true;
}

void PostProcessPipeline::EnforceToneMappingOrder(std::vector<IPostProcessEffect*>& effects) const
{
	const auto toneMapping = std::find_if(effects.begin(), effects.end(),
		[](const IPostProcessEffect* effect) { return effect && effect->GetDisplayNameKey() == ToneMappingKey; });
	if (toneMapping != effects.end())
	{
		std::stable_partition(toneMapping, effects.end(), [this](const IPostProcessEffect* effect)
		{
			return RequiresBeforeToneMapping(effect);
		});
	}
}

void PostProcessPipeline::AttachExternalEffect(const wstring& key, const ExternalEffectFactory& factory,
	ExternalEffectDeleter deleter, bool insertBeforeToneMapping)
{
	if (!factory)
		return;
	const wstring fullName = wstring(ExternalEffectPrefix) + key;
	for (auto it = m_Effects.begin(); it != m_Effects.end(); )
	{
		if (*it && (*it)->GetName() == fullName)
		{
			IPostProcessEffect* existing = *it;
			it = m_Effects.erase(it);
			DestroyEffect(existing);
		}
		else
		{
			++it;
		}
	}

	IPostProcessEffect* created = factory(m_Prefix);
	if (!created)
		return;
	if (created->GetName() != fullName)
	{
		ENGINE_LOG_ERROR("External post-process effect name mismatch. Expected '{}', actual '{}'.",
			Engine::Unicode::WideToUtf8(fullName), Engine::Unicode::WideToUtf8(created->GetName()));
		DestroyExternalEffectInstance(created, deleter);
		return;
	}
	created->Initialize(m_Prefix);
	m_ExternalEffects.push_back({ created, deleter, insertBeforeToneMapping });

	if (insertBeforeToneMapping)
	{
		// AtmosphereEffect 바로 뒤(AutoExposure/Bloom/ToneMapping 앞 HDR 구간)에 배치하되 ToneMapping 뒤로는 밀리지 않게 보장
		const auto toneMapping = std::find_if(m_Effects.begin(), m_Effects.end(),
			[](const IPostProcessEffect* item) { return item && item->GetDisplayNameKey() == ToneMappingKey; });
		auto insertPos = m_Effects.empty() ? m_Effects.end() : (m_Effects.begin() + 1);
		if (toneMapping != m_Effects.end() && insertPos > toneMapping)
			insertPos = toneMapping;
		m_Effects.insert(insertPos, created);
	}
	else
	{
		m_Effects.push_back(created);
	}
	NotifySettingsChanged();
}

void PostProcessPipeline::DetachExternalEffect(const wstring& key)
{
	const wstring fullName = wstring(ExternalEffectPrefix) + key;
	bool removed = false;
	for (auto it = m_Effects.begin(); it != m_Effects.end(); )
	{
		if (*it && (*it)->GetName() == fullName)
		{
			IPostProcessEffect* existing = *it;
			it = m_Effects.erase(it);
			DestroyEffect(existing);
			removed = true;
		}
		else
		{
			++it;
		}
	}
	if (removed)
		NotifySettingsChanged();
}

void PostProcessPipeline::RegisterExternalEffectFactory(const wstring& key, ExternalEffectFactory factory,
	bool insertBeforeToneMapping, ExternalEffectDeleter deleter)
{
	if (key.empty() || !factory)
		return;
	if (Renderer::IsCreated())
		Renderer::Get().FlushRenderThread();

	ExternalEffectFactoryEntry entrySnapshot;
	std::vector<PostProcessPipeline*> pipelinesSnapshot;
	{
		auto& reg = GetExternalPostProcessRegistry();
		std::lock_guard<std::mutex> lock(reg.Mutex);
		ExternalEffectFactoryEntry* target = nullptr;
		for (auto& existing : reg.Factories)
		{
			if (existing.Key == key)
			{
				existing.Factory = std::move(factory);
				existing.Deleter = deleter;
				existing.InsertBeforeToneMapping = insertBeforeToneMapping;
				target = &existing;
				break;
			}
		}
		if (!target)
		{
			reg.Factories.push_back({ key, std::move(factory), deleter, insertBeforeToneMapping });
			target = &reg.Factories.back();
		}
		entrySnapshot = *target;
		pipelinesSnapshot = reg.ActivePipelines;
	}
	for (PostProcessPipeline* pipeline : pipelinesSnapshot)
	{
		if (pipeline)
			pipeline->AttachExternalEffect(entrySnapshot.Key, entrySnapshot.Factory, entrySnapshot.Deleter, entrySnapshot.InsertBeforeToneMapping);
	}
}

void PostProcessPipeline::UnregisterExternalEffectFactory(const wstring& key)
{
	if (key.empty())
		return;
	if (Renderer::IsCreated())
		Renderer::Get().FlushRenderThread();

	std::vector<PostProcessPipeline*> pipelinesSnapshot;
	{
		auto& reg = GetExternalPostProcessRegistry();
		std::lock_guard<std::mutex> lock(reg.Mutex);
		reg.Factories.erase(
			std::remove_if(reg.Factories.begin(), reg.Factories.end(),
				[&](const ExternalEffectFactoryEntry& e) { return e.Key == key; }),
			reg.Factories.end());
		pipelinesSnapshot = reg.ActivePipelines;
	}
	for (PostProcessPipeline* pipeline : pipelinesSnapshot)
	{
		if (pipeline)
			pipeline->DetachExternalEffect(key);
	}
}

IPostProcessEffect* PostProcessPipeline::AddMaterialEffect(const ResourceHandle<MaterialInterface>& material)
{
	if (!material || material->GetDomain() != EMaterialDomain::PostProcess || material->GetPath().empty())
		return nullptr;
	const wstring name = wstring(MaterialEffectPrefix) + material->GetPath();
	if (std::any_of(m_Effects.begin(), m_Effects.end(), [&](const IPostProcessEffect* effect) { return effect && effect->GetName() == name; }))
		return nullptr;

	auto* effect = new PostProcessMaterialEffect(name, material);
	effect->Initialize(m_Prefix);
	effect->SetEnabled(true);
	const auto toneMapping = std::find_if(m_Effects.begin(), m_Effects.end(),
		[](const IPostProcessEffect* item) { return item && item->GetDisplayNameKey() == ToneMappingKey; });
	m_Effects.insert(toneMapping, effect);
	NotifySettingsChanged();
	return effect;
}

bool PostProcessPipeline::RemoveEffect(IPostProcessEffect* effect)
{
	const auto it = std::find(m_Effects.begin(), m_Effects.end(), effect);
	if (it == m_Effects.end() || !IsMaterialEffect(effect))
		return false;
	m_Effects.erase(it);
	effect->Free();
	delete effect;
	NotifySettingsChanged();
	return true;
}

bool PostProcessPipeline::MoveEffect(size_t fromIndex, size_t toIndex)
{
	if (fromIndex >= m_Effects.size() || toIndex >= m_Effects.size() || fromIndex == toIndex)
		return false;
	if (IsExternalEffect(m_Effects[fromIndex]) || IsExternalEffect(m_Effects[toIndex]))
		return false;
	std::vector<IPostProcessEffect*> candidate = m_Effects;
	auto* movingEffect = candidate[fromIndex];
	candidate.erase(candidate.begin() + static_cast<std::ptrdiff_t>(fromIndex));
	candidate.insert(candidate.begin() + static_cast<std::ptrdiff_t>(toIndex), movingEffect);
	if (!IsValidToneMappingOrder(candidate))
		return false;
	if (Renderer::IsCreated())
		Renderer::Get().FlushRenderThread();
	m_Effects.swap(candidate);
	NotifySettingsChanged();
	return true;
}

bool PostProcessPipeline::SwapEffects(size_t indexA, size_t indexB)
{
	if (indexA >= m_Effects.size() || indexB >= m_Effects.size() || indexA == indexB)
		return false;
	if (IsExternalEffect(m_Effects[indexA]) || IsExternalEffect(m_Effects[indexB]))
		return false;
	std::vector<IPostProcessEffect*> candidate = m_Effects;
	std::swap(candidate[indexA], candidate[indexB]);
	if (!IsValidToneMappingOrder(candidate))
		return false;
	if (Renderer::IsCreated())
		Renderer::Get().FlushRenderThread();
	m_Effects.swap(candidate);
	NotifySettingsChanged();
	return true;
}

#pragma region Save & Load
archive::ArchiveResult PostProcessPipeline::WriteArchive(archive::IArchive& ar) const
{
	std::vector<IPostProcessEffect*> serializable;
	serializable.reserve(m_Effects.size());
	for (auto* effect : m_Effects)
	{
		if (effect && !IsExternalEffect(effect))
			serializable.push_back(effect);
	}
	return ar.WriteObjectArray("Effects", serializable.size(),
		[&serializable](archive::IArchive& temporary, std::size_t index) -> archive::ArchiveResult
		{
			auto* effect = serializable[index];
			if (!effect) return {};

			// 1. 효과 식별 정보 저장 (효과명, 활성화 여부)
			const auto nameRes = temporary.Write("Name", Engine::Unicode::WideToUtf8(effect->GetName()));
			if (!nameRes) return nameRes;

			const auto activeRes = temporary.Write("Enabled", effect->IsEnabled());
			if (!activeRes) return activeRes;

			// 그래프 후처리 머티리얼은 읽을 때 다시 만들 수 있도록 경로를 남긴다.
			if (IsMaterialEffect(effect))
			{
				const auto* materialEffect = static_cast<const PostProcessMaterialEffect*>(effect);
				const auto material = materialEffect->GetMaterial();
				const auto pathRes = temporary.Write("Material", Engine::Unicode::WideToUtf8(material ? material->GetPath() : wstring{}));
				if (!pathRes) return pathRes;
			}

			// 2. 효과가 보유한 모든 파라미터 직렬화 (방안 B 덕분에 단일 제네릭 루프로 처리)
			const auto& params = effect->GetParameters();
			return temporary.WriteObject("Parameters", params,
				[&params](archive::IArchive& paramArchive, const auto&) -> archive::ArchiveResult
				{
					for (const auto& [paramName, param] : params)
					{
						switch (param.type)
						{
						case EMaterialParameterType::Float:
						{
							float val = *reinterpret_cast<const float*>(param.data.data());
							auto r = paramArchive.Write(paramName, val);
							if (!r) return r;
							break;
						}
						case EMaterialParameterType::Float2:
						{
							vec2 val = *reinterpret_cast<const vec2*>(param.data.data());
							std::vector<float> arr = { val.x, val.y };
							auto r = paramArchive.WriteArray(paramName, arr);
							if (!r) return r;
							break;
						}
						case EMaterialParameterType::Float3:
						{
							vec3 val = *reinterpret_cast<const vec3*>(param.data.data());
							std::vector<float> arr = { val.x, val.y, val.z };
							auto r = paramArchive.WriteArray(paramName, arr);
							if (!r) return r;
							break;
						}
						case EMaterialParameterType::Float4:
						{
							vec4 val = *reinterpret_cast<const vec4*>(param.data.data());
							std::vector<float> arr = { val.x, val.y, val.z, val.w };
							auto r = paramArchive.WriteArray(paramName, arr);
							if (!r) return r;
							break;
						}
						case EMaterialParameterType::Int:
						{
							int val = *reinterpret_cast<const int*>(param.data.data());
							auto r = paramArchive.Write(paramName, val);
							if (!r) return r;
							break;
						}
						case EMaterialParameterType::Bool:
						{
							bool val = *reinterpret_cast<const bool*>(param.data.data());
							auto r = paramArchive.Write(paramName, val);
							if (!r) return r;
							break;
						}
						default:
							break;
						}
					}
					return {};
				});
		});
}

archive::ArchiveResult PostProcessPipeline::ReadArchive(const archive::IArchive& ar)
{
	using archive::ArchiveErrorCode;
	using archive::ArchiveResult;

	std::vector<IPostProcessEffect*> reorderedEffects;
	std::vector<std::function<void()>> pendingChanges;
	reorderedEffects.reserve(m_Effects.size());

	const auto result = ar.ReadObjectArray("Effects",
		[this, &reorderedEffects, &pendingChanges](archive::IArchive& temporary, std::size_t) -> ArchiveResult
		{
			std::string effectName;
			auto readResult = temporary.Read("Name", effectName);

			if (!readResult)
				return readResult;

			IPostProcessEffect* matched = nullptr;

			for (auto* effect : m_Effects)
			{
				if (effect && Engine::Unicode::WideToUtf8(effect->GetName()) == effectName)
				{
					matched = effect;
					break;
				}
			}

			// 그래프 후처리 머티리얼은 남긴 경로로 다시 만든다. 머티리얼을 읽지 못하면 건너뛴다.
			bool hasMaterial = false;
			if (!matched && (readResult = temporary.HasField("Material", hasMaterial)) && hasMaterial)
			{
				std::string materialPath;
				if (!(readResult = temporary.Read("Material", materialPath)))
					return readResult;
				matched = AddMaterialEffect(LoadPostProcessMaterial(Engine::Unicode::Utf8ToWide(materialPath)));
			}
			if (!readResult)
				return readResult;

			// 현재 지원하지 않는 효과는 기존 호환 정책에 따라 건너뛴다.
			if (!matched)
				return {};

			if (std::find(reorderedEffects.begin(), reorderedEffects.end(), matched) != reorderedEffects.end())
				return { ArchiveErrorCode::InvalidValue, "Name" };

			reorderedEffects.push_back(matched);

			bool hasEnabled = false;
			readResult = temporary.HasField("Enabled", hasEnabled);

			if (!readResult)
				return readResult;

			if (hasEnabled)
			{
				bool enabled = false;
				readResult = temporary.Read("Enabled", enabled);

				if (!readResult)
					return readResult;

				pendingChanges.emplace_back([matched, enabled] { matched->SetEnabled(enabled); });
			}

			bool hasParameters = false;
			readResult = temporary.HasField("Parameters", hasParameters);

			if (!readResult)
				return readResult;

			if (!hasParameters)
				return {};

			bool unused = false;

			return temporary.ReadObject("Parameters", unused,
				[matched, &pendingChanges](archive::IArchive& parameters, bool&) -> ArchiveResult
				{
					for (const auto& [name, parameter] : matched->GetParameters())
					{
						bool exists = false;
						auto parameterResult = parameters.HasField(name, exists);

						if (!parameterResult)
							return parameterResult;

						if (!exists)
							continue;

						switch (parameter.type)
						{
						case EMaterialParameterType::Float:
						{
							float value = 0.0f;
							parameterResult = parameters.Read(name, value);

							if (!parameterResult)
								return parameterResult;

							if (!std::isfinite(value))
								return { ArchiveErrorCode::InvalidValue, name };

							pendingChanges.emplace_back([matched, name, value]
								{
									matched->SetFloat(name, value);
								});
							break;
						}
						case EMaterialParameterType::Float2:
						case EMaterialParameterType::Float3:
						case EMaterialParameterType::Float4:
						{
							std::vector<float> values;
							parameterResult = parameters.ReadArray(name, values);

							if (!parameterResult)
								return parameterResult;

							const std::size_t required = parameter.type == EMaterialParameterType::Float2 ? 2
								: parameter.type == EMaterialParameterType::Float3 ? 3 : 4;
							const bool finite = std::all_of(values.begin(), values.end(),
								[](float value) { return std::isfinite(value); });

							if (values.size() != required || !finite)
								return { ArchiveErrorCode::InvalidValue, name };

							pendingChanges.emplace_back([matched, name, values = std::move(values)]
								{
									if (values.size() == 2)
										matched->SetFloat2(name, vec2(values[0], values[1]));
									else if (values.size() == 3)
										matched->SetFloat3(name, vec3(values[0], values[1], values[2]));
									else
										matched->SetFloat4(name, vec4(values[0], values[1], values[2], values[3]));
								});
							break;
						}
						case EMaterialParameterType::Int:
						{
							int32 value = 0;
							parameterResult = parameters.Read(name, value);

							if (!parameterResult)
								return parameterResult;

							pendingChanges.emplace_back([matched, name, value]
								{
									matched->SetInt(name, value);
								});
							break;
						}
						case EMaterialParameterType::Bool:
						{
							bool value = false;
							parameterResult = parameters.Read(name, value);

							if (!parameterResult)
								return parameterResult;

							pendingChanges.emplace_back([matched, name, value]
								{
									matched->SetBool(name, value);
								});
							break;
						}
						default:
							return { ArchiveErrorCode::UnsupportedType, name };
						}
					}

					return {};
				});
		});

	if (!result)
		return result;

	// 프리셋에 없는 그래프 후처리 머티리얼은 지운다(엔진 내장 효과만 현재 순서로 되살린다).
	for (auto it = m_Effects.begin(); it != m_Effects.end();)
	{
		if (IsMaterialEffect(*it) && std::find(reorderedEffects.begin(), reorderedEffects.end(), *it) == reorderedEffects.end())
		{
			(*it)->Free();
			delete *it;
			it = m_Effects.erase(it);
		}
		else
			++it;
	}

	// 파일에 없는 효과(예전 프리셋 뒤에 추가된 효과)는 현재 순서에서 뒤따르는 효과 앞에 둔다.
	reorderedEffects = MergeEffectOrder(m_Effects, std::move(reorderedEffects));
	// 톤매핑 뒤에 놓인 모든 HDR 효과 및 ToneMapping 앞 배치 외부 효과는 톤매핑 바로 앞으로 옮긴다.
	EnforceToneMappingOrder(reorderedEffects);

	for (const auto& apply : pendingChanges)
		apply();
	m_Effects.swap(reorderedEffects);
	NotifySettingsChanged();
	return {};
}

bool PostProcessPipeline::SaveToFile(const wstring& filepath) const
{
	archive::JsonArchive writer;
	if (!WriteArchive(writer)) return false;
	const auto res = writer.SaveToFile(filepath);
	return res.Code == archive::ArchiveErrorCode::None;
}

bool PostProcessPipeline::LoadFromFile(const wstring& filepath)
{
	archive::JsonArchive reader;
	const auto loadRes = reader.LoadFromFile(filepath);
	if (loadRes.Code != archive::ArchiveErrorCode::None) return false;
	const auto readRes = ReadArchive(reader);
	return readRes.Code == archive::ArchiveErrorCode::None;
}

bool PostProcessPipeline::SaveToString(std::string& outJson) const
{
	archive::JsonArchive writer;
	if (!WriteArchive(writer)) return false;
	const auto res = writer.Encode(outJson);
	return res.Code == archive::ArchiveErrorCode::None;
}

bool PostProcessPipeline::LoadFromString(std::string_view inJson)
{
	archive::JsonArchive reader;
	const auto loadRes = reader.Decode(inJson);
	if (loadRes.Code != archive::ArchiveErrorCode::None) return false;
	const auto readRes = ReadArchive(reader);
	return readRes.Code == archive::ArchiveErrorCode::None;
}
void PostProcessPipeline::CopySettingsFrom(const PostProcessPipeline& other)
{
	// 상대에 없는 그래프 후처리 머티리얼은 지우고, 상대에만 있는 것은 같은 머티리얼로 만든다.
	for (auto it = m_Effects.begin(); it != m_Effects.end();)
	{
		const bool inOther = std::any_of(other.m_Effects.begin(), other.m_Effects.end(),
			[&](const IPostProcessEffect* effect) { return effect && effect->GetName() == (*it)->GetName(); });
		if (IsMaterialEffect(*it) && !inOther)
		{
			(*it)->Free();
			delete *it;
			it = m_Effects.erase(it);
		}
		else
			++it;
	}
	for (const auto* otherEffect : other.m_Effects)
		if (IsMaterialEffect(otherEffect))
			(void)AddMaterialEffect(static_cast<const PostProcessMaterialEffect*>(otherEffect)->GetMaterial());

	std::vector<IPostProcessEffect*> reorderedEffects;
	for (const auto* otherEffect : other.m_Effects)
	{
		if (!otherEffect) continue;
		auto it = std::find_if(m_Effects.begin(), m_Effects.end(), [&](IPostProcessEffect* myEffect) {
			return myEffect && myEffect->GetName() == otherEffect->GetName();
			});
		if (it != m_Effects.end())
		{
			IPostProcessEffect* myEffect = *it;
			myEffect->SetEnabled(otherEffect->IsEnabled());
			for (const auto& [paramName, param] : otherEffect->GetParameters())
			{
				switch (param.type)
				{
				case EMaterialParameterType::Float:
					if (param.data.size() >= sizeof(f32))
						myEffect->SetFloat(paramName, *reinterpret_cast<const f32*>(param.data.data()));
					break;
				case EMaterialParameterType::Float2:
					if (param.data.size() >= sizeof(vec2))
						myEffect->SetFloat2(paramName, *reinterpret_cast<const vec2*>(param.data.data()));
					break;
				case EMaterialParameterType::Float3:
					if (param.data.size() >= sizeof(vec3))
						myEffect->SetFloat3(paramName, *reinterpret_cast<const vec3*>(param.data.data()));
					break;
				case EMaterialParameterType::Float4:
					if (param.data.size() >= sizeof(vec4))
						myEffect->SetFloat4(paramName, *reinterpret_cast<const vec4*>(param.data.data()));
					break;
				case EMaterialParameterType::Int:
					if (param.data.size() >= sizeof(int32))
						myEffect->SetInt(paramName, *reinterpret_cast<const int32*>(param.data.data()));
					break;
				case EMaterialParameterType::Bool:
					if (param.data.size() >= sizeof(bool))
						myEffect->SetBool(paramName, *reinterpret_cast<const bool*>(param.data.data()));
					break;
				default:
					break;
				}
			}
			reorderedEffects.push_back(myEffect);
		}
	}
	reorderedEffects = MergeEffectOrder(m_Effects, std::move(reorderedEffects));
	EnforceToneMappingOrder(reorderedEffects);
	m_Effects.swap(reorderedEffects);
	NotifySettingsChanged();
}
#pragma endregion
