#include "ShaderHotReloadManager.h"
#include "ResourceManager.h"
#include "Shader.h"
#include "Renderer.h"
#include "Logger.h"
#include "LocalizationManager.h"
#include "NotificationManager.h"
#include <windows.h>
#include "PlatformPath.h"
#include "DeferredProfileShaders.h"
#include "Functions.h"

namespace
{
	std::string NormalizePathKey(const std::filesystem::path& path)
	{
		return Engine::ToLowerAscii(path.lexically_normal().generic_string());
	}

	std::vector<std::filesystem::path> ExtractIncludedFiles(
		const std::filesystem::path& shaderFile,
		const std::vector<std::filesystem::path>& extraIncludeDirs)
	{
		std::vector<std::filesystem::path> includes;
		std::ifstream stream(shaderFile);
		if (!stream.is_open()) return includes;

		const std::filesystem::path parentDir = shaderFile.parent_path();
		std::error_code ec;
		std::string line;
		while (std::getline(stream, line))
		{
			const size_t firstNonSpace = line.find_first_not_of(" \t");
			if (firstNonSpace == std::string::npos || line[firstNonSpace] != '#') continue;

			const size_t includePos = line.find("include", firstNonSpace + 1);
			if (includePos == std::string::npos) continue;
			if (line.find_first_not_of(" \t", firstNonSpace + 1) != includePos) continue;

			const size_t firstQuote = line.find('"', includePos + 7);
			if (firstQuote == std::string::npos) continue;
			const size_t secondQuote = line.find('"', firstQuote + 1);
			if (secondQuote == std::string::npos || secondQuote <= firstQuote + 1) continue;

			const std::string relativeInclude = line.substr(firstQuote + 1, secondQuote - firstQuote - 1);
			std::filesystem::path resolved = (parentDir / relativeInclude).lexically_normal();
			if (!std::filesystem::exists(resolved, ec))
			{
				for (const auto& extraDir : extraIncludeDirs)
				{
					const std::filesystem::path candidate = (extraDir / relativeInclude).lexically_normal();
					if (std::filesystem::exists(candidate, ec))
					{
						resolved = candidate;
						break;
					}
				}
			}
			includes.push_back(std::move(resolved));
		}
		return includes;
	}

	bool DependsOnAnyHeader(
		const std::filesystem::path& hlslPath,
		const std::unordered_set<std::string>& modifiedIncludeKeys,
		const std::vector<std::filesystem::path>& extraIncludeDirs)
	{
		std::unordered_set<std::string> visited;
		std::vector<std::filesystem::path> queue = { hlslPath };
		visited.insert(NormalizePathKey(hlslPath));

		while (!queue.empty())
		{
			const std::filesystem::path current = queue.back();
			queue.pop_back();

			for (const std::filesystem::path& incPath : ExtractIncludedFiles(current, extraIncludeDirs))
			{
				const std::string key = NormalizePathKey(incPath);
				if (modifiedIncludeKeys.contains(key)) return true;

				std::error_code ec;
				if (std::filesystem::exists(incPath, ec) && visited.insert(key).second)
				{
					queue.push_back(incPath);
				}
			}
		}
		return false;
	}

	class ShaderFileListener : public efsw::FileWatchListener
	{
	public:
		ShaderFileListener(ShaderHotReloadManager* manager) : m_Manager(manager) {}
		void handleFileAction(efsw::WatchID watchid, const std::string& dir, const std::string& filename,
			efsw::Action action, std::string oldFilename) override
		{
			if (action != efsw::Actions::Modified && action != efsw::Actions::Add && action != efsw::Actions::Moved)
				return;

			try
			{
				const auto fullPath = Engine::Utf8ToPath(dir) / Engine::Utf8ToPath(filename);
				const std::string ext = Engine::ToLowerAscii(fullPath.extension().string());
				if (ext == ".hlsl" || ext == ".slang" || ext == ".hlsli")
				{
					EDITOR_LOG_INFO("[Shader Hot Reload] Detected file change: {} (action: {})",
						fullPath.filename().string(), static_cast<int>(action));
					m_Manager->NotifyFileModified(fullPath);
				}
			}
			catch (const std::exception& error)
			{
				EDITOR_LOG_WARN("[Shader Hot Reload] Ignored file event: {}, {}", filename, error.what());
			}
			catch (...)
			{
				EDITOR_LOG_WARN("[Shader Hot Reload] Ignored file event: {}", filename);
			}
		}
	private:
		ShaderHotReloadManager* m_Manager = nullptr;
	};
}

