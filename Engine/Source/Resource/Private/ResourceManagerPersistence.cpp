#include "ResourceManager.h"
#include "BinaryDDC.h"
#include "ResourceBundlePath.h"
#include "PakArchive.h"
#include "PlatformPath.h"
#include <archive/ArchiveValue.h>
#include <archive/BeveArchive.h>
#include <archive/JsonArchive.h>
#include <glaze/glaze.hpp>
#include <fstream>
#include <iterator>

namespace
{
	Engine::EPakPayloadFormat ResolveResourceArchiveFormat(Engine::PakMountManager& mounts, const std::filesystem::path& path)
	{
		using Format = Engine::EPakPayloadFormat;
		if (mounts.GetMountedPakCount() > 0)
		{
			const auto uri = Engine::PakMountManager::ToPakUri(path);
			if (const auto* entry = uri.empty() ? nullptr : mounts.FindEntry(uri))
			{
				if (entry->PayloadFormat == Format::Json || entry->PayloadFormat == Format::Beve)
					return entry->PayloadFormat;
			}
		}

		const auto extension = Engine::ToLowerWStr(path.extension().wstring());
		// .bamvfx는 일반 .bam* 규칙보다 먼저 JSON으로 판정한다.
		if (extension == L".json" || extension == L".spriteanim" || extension == L".actiontimeline" ||
			extension == L".effect" || extension == L".bamvfx" || extension == L".vfx")
			return Format::Json;
		if (extension == L".beve" || extension.starts_with(L".bam"))
			return Format::Beve;
		return Format::Raw;
	}

	bool ContainsBundleReference(const archive::detail::ArchiveValue& value)
	{
		using Value = archive::detail::ArchiveValue;
		if (const auto* object = value.get_if<Value::object_t>())
		{
			if (object->contains("BundleReference"))
				return true;
			for (const auto& field : *object)
				if (ContainsBundleReference(field.second))
					return true;
		}
		else if (const auto* array = value.get_if<Value::array_t>())
		{
			for (const auto& child : *array)
				if (ContainsBundleReference(child))
					return true;
		}
		return false;
	}

	Engine::EResult CheckResourceSaveTarget(const std::filesystem::path& path)
	{
		namespace fs = std::filesystem;
		std::error_code error;
		const auto status = fs::symlink_status(path, error);
		if (error == std::errc::no_such_file_or_directory || (!error && !fs::exists(status)))
			return Engine::EResult::Success;
		if (error || !fs::is_regular_file(status))
		{
			ENGINE_LOG_ERROR("Resource save target cannot be inspected: path=\"{}\", system={}",
				Engine::Unicode::WideToUtf8(path.wstring()), error.message());
			return Engine::EResult::Fail;
		}

		std::ifstream file(path, std::ios::binary);
		if (!file)
		{
			ENGINE_LOG_ERROR("Resource save target cannot be read: path=\"{}\"", Engine::Unicode::WideToUtf8(path.wstring()));
			return Engine::EResult::Fail;
		}
		std::string bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
		if (file.bad())
		{
			ENGINE_LOG_ERROR("Resource save target read failed: path=\"{}\"", Engine::Unicode::WideToUtf8(path.wstring()));
			return Engine::EResult::Fail;
		}
		// GetTempFileNameW 등으로 막 생성된 0바이트 임시/스테이징 파일에는 번들 참조가 존재할 수 없으므로 덮어쓰기를 허용한다.
		if (bytes.empty())
			return Engine::EResult::Success;

		archive::detail::ArchiveValue document;
		constexpr std::string_view bom{ "\xEF\xBB\xBF", 3 };
		std::string_view text(bytes);
		if (text.starts_with(bom)) text.remove_prefix(bom.size());
		const auto first = text.find_first_not_of(" \t\r\n");
		bool decoded = false;
		if (first != std::string_view::npos && text[first] == '{')
		{
			const std::string jsonText(text);
			decoded = !glz::validate_json(jsonText) && !glz::read_json(document, jsonText) && document.is_object();
		}
		if (!decoded)
		{
			archive::detail::ArchiveValue binary;
			const auto beve = glz::read_beve(binary, bytes);
			decoded = !beve && beve.count == bytes.size() && binary.is_object();
			if (decoded) document = std::move(binary);
		}
		if (!decoded)
		{
			ENGINE_LOG_ERROR("Resource save target is not a readable archive: path=\"{}\"",
				Engine::Unicode::WideToUtf8(path.wstring()));
			return Engine::EResult::Fail;
		}
		if (ContainsBundleReference(document))
		{
			ENGINE_LOG_ERROR("Resource save rejected: target contains bundle references, path=\"{}\"",
				Engine::Unicode::WideToUtf8(path.wstring()));
			return Engine::EResult::NotImplemented;
		}
		return Engine::EResult::Success;
	}

