#include "TextureArrayBuilder.h"
#include "Functions.h"
#include "Texture.h"
#include "Unicode.h"

#include <archive/JsonArchive.h>
#include <glaze/json.hpp>

#include <algorithm>
#include <fstream>
#include <iterator>
#include <limits>
#include <unordered_set>
#include <utility>

namespace Editor
{
	namespace
	{
		using TextureArrayJsonNode = glz::generic_u64;

		std::string_view ColorSpaceToString(ETextureArrayColorSpace colorSpace)
		{
			return colorSpace == ETextureArrayColorSpace::Linear ? "Linear" : "sRGB";
		}

		bool TryParseColorSpace(std::string_view text, ETextureArrayColorSpace& outValue)
		{
			if (text == "sRGB")
			{
				outValue = ETextureArrayColorSpace::SRGB;
				return true;
			}
			if (text == "Linear")
			{
				outValue = ETextureArrayColorSpace::Linear;
				return true;
			}
			return false;
		}

		std::string_view ResizePolicyToString(ETextureArrayResizePolicy policy)
		{
			return policy == ETextureArrayResizePolicy::ResizeToTarget ? "ResizeToTarget" : "ValidateMatch";
		}

		bool TryParseResizePolicy(std::string_view text, ETextureArrayResizePolicy& outValue)
		{
			if (text == "ValidateMatch")
			{
				outValue = ETextureArrayResizePolicy::ValidateMatch;
				return true;
			}
			if (text == "ResizeToTarget")
			{
				outValue = ETextureArrayResizePolicy::ResizeToTarget;
				return true;
			}
			return false;
		}

		bool TryReadTextureArrayUint64(const TextureArrayJsonNode::object_t& obj, const std::string& key, uint64_t& outValue)
		{
			const auto it = obj.find(key);
			if (it == obj.end()) return false;
			if (const auto* u = it->second.get_if<uint64_t>())
			{
				outValue = *u;
				return true;
			}
			if (const auto* i = it->second.get_if<int64_t>(); i && *i >= 0)
			{
				outValue = static_cast<uint64_t>(*i);
				return true;
			}
			return false;
		}

		bool TryReadTextureArrayString(const TextureArrayJsonNode::object_t& obj, const std::string& key, std::string& outValue)
		{
			const auto it = obj.find(key);
			if (it == obj.end()) return false;
			const auto* s = it->second.get_if<std::string>();
			if (!s) return false;
			outValue = *s;
			return true;
		}

		std::string DefaultSliceName(const std::filesystem::path& sourcePath, uint64_t sliceId)
		{
			if (!sourcePath.empty())
			{
				const auto stem = Engine::Unicode::WideToUtf8(sourcePath.stem().wstring());
				if (!stem.empty()) return stem;
			}
			return "Slice_" + std::to_string(sliceId);
		}
	}

	void TextureArrayBuilder::SyncNextSliceId(TextureArrayManifest& manifest)
	{
		uint64_t nextId = (std::max<uint64_t>)(1, manifest.NextSliceId);
		for (const auto& slice : manifest.Slices)
		{
			if (slice.SliceId >= nextId)
				nextId = slice.SliceId + 1;
		}
		manifest.NextSliceId = nextId;
	}

	uint64_t TextureArrayBuilder::AddSlice(TextureArrayManifest& manifest, const std::filesystem::path& sourcePath, std::string name)
	{
		SyncNextSliceId(manifest);
		const uint64_t sliceId = manifest.NextSliceId++;
		TextureArraySlice slice;
		slice.SliceId = sliceId;
		slice.SourcePath = sourcePath;
		slice.Name = name.empty() ? DefaultSliceName(sourcePath, sliceId) : std::move(name);
		manifest.Slices.push_back(std::move(slice));
		return sliceId;
	}

	bool TextureArrayBuilder::RemoveSliceById(TextureArrayManifest& manifest, uint64_t sliceId)
	{
		const auto it = std::find_if(manifest.Slices.begin(), manifest.Slices.end(),
			[sliceId](const TextureArraySlice& slice) { return slice.SliceId == sliceId; });
		if (it == manifest.Slices.end()) return false;
		manifest.Slices.erase(it);
		return true;
	}

	bool TextureArrayBuilder::RemoveSliceAt(TextureArrayManifest& manifest, size_t index)
	{
		if (index >= manifest.Slices.size()) return false;
		manifest.Slices.erase(manifest.Slices.begin() + static_cast<ptrdiff_t>(index));
		return true;
	}