void ShaderHotReloadManager::RegisterDefaultCandidates()
{
	// 1. 엔진 시스템 빌트인 셰이더 루트 (Engine://Shader -> Engine/Resources/Shader)
	AddWatchPath(L"Engine://Shader");

	// 2. 사용자 프로젝트 애셋 셰이더 루트 (Project://Shader)
	AddWatchPath(L"Project://Shader");

	// 3. 환경 변수 기반 셰이더 경로 등록 (예: BAM_SHADER_PATH="C:/CustomShaders;D:/Plugins/Shader")
	AddWatchPathsFromEnvironment("BAM_SHADER_PATH");

	// 4. 모든 연결된 Git 워크트리의 셰이더 루트 자동 감시 등록 (recursive로 하위 hlsl 등 일괄 감시)
	for (const auto& root : Engine::PlatformPath::GetWorktreeRoots())
	{
		AddWatchPath(root / "Engine/Resources/Shader");
		AddWatchPath(root / "Assets/Shader");
		AddWatchPath(root / "Resources/Shader");
	}
}

#pragma region Constructor&Destrcutor
EResult ShaderHotReloadManager::Initialize(void* arg)
{
	m_FileWatcher = new efsw::FileWatcher();
	m_FileListener = new ShaderFileListener(this);

	RegisterDefaultCandidates();
	CompileStaleProjectShaders();

	m_FileWatcher->watch();
	return EResult::Success;
}

void ShaderHotReloadManager::CompileStaleProjectShaders()
{
	// 엔진 셰이더는 CMake(CompileShaders)가 빌드하지만 프로젝트 셰이더는 빌드 단계가 없다. 핫 리로드는 파일이 바뀔 때만
	// 컴파일하므로, 에디터를 닫은 동안 추가·변경된 Project://Shader/hlsl/*.hlsl을 여기서 Project://Shader/bin에 만든다.
	// 머티리얼은 그 바이너리(예: Project://Shader/bin/dxil/fooVS.cso)를 경로로 참조하고, 패키징은 .cso를 함께 복사한다.
	std::error_code ec;
	const std::filesystem::path projectShaderDir = Engine::PlatformPath::ResolveUri(L"Project://Shader");
	if (projectShaderDir.empty() || !std::filesystem::is_directory(projectShaderDir, ec))
		return;

	const Engine::ERHIType rhiType = Engine::Renderer::IsCreated()
		? Engine::Renderer::Get().GetRHIType()
		: Engine::ERHIType::DirectX12;

	for (const auto& entry : std::filesystem::recursive_directory_iterator(projectShaderDir, ec))
	{
		const std::string ext = Engine::ToLowerAscii(entry.path().extension().string());
		if (!entry.is_regular_file(ec) || (ext != ".hlsl" && ext != ".slang"))
			continue;

		const EShaderType shaderType = Engine::ShaderCompiler::DeduceShaderTypeFromPath(entry.path());
		if (shaderType == EShaderType::Unknown)
			continue;
		if (!Engine::ShaderCompiler::SupportsShaderForRHI(entry.path(), rhiType))
			continue;

		// forceRecompile=false: 바이너리가 소스와 .hlsli보다 새로우면 dxc를 실행하지 않는다(ShaderCompiler::IsUpToDate).
		const Engine::ShaderCompileResult result = Engine::ShaderCompiler::Compile(entry.path(), shaderType, rhiType, "main", false);
		if (!result.Success)
			EDITOR_LOG_ERROR("[Shader Hot Reload] Failed to compile project shader '{}':\n{}", entry.path().filename().string(), result.ErrorMessage);
		else if (Engine::ToLowerAscii(entry.path().stem().string()) == "projectlightingps")
			Engine::InvalidateLightingPixelShader(); // 뷰포트가 이 컴파일보다 먼저 조명 파이프라인을 만들었을 수 있다
	}
}

