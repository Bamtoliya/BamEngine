#include "TextureArrayBuilder.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string_view>
#include <vector>

namespace
{
	namespace fs = std::filesystem;

	bool Check(bool condition, std::string_view stage)
	{
		if (condition) return true;
		std::cerr << "[FAIL] " << stage << '\n';
		return false;
	}

	bool HasDiagnostic(const std::vector<Editor::TextureArrayDiagnostic>& diagnostics,
		Editor::ETextureArrayDiagnosticCode code, Editor::ETextureArrayDiagnosticSeverity severity, int sliceIndex = -1)
	{
		for (const auto& d : diagnostics)
		{
			if (d.Code == code && d.Severity == severity && (sliceIndex < 0 || d.SliceIndex == sliceIndex))
				return true;
		}
		return false;
	}

	void WriteU16LE(std::vector<uint8_t>& out, uint16_t value)
	{
		out.push_back(static_cast<uint8_t>(value & 0xFF));
		out.push_back(static_cast<uint8_t>((value >> 8) & 0xFF));
	}

	void WriteU32LE(std::vector<uint8_t>& out, uint32_t value)
	{
		out.push_back(static_cast<uint8_t>(value & 0xFF));
		out.push_back(static_cast<uint8_t>((value >> 8) & 0xFF));
		out.push_back(static_cast<uint8_t>((value >> 16) & 0xFF));
		out.push_back(static_cast<uint8_t>((value >> 24) & 0xFF));
	}

	bool WriteMinimalBmp(const fs::path& path, uint32_t width, uint32_t height)
	{
		const uint32_t rowStride = ((width * 3 + 3) / 4) * 4;
		const uint32_t pixelBytes = rowStride * height;
		const uint32_t fileSize = 54 + pixelBytes;

		std::vector<uint8_t> bytes;
		bytes.reserve(fileSize);
		bytes.push_back('B');
		bytes.push_back('M');
		WriteU32LE(bytes, fileSize);
		WriteU32LE(bytes, 0);
		WriteU32LE(bytes, 54);
		WriteU32LE(bytes, 40);
		WriteU32LE(bytes, width);
		WriteU32LE(bytes, height);
		WriteU16LE(bytes, 1);
		WriteU16LE(bytes, 24);
		WriteU32LE(bytes, 0);
		WriteU32LE(bytes, pixelBytes);
		WriteU32LE(bytes, 0);
		WriteU32LE(bytes, 0);
		WriteU32LE(bytes, 0);
		WriteU32LE(bytes, 0);
		bytes.resize(fileSize, 0);

		std::ofstream file(path, std::ios::binary | std::ios::trunc);
		if (!file.is_open()) return false;
		file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
		return file.good();
	}

	bool TestStableSliceIds()
	{
		using namespace Editor;
		TextureArrayManifest manifest;
		const uint64_t idA = TextureArrayBuilder::AddSlice(manifest, L"a.png", "Alpha");
		const uint64_t idB = TextureArrayBuilder::AddSlice(manifest, L"b.png", "Beta");
		const uint64_t idC = TextureArrayBuilder::AddSlice(manifest, L"c.png", "Gamma");

		if (!Check(idA != 0 && idB != 0 && idC != 0 && idA != idB && idB != idC && idA != idC, "distinct slice IDs"))
			return false;

		if (!Check(TextureArrayBuilder::MoveSlice(manifest, 2, 0), "move slice 2 -> 0") ||
			!Check(manifest.Slices[0].SliceId == idC && manifest.Slices[1].SliceId == idA && manifest.Slices[2].SliceId == idB,
				"slice IDs preserved after move up"))
			return false;

		if (!Check(TextureArrayBuilder::MoveSlice(manifest, 0, 1), "move slice 0 -> 1") ||
			!Check(manifest.Slices[0].SliceId == idA && manifest.Slices[1].SliceId == idC && manifest.Slices[2].SliceId == idB,
				"slice IDs preserved after move down"))
			return false;

		if (!Check(TextureArrayBuilder::RemoveSliceById(manifest, idA), "remove slice by ID") ||
			!Check(manifest.Slices.size() == 2 && manifest.Slices[0].SliceId == idC && manifest.Slices[1].SliceId == idB,
				"remaining slice IDs preserved after remove"))
			return false;

		const uint64_t idD = TextureArrayBuilder::AddSlice(manifest, L"d.png", "Delta");
		return Check(idD != idA && idD != idB && idD != idC, "new slice ID does not reuse removed ID");
	}