	bool TextureArrayBuilder::MoveSlice(TextureArrayManifest& manifest, size_t fromIndex, size_t toIndex)
	{
		if (fromIndex >= manifest.Slices.size() || toIndex >= manifest.Slices.size()) return false;
		if (fromIndex == toIndex) return true;
		auto slice = std::move(manifest.Slices[fromIndex]);
		if (fromIndex < toIndex)
		{
			for (size_t i = fromIndex; i < toIndex; ++i)
				manifest.Slices[i] = std::move(manifest.Slices[i + 1]);
		}
		else
		{
			for (size_t i = fromIndex; i > toIndex; --i)
				manifest.Slices[i] = std::move(manifest.Slices[i - 1]);
		}
		manifest.Slices[toIndex] = std::move(slice);
		return true;
	}

	bool TextureArrayBuilder::IsSupportedSourceExtension(const std::filesystem::path& path)
	{
		const auto ext = Engine::ToLowerStr(Engine::Unicode::WideToUtf8(path.extension().wstring()));
		return ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".bmp" || ext == ".tga";
	}

	bool TextureArrayBuilder::IsManifestPath(const std::filesystem::path& path)
	{
		const auto name = Engine::ToLowerStr(Engine::Unicode::WideToUtf8(path.filename().wstring()));
		return name.ends_with(TextureArrayManifest::FileExtension);
	}

	TextureArrayImageProbe TextureArrayBuilder::ProbeImageFile(const std::filesystem::path& path)
	{
		TextureArrayImageProbe probe;
		if (path.empty()) return probe;
		std::error_code error;
		if (!std::filesystem::is_regular_file(path, error) || error) return probe;
		probe.Exists = true;
		uint32_t width = 0;
		uint32_t height = 0;
		if (Engine::Texture::ReadImageSize(path, width, height) && width > 0 && height > 0)
		{
			probe.Readable = true;
			probe.Width = width;
			probe.Height = height;
		}
		return probe;
	}

	std::vector<TextureArrayDiagnostic> TextureArrayBuilder::Validate(const TextureArrayManifest& manifest)
	{
		std::vector<TextureArrayDiagnostic> diagnostics;
		const bool hasTargetSize = manifest.TargetWidth > 0 && manifest.TargetHeight > 0;
		if (!hasTargetSize)
		{
			diagnostics.push_back({ ETextureArrayDiagnosticSeverity::Error, ETextureArrayDiagnosticCode::InvalidTargetSize,
				-1, 0, manifest.TargetWidth, manifest.TargetHeight, "Target width and height must be greater than zero." });
		}
		if (manifest.Slices.empty())
		{
			diagnostics.push_back({ ETextureArrayDiagnosticSeverity::Error, ETextureArrayDiagnosticCode::EmptySlices,
				-1, 0, 0, 0, "Texture2DArray manifest has no slices." });
			return diagnostics;
		}

		std::unordered_set<uint64_t> seenIds;
		for (size_t i = 0; i < manifest.Slices.size(); ++i)
		{
			const auto& slice = manifest.Slices[i];
			const int index = static_cast<int>(i);
			if (slice.SliceId == 0 || !seenIds.insert(slice.SliceId).second)
			{
				diagnostics.push_back({ ETextureArrayDiagnosticSeverity::Error, ETextureArrayDiagnosticCode::DuplicateSliceId,
					index, slice.SliceId, 0, 0, "Slice ID is missing or duplicated: " + std::to_string(slice.SliceId) });
			}
			if (slice.SourcePath.empty())
			{
				diagnostics.push_back({ ETextureArrayDiagnosticSeverity::Error, ETextureArrayDiagnosticCode::EmptyPath,
					index, slice.SliceId, 0, 0, "Slice source path is empty." });
				continue;
			}
			if (!IsSupportedSourceExtension(slice.SourcePath))
			{
				diagnostics.push_back({ ETextureArrayDiagnosticSeverity::Error, ETextureArrayDiagnosticCode::UnsupportedFormat,
					index, slice.SliceId, 0, 0, "Unsupported image format for slice: " + slice.Name });
				continue;
			}
			const auto probe = ProbeImageFile(slice.SourcePath);
			if (!probe.Exists)
			{
				diagnostics.push_back({ ETextureArrayDiagnosticSeverity::Error, ETextureArrayDiagnosticCode::MissingFile,
					index, slice.SliceId, 0, 0, "Source file does not exist: " + Engine::Unicode::WideToUtf8(slice.SourcePath.wstring()) });
				continue;
			}
			if (!probe.Readable)
			{
				diagnostics.push_back({ ETextureArrayDiagnosticSeverity::Error, ETextureArrayDiagnosticCode::UnreadableDimensions,
					index, slice.SliceId, 0, 0, "Failed to read image dimensions: " + Engine::Unicode::WideToUtf8(slice.SourcePath.wstring()) });
				continue;
			}
			if (hasTargetSize && (probe.Width != manifest.TargetWidth || probe.Height != manifest.TargetHeight))
			{
				const bool resize = manifest.ResizePolicy == ETextureArrayResizePolicy::ResizeToTarget;
				const auto message = (resize ? "Slice will be resized from " : "Slice size mismatch: ") +
					std::to_string(probe.Width) + "x" + std::to_string(probe.Height) +
					" vs target " + std::to_string(manifest.TargetWidth) + "x" + std::to_string(manifest.TargetHeight);
				diagnostics.push_back({
					resize ? ETextureArrayDiagnosticSeverity::Warning : ETextureArrayDiagnosticSeverity::Error,
					resize ? ETextureArrayDiagnosticCode::WillResize : ETextureArrayDiagnosticCode::SizeMismatch,
					index, slice.SliceId, probe.Width, probe.Height, message });
			}
		}
		return diagnostics;
	}