void ShaderHotReloadManager::OnWatchPathAdded(const std::filesystem::path& resolvedPath)
{
	if (!m_FileWatcher || !m_FileListener) return;

	const auto watchStr = Engine::Unicode::WideToUtf8(resolvedPath.wstring());
	const efsw::WatchID watchId = m_FileWatcher->addWatch(watchStr, m_FileListener, true);
	if (watchId > 0)
	{
		m_WatchIdMap[resolvedPath] = watchId;
		EDITOR_LOG_INFO("[Shader Hot Reload] Watching directory: {}", watchStr);
	}
}

void ShaderHotReloadManager::OnWatchPathRemoved(const std::filesystem::path& resolvedPath)
{
	if (!m_FileWatcher) return;

	auto it = m_WatchIdMap.find(resolvedPath);
	if (it != m_WatchIdMap.end())
	{
		m_FileWatcher->removeWatch(it->second);
		m_WatchIdMap.erase(it);
		EDITOR_LOG_INFO("[Shader Hot Reload] Stopped watching directory: {}", resolvedPath.string());
	}
}

ShaderHotReloadManager* ShaderHotReloadManager::Create()
{
	ShaderHotReloadManager* instance = new ShaderHotReloadManager();
	if (instance->Initialize() != EResult::Success)
	{
		instance->Free();
		delete instance;
		return nullptr;
	}
	return instance;
}

void ShaderHotReloadManager::Free()
{
	if (m_FileWatcher)
	{
		for (const auto& [path, watchId] : m_WatchIdMap)
		{
			if (watchId != 0) m_FileWatcher->removeWatch(watchId);
		}
		m_WatchIdMap.clear();
		delete m_FileWatcher;
		m_FileWatcher = nullptr;
	}
	delete m_FileListener;
	m_FileListener = nullptr;
	__super::Free();
}
#pragma endregion

