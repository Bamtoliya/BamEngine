#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace Editor
{
	enum class ETextureArrayColorSpace : uint8_t
	{
		SRGB,
		Linear
	};

	enum class ETextureArrayResizePolicy : uint8_t
	{
		ValidateMatch,
		ResizeToTarget
	};

	enum class ETextureArrayDiagnosticSeverity : uint8_t
	{
		Info,
		Warning,
		Error
	};

	enum class ETextureArrayDiagnosticCode : uint8_t
	{
		EmptySlices,
		EmptyPath,
		MissingFile,
		UnsupportedFormat,
		UnreadableDimensions,
		InvalidTargetSize,
		SizeMismatch,
		WillResize,
		DuplicateSliceId
	};

	struct TextureArrayDiagnostic
	{
		ETextureArrayDiagnosticSeverity Severity = ETextureArrayDiagnosticSeverity::Error;
		ETextureArrayDiagnosticCode Code = ETextureArrayDiagnosticCode::EmptySlices;
		int SliceIndex = -1; // -1이면 전체 매니페스트 수준 진단
		uint64_t SliceId = 0;
		uint32_t ActualWidth = 0;
		uint32_t ActualHeight = 0;
		std::string Message;
	};

	struct TextureArraySlice
	{
		uint64_t SliceId = 0;
		std::string Name;
		std::filesystem::path SourcePath;
	};

	struct TextureArrayManifest
	{
		static constexpr uint32_t CurrentSchemaVersion = 1;
		static constexpr std::string_view FileExtension = ".bamtexarray.json";

		uint32_t SchemaVersion = CurrentSchemaVersion;
		uint32_t TargetWidth = 0;
		uint32_t TargetHeight = 0;
		ETextureArrayColorSpace ColorSpace = ETextureArrayColorSpace::SRGB;
		ETextureArrayResizePolicy ResizePolicy = ETextureArrayResizePolicy::ValidateMatch;
		std::vector<TextureArraySlice> Slices;
		uint64_t NextSliceId = 1;
	};

	struct TextureArrayImageProbe
	{
		bool Exists = false;
		bool Readable = false;
		uint32_t Width = 0;
		uint32_t Height = 0;
	};

	struct TextureArrayIoResult
	{
		bool Success = false;
		std::string Error;
		explicit operator bool() const { return Success; }
	};

	class TextureArrayBuilder
	{
	public:
		// 슬라이스 추가/제거/순서 이동 시 기존 슬라이스의 안정 SliceId를 보존한다.
		static uint64_t AddSlice(TextureArrayManifest& manifest, const std::filesystem::path& sourcePath, std::string name = {});
		static bool RemoveSliceById(TextureArrayManifest& manifest, uint64_t sliceId);
		static bool RemoveSliceAt(TextureArrayManifest& manifest, size_t index);
		static bool MoveSlice(TextureArrayManifest& manifest, size_t fromIndex, size_t toIndex);
		static void SyncNextSliceId(TextureArrayManifest& manifest);

		static bool IsSupportedSourceExtension(const std::filesystem::path& path);
		static bool IsManifestPath(const std::filesystem::path& path);
		static TextureArrayImageProbe ProbeImageFile(const std::filesystem::path& path);

		static std::vector<TextureArrayDiagnostic> Validate(const TextureArrayManifest& manifest);
		static bool HasErrors(const std::vector<TextureArrayDiagnostic>& diagnostics);

		static TextureArrayIoResult SerializeToJson(const TextureArrayManifest& manifest, std::string& outJson);
		static TextureArrayIoResult DeserializeFromJson(std::string_view json, TextureArrayManifest& outManifest);
		static TextureArrayIoResult SaveManifest(const std::filesystem::path& path, const TextureArrayManifest& manifest);
		static TextureArrayIoResult LoadManifest(const std::filesystem::path& path, TextureArrayManifest& outManifest);
	};
}