	bool TestDiagnostics(const fs::path& root)
	{
		using namespace Editor;
		using Sev = ETextureArrayDiagnosticSeverity;
		using Code = ETextureArrayDiagnosticCode;

		TextureArrayManifest emptyManifest;
		const auto emptyDiags = TextureArrayBuilder::Validate(emptyManifest);
		if (!Check(TextureArrayBuilder::HasErrors(emptyDiags), "empty manifest has errors") ||
			!Check(HasDiagnostic(emptyDiags, Code::InvalidTargetSize, Sev::Error), "empty manifest reports invalid target size") ||
			!Check(HasDiagnostic(emptyDiags, Code::EmptySlices, Sev::Error), "empty manifest reports empty slices"))
			return false;

		const fs::path bmp4 = root / L"잔디_4x4.bmp";
		const fs::path bmp8 = root / L"바위_8x8.bmp";
		const fs::path missing = root / L"missing.png";
		const fs::path badExt = root / L"note.txt";
		if (!Check(WriteMinimalBmp(bmp4, 4, 4) && WriteMinimalBmp(bmp8, 8, 8), "create BMP test fixtures"))
			return false;

		TextureArrayManifest manifest;
		manifest.TargetWidth = 4;
		manifest.TargetHeight = 4;
		TextureArrayBuilder::AddSlice(manifest, bmp4, "Grass");
		TextureArrayBuilder::AddSlice(manifest, missing, "Missing");
		TextureArrayBuilder::AddSlice(manifest, badExt, "InvalidExt");
		TextureArrayBuilder::AddSlice(manifest, bmp8, "Rock");
		manifest.Slices.push_back({ manifest.Slices[0].SliceId, "Duplicate", bmp4 });

		manifest.ResizePolicy = ETextureArrayResizePolicy::ValidateMatch;
		const auto matchDiags = TextureArrayBuilder::Validate(manifest);
		if (!Check(TextureArrayBuilder::HasErrors(matchDiags), "validate match reports errors") ||
			!Check(HasDiagnostic(matchDiags, Code::MissingFile, Sev::Error, 1), "missing file reported") ||
			!Check(HasDiagnostic(matchDiags, Code::UnsupportedFormat, Sev::Error, 2), "unsupported format reported") ||
			!Check(HasDiagnostic(matchDiags, Code::SizeMismatch, Sev::Error, 3), "size mismatch reported as error") ||
			!Check(HasDiagnostic(matchDiags, Code::DuplicateSliceId, Sev::Error, 4), "duplicate slice ID reported"))
			return false;

		TextureArrayManifest resizeManifest;
		resizeManifest.TargetWidth = 4;
		resizeManifest.TargetHeight = 4;
		resizeManifest.ResizePolicy = ETextureArrayResizePolicy::ResizeToTarget;
		TextureArrayBuilder::AddSlice(resizeManifest, bmp4, "Grass");
		TextureArrayBuilder::AddSlice(resizeManifest, bmp8, "Rock");
		const auto resizeDiags = TextureArrayBuilder::Validate(resizeManifest);
		if (!Check(!TextureArrayBuilder::HasErrors(resizeDiags), "resize policy downgrades mismatch to warning") ||
			!Check(HasDiagnostic(resizeDiags, Code::WillResize, Sev::Warning, 1), "will resize warning reported"))
			return false;

		TextureArrayManifest validManifest;
		validManifest.TargetWidth = 4;
		validManifest.TargetHeight = 4;
		TextureArrayBuilder::AddSlice(validManifest, bmp4, "GrassA");
		TextureArrayBuilder::AddSlice(validManifest, bmp4, "GrassB");
		const auto validDiags = TextureArrayBuilder::Validate(validManifest);
		return Check(validDiags.empty() && !TextureArrayBuilder::HasErrors(validDiags), "matching manifest has no diagnostics");
	}

