#pragma once

#include "PostProcessInterface.h"
#include <archive/ArchiveInterface.h>
#include <functional>
#include <memory>
#include <utility>

BEGIN(Engine)

class RHIPipeline;
struct ScreenEffectDrawItem;

class ENGINE_API PostProcessPipeline
{
public:
	static constexpr uint32 MAX_PP_PASSES = 16;
	static constexpr uint32 MAX_SCREEN_EFFECT_PASSES = 4;
	// 최종 출력은 썸네일 캡처와 화면 출력이 읽으므로 8비트로 두고, 톤매핑 전 효과만 이 형식에 쓴다.
	static constexpr ETextureFormat HdrFormat = ETextureFormat::R16G16B16A16_FLOAT;

public:
	PostProcessPipeline() = default;
	~PostProcessPipeline();

public:
	void Initialize(const wstring& prefix);
	void Free();

	void PrepareResources(uint32 width, uint32 height);
	EResult Resize(uint32 width, uint32 height);

	// 장면 입력은 다음 Execute 한 번에만 쓰이고 지워진다. 매 프레임 Execute 전에 넘긴다.
	void SetSceneInputs(const PostProcessSceneInputs& inputs) { m_SceneInputs = inputs; m_HasSceneInputs = true; }
	wstring Execute(f32 dt, const wstring& inputRT, bool useFXAA = false);
	// 켜진 효과 중 반투명 깊이를 읽는 것이 있는가. 장면을 그리기 전에 부르며, 켜고 끈 직후 한 프레임은 이전 설정을 따른다.
	bool UsesTranslucentDepth() const;
	void AddEffect(IPostProcessEffect* effect);
	// 셰이더 그래프 후처리 머티리얼(도메인 PostProcess)을 톤매핑 앞에 켜서 넣는다. 같은 머티리얼이 이미 있거나 도메인이 다르면 nullptr.
	// 효과 이름은 "Material:" + 머티리얼 경로이며 프리셋(WriteArchive)에 경로를 함께 남긴다.
	IPostProcessEffect* AddMaterialEffect(const ResourceHandle<MaterialInterface>& material);
	// AddMaterialEffect로 넣은 효과만 지운다(엔진 내장 효과는 false).
	bool RemoveEffect(IPostProcessEffect* effect);
	// 외부 플러그인 효과를 보호하면서 파이프라인 내 효과 순서를 안전하게 변경한다.
	bool MoveEffect(size_t fromIndex, size_t toIndex);
	bool SwapEffects(size_t indexA, size_t indexB);
	static bool IsMaterialEffect(const IPostProcessEffect* effect);
	static bool IsExternalEffect(const IPostProcessEffect* effect);
	// 외부 플러그인/게임 모듈이 모든 뷰포트의 HDR/후처리 파이프라인에 커스텀 효과를 등록·해제하는 범용 확장 지점(메인 스레드 전용).
	// 효과 이름은 반드시 L"External:" + key 로 부여해야 하며(불일치 시 거부), 언로드/핫리로드 시 UnregisterExternalEffectFactory(key)를 호출해야 한다.
	using ExternalEffectFactory = std::function<IPostProcessEffect*(const wstring& prefix)>;
	using ExternalEffectDeleter = void(*)(IPostProcessEffect*);
	static void RegisterExternalEffectFactory(const wstring& key, ExternalEffectFactory factory,
		bool insertBeforeToneMapping, ExternalEffectDeleter deleter);
	// 호출자 모듈의 operator delete를 자동 바인딩해 크로스-DLL 힙 불일치를 방지한다.
	template <typename Factory>
	static void RegisterExternalEffectFactory(const wstring& key, Factory&& factory, bool insertBeforeToneMapping = true)
	{
		RegisterExternalEffectFactory(key, ExternalEffectFactory(std::forward<Factory>(factory)), insertBeforeToneMapping,
			[](IPostProcessEffect* effect) { delete effect; });
	}
	static void UnregisterExternalEffectFactory(const wstring& key);
	// 모든 효과의 이전 프레임 값을 버린다(자동 노출 등).
	void ResetHistory();
	// 이번 프레임에 그릴 씬. 이전 프레임과 다른 씬이면 ResetHistory를 호출한다.
	void SetHistoryScene(const void* scene);

	const std::vector<IPostProcessEffect*>& GetEffects() const { return m_Effects; }
	uint32 GetWidth() const { return m_Width; }
	uint32 GetHeight() const { return m_Height; }

public:
	// ── 아카이브 직렬화 / 역직렬화 (순서, 활성화 여부, 모든 파라미터 값 저장/복원) ──
	archive::ArchiveResult WriteArchive(archive::IArchive& ar) const;
	archive::ArchiveResult ReadArchive(const archive::IArchive& ar);

	bool SaveToFile(const wstring& filepath) const;
	bool LoadFromFile(const wstring& filepath);
	bool SaveToString(std::string& outJson) const;
	bool LoadFromString(std::string_view inJson);

	// 파이프라인 동기화 및 변경 감지 인터페이스
	uint64 GetVersion() const { return m_Version; }
	void NotifySettingsChanged() { ++m_Version; }
	void CopySettingsFrom(const PostProcessPipeline& other);
private:
	// 처음 쓸 때 만든다. 만들 수 없으면 빈 이름을 반환한다.
	// HDR 효과가 연달아 오면 읽는 타깃과 쓰는 타깃이 달라야 하므로 두 개를 번갈아 쓴다.
	const wstring& EnsureHdrTarget(uint32 index);
	void AttachExternalEffect(const wstring& key, const ExternalEffectFactory& factory,
		ExternalEffectDeleter deleter, bool insertBeforeToneMapping);
	void DetachExternalEffect(const wstring& key);
	void DestroyEffect(IPostProcessEffect* effect);
	bool RequiresBeforeToneMapping(const IPostProcessEffect* effect) const;
	bool IsValidToneMappingOrder(const std::vector<IPostProcessEffect*>& effects) const;
	void EnforceToneMappingOrder(std::vector<IPostProcessEffect*>& effects) const;
	EResult SubmitScreenEffectItem(const ScreenEffectDrawItem& item, RenderPassID passID, const wstring& sourceRT,
		const PostProcessSceneInputs* sceneInputs, bool hasGBufferInputs);

private:
	struct ExternalEffectRecord
	{
		IPostProcessEffect* Effect = nullptr;
		ExternalEffectDeleter Deleter = nullptr;
		bool InsertBeforeToneMapping = true;
	};
	wstring m_Prefix;
	std::vector<IPostProcessEffect*> m_Effects;
	std::vector<ExternalEffectRecord> m_ExternalEffects;
	std::vector<RenderPassID> m_PassIDs;
	std::unique_ptr<IPostProcessEffect> m_FXAAEffect;
	RenderPassID m_FXAAPassID = INVALID_PASS_ID;
	std::vector<RenderPassID> m_ScreenEffectPassIDs;
	RHIPipeline* m_BuiltinScreenEffectPipeline = nullptr;
	wstring m_PPRTNames[2];
	wstring m_HdrRTNames[2];
	uint32 m_HdrUnusedFrames[2] = { 0u, 0u };
	const void* m_HistoryScene = nullptr;
	PostProcessSceneInputs m_SceneInputs;
	bool m_HasSceneInputs = false;

	uint32 m_Width = 0;
	uint32 m_Height = 0;
	uint64 m_Version = 1;
};

END