	bool TextureArrayBuilder::HasErrors(const std::vector<TextureArrayDiagnostic>& diagnostics)
	{
		return std::any_of(diagnostics.begin(), diagnostics.end(),
			[](const TextureArrayDiagnostic& d) { return d.Severity == ETextureArrayDiagnosticSeverity::Error; });
	}

	TextureArrayIoResult TextureArrayBuilder::SerializeToJson(const TextureArrayManifest& manifest, std::string& outJson)
	{
		if (manifest.SchemaVersion != TextureArrayManifest::CurrentSchemaVersion)
			return { false, "Unsupported Texture2DArray manifest schema version." };

		uint64_t nextSliceId = (std::max<uint64_t>)(1, manifest.NextSliceId);
		for (const auto& slice : manifest.Slices)
			if (slice.SliceId >= nextSliceId) nextSliceId = slice.SliceId + 1;

		TextureArrayJsonNode root;
		root.data = TextureArrayJsonNode::object_t{};
		auto& rootObj = root.get_object();
		rootObj["SchemaVersion"].data = static_cast<uint64_t>(manifest.SchemaVersion);
		rootObj["TargetWidth"].data = static_cast<uint64_t>(manifest.TargetWidth);
		rootObj["TargetHeight"].data = static_cast<uint64_t>(manifest.TargetHeight);
		rootObj["ColorSpace"].data = std::string(ColorSpaceToString(manifest.ColorSpace));
		rootObj["ResizePolicy"].data = std::string(ResizePolicyToString(manifest.ResizePolicy));
		rootObj["NextSliceId"].data = nextSliceId;

		TextureArrayJsonNode::array_t slicesArray;
		slicesArray.reserve(manifest.Slices.size());
		for (const auto& slice : manifest.Slices)
		{
			TextureArrayJsonNode entry;
			entry.data = TextureArrayJsonNode::object_t{};
			auto& entryObj = entry.get_object();
			entryObj["SliceId"].data = slice.SliceId;
			entryObj["Name"].data = slice.Name;
			entryObj["SourcePath"].data = Engine::Unicode::WideToUtf8(slice.SourcePath.generic_wstring());
			slicesArray.push_back(std::move(entry));
		}
		rootObj["Slices"].data = std::move(slicesArray);

		std::string compact;
		if (glz::write_json(root, compact))
			return { false, "Failed to encode Texture2DArray manifest JSON." };

		archive::JsonArchive formatter;
		if (!formatter.Parse(compact) || !formatter.ToJson(outJson))
			return { false, "Failed to format Texture2DArray manifest JSON." };

		return { true, {} };
	}