void ShaderHotReloadManager::Update()
{
	if (m_PendingRecompileAll.exchange(false))
	{
		EDITOR_LOG_INFO("[Shader Hot Reload] Safe tick: Recompiling all shaders...");
		RecompileAll();
		return;
	}

	const auto readyFiles = CollectReadyFiles(std::chrono::milliseconds(300));
	if (readyFiles.empty())
		return;

	std::vector<std::filesystem::path> targetHlslFiles;
	std::unordered_set<std::string> targetHlslKeys;
	std::unordered_set<std::string> modifiedIncludeKeys;
	bool hasHeaderChange = false;

	for (const auto& file : readyFiles)
	{
		const std::string ext = Engine::ToLowerAscii(file.extension().string());
		const std::string key = NormalizePathKey(file);

		if (ext == ".hlsli")
		{
			modifiedIncludeKeys.insert(key);
			hasHeaderChange = true;
		}
		else if (ext == ".hlsl" || ext == ".slang")
		{
			modifiedIncludeKeys.insert(key);
			if (targetHlslKeys.insert(key).second)
				targetHlslFiles.push_back(file);
		}
	}

	if (!modifiedIncludeKeys.empty())
	{
		std::error_code ec;
		std::vector<std::filesystem::path> extraIncludeDirs;
		const std::filesystem::path engineHlslDir = Engine::PlatformPath::ResolveUri(L"Engine://Shader/hlsl");
		if (!engineHlslDir.empty() && std::filesystem::is_directory(engineHlslDir, ec))
			extraIncludeDirs.push_back(engineHlslDir);
		const std::filesystem::path projectHlslDir = Engine::PlatformPath::ResolveUri(L"Project://Shader/hlsl");
		if (!projectHlslDir.empty() && std::filesystem::is_directory(projectHlslDir, ec))
			extraIncludeDirs.push_back(projectHlslDir);

		const size_t initialTargetCount = targetHlslFiles.size();
		for (const auto& watchDir : GetWatchPaths())
		{
			if (!std::filesystem::exists(watchDir, ec)) continue;

			for (const auto& entry : std::filesystem::recursive_directory_iterator(watchDir, ec))
			{
				const std::string entryExt = Engine::ToLowerAscii(entry.path().extension().string());
				if (!entry.is_regular_file(ec) || (entryExt != ".hlsl" && entryExt != ".slang"))
					continue;

				const std::string hlslKey = NormalizePathKey(entry.path());
				if (targetHlslKeys.contains(hlslKey)) continue;

				if (DependsOnAnyHeader(entry.path(), modifiedIncludeKeys, extraIncludeDirs))
				{
					targetHlslKeys.insert(hlslKey);
					targetHlslFiles.push_back(entry.path());
				}
			}
		}
		if (hasHeaderChange || targetHlslFiles.size() > initialTargetCount)
		{
			EDITOR_LOG_INFO("[Shader Hot Reload] Shared shader/header modified. Recompiling {} affected shader(s)...", targetHlslFiles.size());
		}
	}

	for (const auto& file : targetHlslFiles)
	{
		ProcessModifiedFile(file);
	}
}