	template<typename Archive>
	Engine::EResult SaveResourceArchive(Engine::Resource* resource, const std::wstring& filePath,
		const std::filesystem::path& bundleRoot, const char* formatName)
	{
		if (!resource || filePath.empty())
			return Engine::EResult::InvalidArgument;
		if (Engine::PlatformPath::IsReadOnlyTarget(filePath))
		{
			ENGINE_LOG_ERROR("Resource save failed: target is read-only (Engine:// or system directory), path=\"{}\"", Engine::Unicode::WideToUtf8(filePath));
			return Engine::EResult::AccessDenied;
		}
		std::filesystem::path targetPath = Engine::PlatformPath::ResolveUri(filePath);
		if (!bundleRoot.empty() && !Engine::GetResourceBundleRootDepth(bundleRoot, targetPath))
		{
			ENGINE_LOG_ERROR("Resource save failed: invalid bundle root, path=\"{}\", root=\"{}\"",
				Engine::Unicode::WideToUtf8(targetPath.wstring()), Engine::Unicode::WideToUtf8(bundleRoot.wstring()));
			return Engine::EResult::InvalidArgument;
		}
		if (resource->HasBundleReferences())
		{
			ENGINE_LOG_ERROR("Resource save rejected: preserving bundle reference kinds is not supported yet, path=\"{}\"",
				Engine::Unicode::WideToUtf8(filePath));
			return Engine::EResult::NotImplemented;
		}
		const auto targetCheck = CheckResourceSaveTarget(targetPath);
		if (targetCheck != Engine::EResult::Success)
			return targetCheck;
		if (targetPath.has_parent_path())
		{
			std::error_code ec;
			std::filesystem::create_directories(targetPath.parent_path(), ec);
		}
		Archive ar;
		bool hasBundleReferences = false;
		Engine::ResourceArchiveContext context{ targetPath, {}, bundleRoot, &hasBundleReferences };
		ar.SetWriteContext(&context);
		auto result = resource->WriteArchive(ar);
		if (result)
			result = ar.SaveToFile(targetPath);
		if (!result)
		{
			ENGINE_LOG_ERROR("{} resource save failed: code={}, field={}, path={}", formatName,
				static_cast<int>(result.Code), result.Field, Engine::Unicode::WideToUtf8(filePath));
			return result.Code == archive::ArchiveErrorCode::UnsupportedType
				? Engine::EResult::NotImplemented : Engine::EResult::Fail;
		}
		if (hasBundleReferences)
			resource->MarkBundleReferences();
		return Engine::EResult::Success;
	}
}

BEGIN(Engine)

std::optional<Handle> ResourceManager::TryLoadArchive(const wstring& key, const wstring& path, Resource* (*createEmpty)())
{
	const auto filePath = PlatformPath::ResolveUri(path);
	auto& mounts = PakMountManager::Get();
	const auto load = [&](archive::IArchive& ar) -> Handle
	{
		const auto fail = [&](const char* stage) -> Handle
		{
			ENGINE_LOG_ERROR("Resource load failed: stage={}, key=\"{}\", path=\"{}\"",
				stage, Unicode::WideToUtf8(key), Unicode::WideToUtf8(path));
			return {};
		};

		auto result = mounts.LoadArchiveWithFallback(ar, filePath);
		if (!result)
			return fail("archive file read");

		Resource* resource = createEmpty();
		if (!resource)
			return fail("archive resource creation");

		bool hasBundleReferences = false;
		ResourceArchiveContext context{ filePath, {}, {}, &hasBundleReferences };
		ar.SetReadContext(&context);
		result = resource->ReadArchive(ar);
		if (!result)
		{
			ENGINE_LOG_ERROR("Resource archive read failed: code={}, field={}", static_cast<int>(result.Code), result.Field);
			DestroyUnregisteredResource(resource);
			return fail("archive resource deserialization");
		}

		if (hasBundleReferences)
			resource->MarkBundleReferences();
		resource->SetPath(path);
		return AddResourceInternal(key, resource);
	};

	const auto format = ResolveResourceArchiveFormat(mounts, filePath);
	if (format == EPakPayloadFormat::Raw)
		return std::nullopt;

	if (format == EPakPayloadFormat::Json)
	{
		if (BinaryDDC::Get().IsEnabled())
		{
			const auto fail = [&](const char* stage) -> Handle
			{
				ENGINE_LOG_ERROR("Resource load failed: stage={}, key=\"{}\", path=\"{}\"",
					stage, Unicode::WideToUtf8(key), Unicode::WideToUtf8(path));
				return {};
			};

			std::vector<uint8_t> rawBytes;
			if (mounts.ReadBytesWithFallback(filePath, rawBytes) != EResult::Success)
				return fail("archive file read");

			archive::BeveArchive beve;
			const std::string pakUri = PakMountManager::ToPakUri(filePath);
			const std::string ddcUri = !pakUri.empty()
				? pakUri
				: Unicode::WideToUtf8(key.empty() ? filePath.generic_wstring() : key);
			auto result = BinaryDDC::Get().LoadJsonBytesAsBeveCached(ddcUri, "ResourceArchive", rawBytes, beve);
			if (!result)
				return fail("archive file read");

			Resource* resource = createEmpty();
			if (!resource)
				return fail("archive resource creation");

			bool hasBundleReferences = false;
			ResourceArchiveContext context{ filePath, {}, {}, &hasBundleReferences };
			beve.SetReadContext(&context);
			result = resource->ReadArchive(beve);
			if (!result)
			{
				ENGINE_LOG_ERROR("Resource archive read failed: code={}, field={}", static_cast<int>(result.Code), result.Field);
				DestroyUnregisteredResource(resource);
				return fail("archive resource deserialization");
			}

			if (hasBundleReferences)
				resource->MarkBundleReferences();
			resource->SetPath(path);
			return AddResourceInternal(key, resource);
		}
		archive::JsonArchive ar;
		return load(ar);
	}
	archive::BeveArchive ar;
	return load(ar);
}