	TextureArrayIoResult TextureArrayBuilder::DeserializeFromJson(std::string_view json, TextureArrayManifest& outManifest)
	{
		constexpr std::string_view kUtf8Bom{ "\xEF\xBB\xBF", 3 };
		if (json.starts_with(kUtf8Bom))
			json.remove_prefix(kUtf8Bom.size());

		std::string text(json);
		if (text.empty() || glz::validate_json(text))
			return { false, "Invalid Texture2DArray manifest JSON." };

		TextureArrayJsonNode root;
		if (glz::read_json(root, text) || !root.is_object())
			return { false, "Texture2DArray manifest root must be a JSON object." };

		const auto& rootObj = root.get_object();
		uint64_t schemaVersion = 0;
		if (!TryReadTextureArrayUint64(rootObj, "SchemaVersion", schemaVersion))
			return { false, "Missing or invalid SchemaVersion." };
		if (schemaVersion != TextureArrayManifest::CurrentSchemaVersion)
			return { false, "Unsupported Texture2DArray manifest SchemaVersion: " + std::to_string(schemaVersion) };

		uint64_t targetWidth = 0;
		uint64_t targetHeight = 0;
		if (!TryReadTextureArrayUint64(rootObj, "TargetWidth", targetWidth) || !TryReadTextureArrayUint64(rootObj, "TargetHeight", targetHeight) ||
			targetWidth > (std::numeric_limits<uint32_t>::max)() || targetHeight > (std::numeric_limits<uint32_t>::max)())
			return { false, "Missing or invalid target dimensions." };

		std::string colorSpaceText;
		ETextureArrayColorSpace colorSpace = ETextureArrayColorSpace::SRGB;
		if (!TryReadTextureArrayString(rootObj, "ColorSpace", colorSpaceText) || !TryParseColorSpace(colorSpaceText, colorSpace))
			return { false, "Missing or invalid ColorSpace." };

		std::string resizePolicyText;
		ETextureArrayResizePolicy resizePolicy = ETextureArrayResizePolicy::ValidateMatch;
		if (!TryReadTextureArrayString(rootObj, "ResizePolicy", resizePolicyText) || !TryParseResizePolicy(resizePolicyText, resizePolicy))
			return { false, "Missing or invalid ResizePolicy." };

		uint64_t nextSliceId = 1;
		if (rootObj.contains("NextSliceId") && !TryReadTextureArrayUint64(rootObj, "NextSliceId", nextSliceId))
			return { false, "Invalid NextSliceId." };

		const auto slicesIt = rootObj.find("Slices");
		if (slicesIt == rootObj.end())
			return { false, "Missing Slices array." };
		const auto* slicesArray = slicesIt->second.get_if<TextureArrayJsonNode::array_t>();
		if (!slicesArray)
			return { false, "Slices must be a JSON array." };

		TextureArrayManifest parsed;
		parsed.SchemaVersion = static_cast<uint32_t>(schemaVersion);
		parsed.TargetWidth = static_cast<uint32_t>(targetWidth);
		parsed.TargetHeight = static_cast<uint32_t>(targetHeight);
		parsed.ColorSpace = colorSpace;
		parsed.ResizePolicy = resizePolicy;
		parsed.NextSliceId = nextSliceId;
		parsed.Slices.reserve(slicesArray->size());

		for (const auto& item : *slicesArray)
		{
			const auto* sliceObj = item.get_if<TextureArrayJsonNode::object_t>();
			if (!sliceObj) return { false, "Each slice entry must be a JSON object." };
			uint64_t sliceId = 0;
			std::string name;
			std::string sourcePathUtf8;
			if (!TryReadTextureArrayUint64(*sliceObj, "SliceId", sliceId) ||
				!TryReadTextureArrayString(*sliceObj, "Name", name) ||
				!TryReadTextureArrayString(*sliceObj, "SourcePath", sourcePathUtf8))
				return { false, "Slice entry is missing SliceId, Name, or SourcePath." };
			parsed.Slices.push_back({ sliceId, std::move(name), Engine::Utf8ToPath(sourcePathUtf8) });
		}

		SyncNextSliceId(parsed);
		outManifest = std::move(parsed);
		return { true, {} };
	}

	TextureArrayIoResult TextureArrayBuilder::SaveManifest(const std::filesystem::path& path, const TextureArrayManifest& manifest)
	{
		if (path.empty()) return { false, "Manifest path is empty." };
		std::string json;
		if (const auto serialized = SerializeToJson(manifest, json); !serialized) return serialized;

		std::error_code error;
		if (path.has_parent_path())
		{
			std::filesystem::create_directories(path.parent_path(), error);
			if (error) return { false, "Could not create manifest directory: " + error.message() };
		}

		std::ofstream file(path, std::ios::binary | std::ios::trunc);
		if (!file.is_open()) return { false, "Could not open manifest file for writing." };
		file.write(json.data(), static_cast<std::streamsize>(json.size()));
		if (!file.good()) return { false, "Failed while writing manifest file." };
		return { true, {} };
	}

	TextureArrayIoResult TextureArrayBuilder::LoadManifest(const std::filesystem::path& path, TextureArrayManifest& outManifest)
	{
		if (path.empty()) return { false, "Manifest path is empty." };
		std::error_code error;
		if (!std::filesystem::is_regular_file(path, error) || error)
			return { false, "Manifest file does not exist." };

		std::ifstream file(path, std::ios::binary);
		if (!file.is_open()) return { false, "Could not open manifest file for reading." };
		const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
		if (text.empty()) return { false, "Manifest file is empty." };
		return DeserializeFromJson(text, outManifest);
	}
}
