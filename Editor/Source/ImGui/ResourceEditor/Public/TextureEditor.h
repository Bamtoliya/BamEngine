#pragma once

#include "ResourceEditorInterface.h"
#include "ResourceHandle.h"
#include "Texture.h"
#include "TextureImporter.h"
#include "TextureChannels.h"
#include "TextureArrayBuilder.h"
#include <array>
#include <future>
#include <memory>
#include <chrono>

BEGIN(Editor)
class TextureEditor final : public ResourceEditorInterface
{
public:
	bool PrepareAssetPathRelocation(AssetPathRelocation& relocation) override;
	std::vector<std::filesystem::path> GetRetainedResourcePaths() const override;
	TextureEditor()
	{
		m_Name = L"Texture Editor";
		m_DisplayNameKey = "ResourceEditor.TextureTitle";
		ResetTextureChannels();
		m_ArrayManifest.TargetWidth = 256;
		m_ArrayManifest.TargetHeight = 256;
	}
	virtual ~TextureEditor() override;
public:
	virtual bool IsSupported(const std::filesystem::path& assetPath) const override;
	void SetTargetResource(const std::filesystem::path& assetPath) override;
	bool BeginAsyncOpen(const std::filesystem::path& assetPath) override;
	bool StepAsyncOpen(float maxTimeSeconds = 0.002f) override;
	bool IsAsyncLoading() const override { return m_AsyncStage != EAsyncStage::None; }
	void DrawAsyncLoadingOverlay() override;
	void CancelAsyncOpen() override;
	bool IsConversionOutput(const std::filesystem::path& path) const;
protected:
	void DrawCustomQuickAccess() override;
private:
	void ApplyLoadedTexture(const std::filesystem::path& path, ResourceHandle<Engine::Texture> handle);
	void DrawCustomContent() override;
	void DrawTextureInformation();
	ImVec2 GetInitialResourceWindowSize() const override { return ImVec2(720.0f, 650.0f); }
	void ReleaseResourceDocument() override;
	void DrawTextureConversion();
	void DrawTextureConversionConfirmation();
	void StartTextureConversion();
	static void DrawCompressionMode(const char* id, ETextureCompressionMode& mode);
	void DrawTextureChannels();
	void UpdateChannelPreview();
	void ResetTextureChannels();
	void InvalidateChannelPreview();
	std::filesystem::path GetChannelSplitSourcePath() const;
	void DrawChannelExportConfirmation();
	void StartChannelExport();
	void DrawTextureArrayBuilder();
	void RefreshTextureArrayDiagnostics();
	void OpenTextureArrayManifest(const std::filesystem::path& path);
	void SaveTextureArrayManifest();

	struct ChannelInput
	{
		std::filesystem::path Path;
		int Channel = 0;
		int Constant = 0;
		bool UseConstant = true;
	};
	struct ChannelPreviewResult
	{
		Tools::TextureChannelImage Image;
		std::filesystem::path FailedPath;
		std::string Error;
		uint64_t Generation = 0;
	};
	static ChannelPreviewResult BuildChannelPreview(std::array<ChannelInput, 4> inputs,
		bool split, std::filesystem::path splitPath, int splitChannel, uint64_t generation);
	void StartChannelPreview();

	struct ConversionState
	{
		bool InProgress = false;
		bool GeneratedSource = false;
		std::filesystem::path SourcePath;
		std::filesystem::path BamtexPath;
		std::filesystem::path DdsPath;
		std::filesystem::path SpritePath;
	};
	ResourceHandle<Engine::Texture> m_TextureHandle;
	std::shared_ptr<ConversionState> m_Conversion = std::make_shared<ConversionState>();
	tagTextureImportDesc m_ImportDesc{};
	ETextureCompressionMode m_CompressionMode = ETextureCompressionMode::GpuBC7;
	bool m_ShowConversionConfirmation = false;
	bool m_AutoCreateSprite = false;
	float m_PreviewSize = 256.0f;
	std::filesystem::path m_PendingSource;
	std::array<ChannelInput, 4> m_ChannelInputs{};
	std::filesystem::path m_ChannelSplitPath;
	bool m_UseCurrentSplitSource = true;
	int m_ChannelMode = 0;
	int m_ChannelPreset = 0;
	int m_SplitChannel = 0;
	uint64_t m_ChannelGeneration = 0;
	std::future<ChannelPreviewResult> m_ChannelJob;
	std::shared_ptr<const Tools::TextureChannelImage> m_ChannelPreviewImage;
	std::shared_ptr<Engine::RHITexture> m_ChannelPreviewTexture;
	int m_ChannelOutputMode = 0;
	ETextureCompressionMode m_ChannelCompressionMode = ETextureCompressionMode::GpuBC7;
	bool m_ShowChannelExportConfirmation = false;
	std::filesystem::path m_ChannelExportPath;
	TextureArrayManifest m_ArrayManifest{};
	std::filesystem::path m_ArrayManifestPath;
	std::vector<TextureArrayDiagnostic> m_ArrayDiagnostics;
	bool m_ArrayDiagnosticsDirty = true;

	// 비동기 열기 상태
	enum class EAsyncStage
	{
		None,
		WaitingBackground,
		LoadingResource,
		Finalizing,
		Failed
	};
	EAsyncStage m_AsyncStage = EAsyncStage::None;
	float m_AsyncProgress = 0.0f;
	std::filesystem::path m_AsyncTargetPath;
	ResourceHandle<Engine::Texture> m_AsyncPendingTexture;
	std::chrono::steady_clock::time_point m_AsyncStartTime{};
	std::chrono::steady_clock::time_point m_AsyncLoadStart{};
	double m_AsyncLoadDurationMs = 0.0;
};
END