EResult ResourceManager::SaveToJsonFile(Resource* resource, const wstring& filePath, const std::filesystem::path& bundleRoot)
{
	return SaveResourceArchive<archive::JsonArchive>(resource, filePath, bundleRoot, "JSON");
}

EResult ResourceManager::SaveToBeveFile(Resource* resource, const wstring& filePath, const std::filesystem::path& bundleRoot)
{
	return SaveResourceArchive<archive::BeveArchive>(resource, filePath, bundleRoot, "BEVE");
}

EResult ResourceManager::SaveToBinaryFile(Resource* resource, const wstring& filePath, const std::filesystem::path& bundleRoot)
{
	return SaveToBeveFile(resource, filePath, bundleRoot);
}

EResult ResourceManager::SaveAllRegisteredResources(bool saveAsBinary)
{
	struct SaveTarget
	{
		Handle ResourceId;
		std::filesystem::path OutPath;
	};

	std::vector<SaveTarget> targets;
	{
		std::shared_lock<std::shared_mutex> lock(m_PoolMutex);
		targets.reserve(m_Resources.size());
		for (size_t index = 0; index < m_Resources.size(); ++index)
		{
			const ResourceSlot& slot = m_Resources[index];
			if (!slot.IsActive || !slot.Instance) continue;
			Resource* res = slot.Instance;
			const std::wstring& key = res->GetKey();
			if (key.empty()) continue;
			std::filesystem::path outPath(key);
			if (saveAsBinary)
			{
				// 기존 .json 제거 후 바이너리 전용 확장자로 치환
				if (outPath.extension() == ".json") outPath.replace_extension();
				outPath += Engine::GetResourceBinaryExtension(res->m_ResourceType);
			}
			else
			{
				if (outPath.extension() != ".json") outPath += L".json";
			}
			targets.push_back({ Handle(static_cast<uint32>(index), slot.Generation), std::move(outPath) });
		}
	}

	uint32 savedCount = 0;
	bool failed = false;
	for (const auto& target : targets)
	{
		ResourceHandle<Resource> ref(target.ResourceId);
		Resource* res = ref.Get();
		if (!res) continue;

		// 부모 디렉터리가 없으면 자동 생성
		if (target.OutPath.has_parent_path())
		{
			std::error_code ec;
			std::filesystem::create_directories(target.OutPath.parent_path(), ec);
		}
		EResult result = saveAsBinary ? SaveToBeveFile(res, target.OutPath.wstring()) : SaveToJsonFile(res, target.OutPath.wstring());
		if (result == EResult::Success)
		{
			savedCount++;
		}
		else
		{
			failed = true;
		}
	}
	if (failed)
		ENGINE_LOG_ERROR("[ResourceManager] Batch save incomplete: {} resources saved (Format: {}).",
			savedCount, saveAsBinary ? "Binary(BEVE)" : "JSON");
	else
		ENGINE_LOG_INFO("[ResourceManager] Batch save completed: {} resources saved (Format: {}).",
			savedCount, saveAsBinary ? "Binary(BEVE)" : "JSON");
	return failed ? EResult::Fail : EResult::Success;
}

Handle ResourceManager::LoadFromJsonFile(const wstring& filePath)
{
	return LoadFile(filePath);
}

Handle ResourceManager::LoadFromBeveFile(const wstring& filePath)
{
	return LoadFile(filePath);
}

Handle ResourceManager::LoadFromBinaryFile(const wstring& filePath)
{
	ENGINE_LOG_WARN("Legacy binary resource loading is unavailable: {}", Engine::Unicode::WideToUtf8(filePath));
	return {};
}

END