void ShaderHotReloadManager::ProcessModifiedFile(const std::filesystem::path& hlslPath)
{
	const EShaderType shaderType = Engine::ShaderCompiler::DeduceShaderTypeFromPath(hlslPath);
	if (shaderType == EShaderType::Unknown) return;

	const Engine::ERHIType rhiType = Engine::Renderer::IsCreated()
		? Engine::Renderer::Get().GetRHIType()
		: Engine::ERHIType::DirectX12;

	// 현재 RHI 백엔드에서 지원하지 않는 셰이더(예: SDLGPU/WebGPU의 RTCS)는 공용 헤더 변경에도 재컴파일 오류를 내지 않는다.
	if (!Engine::ShaderCompiler::SupportsShaderForRHI(hlslPath, rhiType))
		return;

	const Engine::ShaderCompileResult result = Engine::ShaderCompiler::Compile(
		hlslPath, shaderType, rhiType, "main", true);
	if (!result.Success)
	{
		EDITOR_LOG_ERROR("[Shader Hot Reload] Failed to compile '{}':\n{}",
			hlslPath.filename().string(), result.ErrorMessage);
		const auto& localization = Engine::LocalizationManager::Get();
		NotificationManager::Get().AddNotification(
			LOCAL("Notification.ShaderCompileError"),
			hlslPath.filename().string() + ":\n" + localization.TranslateLogMessage(result.ErrorMessage, localization.GetCurrentLanguage()),
			ELogLevel::Error, 8.0f);
		return;
	}

	Engine::ResourceManager& rm = Engine::ResourceManager::Get();
	auto shaderHandles = rm.GetResourceHandles<Engine::Shader>();

	std::string targetStem = hlslPath.stem().string();
	for (char& c : targetStem) c = static_cast<char>(tolower(c));

	bool reloadedAny = false;
	for (const auto& handle : shaderHandles)
	{
		Engine::Shader* shader = static_cast<Engine::Shader*>(rm.GetResource(handle));
		if (!shader) continue;

		std::filesystem::path resKeyPath = shader->GetKey();
		std::filesystem::path resFilePath = rhiType == Engine::ERHIType::DirectX12
			? shader->GetDxilPath()
			: (rhiType == Engine::ERHIType::WebGPU ? shader->GetWgslPath() : shader->GetSpirvPath());

		std::string keyStem = resKeyPath.stem().string();
		for (char& c : keyStem) c = static_cast<char>(tolower(c));

		std::string fileStem = resFilePath.stem().string();
		for (char& c : fileStem) c = static_cast<char>(tolower(c));

		// 현재 백엔드의 바이너리 파일명을 우선 사용한다.
		const bool isMatch = !fileStem.empty()
			? (fileStem == targetStem)
			: (keyStem == targetStem);

		if (isMatch)
		{
			if (IsSuccess(shader->UpdateBytecode(result.Bytecode)))
			{
				reloadedAny = true;
				EDITOR_LOG_INFO("[Shader Hot Reload] Hot-swapped: {} (Key: {}, {} bytes)",
					hlslPath.filename().string(), Engine::Unicode::WideToUtf8(shader->GetKey()), result.Bytecode.size());
			}
			else
			{
				EDITOR_LOG_ERROR("[Shader Hot Reload] Failed to update bytecode for shader '{}'",
					Engine::Unicode::WideToUtf8(shader->GetKey()));
			}
		}
	}

	if (reloadedAny)
	{
		NotificationManager::Get().AddNotification(
			LOCAL("Notification.ShaderHotReloaded"),
			LOCAL_FMT("Notification.ReloadedFile", hlslPath.filename().string()),
			ELogLevel::Info, 3.0f);
	}
	else
	{
		ShaderDesc desc;
		const std::wstring stemW = hlslPath.stem().wstring();
		const std::filesystem::path binRoot = result.OutputPath.empty()
			? (hlslPath.parent_path().parent_path() / L"bin")
			: result.OutputPath.parent_path().parent_path();
		desc.Key = Engine::PlatformPath::ToVirtualUri(hlslPath);
		if (desc.Key.empty())
		{
			desc.Key = L"Engine://Shader/" + stemW;
		}
		desc.shaderType = shaderType;
		desc.dxilPath = (binRoot / L"dxil" / (stemW + L".cso")).wstring();
		desc.spirvPath = (binRoot / L"spirv" / (stemW + L".spv")).wstring();
		desc.wgslPath = (binRoot / L"wgsl" / (stemW + L".wgsl")).wstring();
		if (rhiType == Engine::ERHIType::DirectX12)
		{
			desc.dxilPath = result.OutputPath.wstring();
		}
		else if (rhiType == Engine::ERHIType::WebGPU)
		{
			desc.wgslPath = result.OutputPath.wstring();
		}
		else
		{
			desc.spirvPath = result.OutputPath.wstring();
		}
		desc.Path = result.OutputPath.wstring();
		auto newHandle = rm.LoadResource<Engine::Shader>(&desc);
		if (newHandle.IsValid())
		{
			if (targetStem == "projectlightingps")
				Engine::InvalidateLightingPixelShader(); // 실행 중에 처음 만든 프로젝트 조명 셰이더
			EDITOR_LOG_INFO("[Shader Hot Reload] Compiled and registered new shader: {} (Key: {}, {} bytes)",
				hlslPath.filename().string(), Engine::Unicode::WideToUtf8(desc.Key), result.Bytecode.size());
			NotificationManager::Get().AddNotification(
				LOCAL("Notification.ShaderHotReloaded"),
				LOCAL_FMT("Notification.ReloadedFile", hlslPath.filename().string()),
				ELogLevel::Info, 3.0f);
		}
	}
}

void ShaderHotReloadManager::RecompileAll()
{
	std::error_code ec;
	for (const auto& dir : GetWatchPaths())
	{
		if (!std::filesystem::exists(dir, ec)) continue;

		for (const auto& entry : std::filesystem::recursive_directory_iterator(dir, ec))
		{
			const std::string ext = Engine::ToLowerAscii(entry.path().extension().string());
			if (entry.is_regular_file(ec) && (ext == ".hlsl" || ext == ".slang"))
			{
				ProcessModifiedFile(entry.path());
			}
		}
	}
}