	bool TestManifestRoundTrip(const fs::path& root)
	{
		using namespace Editor;
		if (!Check(TextureArrayBuilder::IsManifestPath(L"a.bamtexarray.json"), "IsManifestPath true") ||
			!Check(TextureArrayBuilder::IsManifestPath(L"A.BAMTEXARRAY.JSON"), "IsManifestPath case insensitive") ||
			!Check(!TextureArrayBuilder::IsManifestPath(L"a.bamtex.json"), "IsManifestPath false for bamtex.json") ||
			!Check(!TextureArrayBuilder::IsManifestPath(L"a.json"), "IsManifestPath false for plain json"))
			return false;

		const fs::path bmp4 = root / L"잔디_4x4.bmp";
		const fs::path manifestPath = root / L"텍스처_배열.bamtexarray.json";

		TextureArrayManifest original;
		original.TargetWidth = 512;
		original.TargetHeight = 256;
		original.ColorSpace = ETextureArrayColorSpace::Linear;
		original.ResizePolicy = ETextureArrayResizePolicy::ResizeToTarget;
		const uint64_t id1 = TextureArrayBuilder::AddSlice(original, bmp4, "잔디");
		const uint64_t id2 = TextureArrayBuilder::AddSlice(original, root / L"흙.png", "흙");
		const uint64_t id3 = TextureArrayBuilder::AddSlice(original, root / L"돌.tga", "돌");
		TextureArrayBuilder::RemoveSliceById(original, id2);
		TextureArrayBuilder::MoveSlice(original, 1, 0);

		const auto saved = TextureArrayBuilder::SaveManifest(manifestPath, original);
		if (!Check(static_cast<bool>(saved), "save manifest")) return false;

		TextureArrayManifest loaded;
		const auto loadRes = TextureArrayBuilder::LoadManifest(manifestPath, loaded);
		if (!Check(static_cast<bool>(loadRes), "load manifest")) return false;

		if (!Check(loaded.SchemaVersion == original.SchemaVersion &&
				loaded.TargetWidth == 512 && loaded.TargetHeight == 256 &&
				loaded.ColorSpace == ETextureArrayColorSpace::Linear &&
				loaded.ResizePolicy == ETextureArrayResizePolicy::ResizeToTarget &&
				loaded.NextSliceId == original.NextSliceId &&
				loaded.Slices.size() == 2,
			"round-trip manifest header fields"))
			return false;

		if (!Check(loaded.Slices[0].SliceId == id3 && loaded.Slices[0].Name == "돌" &&
				loaded.Slices[1].SliceId == id1 && loaded.Slices[1].Name == "잔디" &&
				loaded.Slices[1].SourcePath.generic_wstring() == bmp4.generic_wstring(),
			"round-trip manifest slices and Unicode paths"))
			return false;

		const uint64_t idAfterLoad = TextureArrayBuilder::AddSlice(loaded, L"next.png", "Next");
		if (!Check(idAfterLoad > id3 && idAfterLoad != id2 && idAfterLoad != id1, "ID monotonicity after reload"))
			return false;

		TextureArrayManifest untouched = loaded;
		if (!Check(!TextureArrayBuilder::DeserializeFromJson("{not json", untouched) && untouched.Slices.size() == 3,
				"invalid JSON leaves output unchanged") ||
			!Check(!TextureArrayBuilder::DeserializeFromJson(
					"{\"SchemaVersion\":99,\"TargetWidth\":4,\"TargetHeight\":4,\"ColorSpace\":\"sRGB\",\"ResizePolicy\":\"ValidateMatch\",\"Slices\":[]}",
					untouched) && untouched.Slices.size() == 3,
				"unsupported schema version rejected"))
			return false;

		return true;
	}
}

int main()
{
	std::error_code error;
	const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
	const fs::path root = fs::temp_directory_path(error) / ("TextureArrayBuilderCheck-" + std::to_string(stamp));
	if (!Check(!error && fs::create_directories(root, error) && !error, "create temp fixture directory"))
		return 1;

	struct Cleanup
	{
		fs::path Root;
		~Cleanup() { std::error_code ignored; fs::remove_all(Root, ignored); }
	} cleanup{ root };

	if (!TestStableSliceIds() || !TestDiagnostics(root) || !TestManifestRoundTrip(root))
		return 1;

	std::cout << "TextureArrayBuilderCheck passed\n";
	return 0;
}
