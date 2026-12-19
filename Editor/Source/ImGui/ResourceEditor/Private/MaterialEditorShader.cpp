#include "MaterialEditor.h"
#include "AssetCache.h"
#include "IconsFontAwesome7.h"
#include "GraphMessageLocalization.h"
#include "ShaderGraphCompiler.h"
#include "LocalizationManager.h"
#include <imgui_stdlib.h>
#include "GraphShaderPreview.h"
#include "ImGuiManager.h"
#include "PlatformPath.h"
#include "Renderer.h"
#include "ResourceManager.h"
#include "RenderPass.h"
#include "Mesh.h"
#include "Texture.h"
#include "Shader.h"
#include "SamplerManager.h"
#include "Logger.h"
#include "MaterialInstance.h"
#include "NotificationManager.h"
#include <fmt/format.h>
#include <fstream>
#include <chrono>
#include <algorithm>

namespace
{
	namespace
	{
		std::string LocalizeShaderCompilerOutput(std::string_view message)
		{
			const auto& localization = Engine::LocalizationManager::Get();
			return localization.TranslateLogMessage(message, localization.GetCurrentLanguage());
		}

		std::filesystem::path ReserveMaterialShaderDirectory()
		{
			namespace fs = std::filesystem;
			const auto root = Engine::PlatformPath::ResolveProjectRelative("Temp/MaterialShader");
			fs::create_directories(root);

			const auto stamp = std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
			for (unsigned attempt = 0; attempt < 64; ++attempt)
			{
				const auto directory = root / (stamp + "-" + std::to_string(attempt));
				std::error_code error;

				if (fs::create_directory(directory, error))
				{
					const auto hlslDirectory = directory / "hlsl";
					fs::create_directory(hlslDirectory);
					// PS용 shading_flags.hlsli 복사
					fs::copy_file(Engine::PlatformPath::ResolveUri(L"Engine://Shader/hlsl/shading_flags.hlsli"),
						hlslDirectory / "shading_flags.hlsli", fs::copy_options::overwrite_existing);
					// VS용 common.hlsli 복사
					fs::copy_file(Engine::PlatformPath::ResolveUri(L"Engine://Shader/hlsl/common.hlsli"),
						hlslDirectory / "common.hlsli", fs::copy_options::overwrite_existing);
					return hlslDirectory;
				}

				if (error && error != std::errc::file_exists)
					throw fs::filesystem_error("create_directory", directory, error);
			}

			throw fs::filesystem_error("create_directory", root, std::make_error_code(std::errc::file_exists));
		}
	}
}

namespace Editor
{
	bool MaterialEditor::SupportsGraphPass(Engine::ERenderPassType pass)
	{
		return pass == Engine::ERenderPassType::Geometry || pass == Engine::ERenderPassType::ForwardTransparent ||
			pass == Engine::ERenderPassType::PostProcess;
	}

	bool MaterialEditor::IsTerrainDomain() const
	{
		return m_Material && m_Material->GetDomain() == Engine::EMaterialDomain::Terrain;
	}

	Engine::ResourceHandle<Engine::Shader> MaterialEditor::GetTerrainVertexShader()
	{
		// 엔진 지형 머티리얼(TerrainMaterial.bammat.json)과 같은 셰이더 파일. 이름이 VS로 끝나 정점 셰이더로 읽힌다.
		// DirectX12 바이너리만 있으므로 다른 RHI에서는 지형 그래프 머티리얼을 쓸 수 없다.
		auto& rm = Engine::ResourceManager::Get();
		auto handle = rm.GetResourceHandle<Engine::Shader>(L"Resources/Shader/TerrainVS");
		if (!handle.Get()) handle = Engine::ResourceHandle<Engine::Shader>(rm.LoadFile(L"Engine://Shader/bin/dxil/terrainVS.cso"));
		return handle;
	}

	bool MaterialEditor::IsDecalDomain() const
	{
		return m_Material && m_Material->GetDomain() == Engine::EMaterialDomain::Decal;
	}

	Engine::ResourceHandle<Engine::Shader> MaterialEditor::GetDecalVertexShader()
	{
		// DeferredSceneRenderer 데칼 패스와 같은 셰이더. 데칼 패스는 자기 정점 셰이더를 쓰므로 머티리얼 바인딩용이다.
		auto& rm = Engine::ResourceManager::Get();
		auto handle = rm.GetResourceHandle<Engine::Shader>(L"Resources/Shader/DecalVS");
		if (!handle.Get()) handle = Engine::ResourceHandle<Engine::Shader>(rm.LoadFile(L"Engine://Shader/bin/dxil/decalVS.cso"));
		return handle;
	}

	bool MaterialEditor::IsPostProcessDomain() const
	{
		return m_Material && m_Material->GetDomain() == Engine::EMaterialDomain::PostProcess;
	}

	bool MaterialEditor::IsParticleDomain() const
	{
		return m_Material && m_Material->GetDomain() == Engine::EMaterialDomain::Particle;
	}

	bool MaterialEditor::IsGraphShader(const Engine::ResourceHandle<Engine::Shader>& handle)
	{
		const auto* shader = handle.Get();
		if (!shader) return false;
		const auto& key = shader->GetKey();
		// 저장된 그래프 셰이더: <루트>://Shader/bin/<형식>/Material/... (PublishGraphShaders)
		const auto bin = key.find(L"://Shader/bin/");
		if (bin != std::wstring::npos && key.find(L"/Material/", bin) != std::wstring::npos) return true;
		return key.starts_with(L"LiveShader/") ||
			Engine::PlatformPath::ToProjectRelative(Engine::PlatformPath::ResolveUri(shader->GetPath()))
				.generic_wstring().starts_with(L"Temp/MaterialShader/");
	}

	bool MaterialEditor::PublishGraphShaders(std::vector<std::filesystem::path>& outKept)
	{
		namespace fs = std::filesystem;
		outKept.clear();
		const auto materialUri = Engine::PlatformPath::ToVirtualUri(m_TargetResourcePath);
		const auto scheme = materialUri.find(L"://");
		// 가상 경로가 없는 머티리얼(프로젝트·엔진 루트 밖)은 예전처럼 둔다.
		if (!m_Material || scheme == std::wstring::npos) return true;
		fs::path folder(materialUri.substr(scheme + 3));
		if (folder.extension() == L".json" || folder.extension() == L".beve") folder.replace_extension();
		folder.replace_extension();
		const std::wstring root = materialUri.substr(0, scheme + 3);

		auto& rm = Engine::ResourceManager::Get();
		std::unordered_map<const Engine::Shader*, Engine::ResourceHandle<Engine::Shader>> published;
		bool failed = false;
		const auto publish = [&](const Engine::ResourceHandle<Engine::Shader>& handle, unsigned pass) -> Engine::ResourceHandle<Engine::Shader>
		{
			const auto* shader = handle.Get();
			if (failed || !IsGraphShader(handle)) return handle;
			if (const auto found = published.find(shader); found != published.end()) return found->second;

			const fs::path source = Engine::PlatformPath::ResolveUri(shader->GetPath());
			std::ifstream file(source, std::ios::binary);
			const std::string bytes{ std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>() };
			const bool vertex = shader->GetShaderType() == EShaderType::Vertex;
			if (bytes.empty() || (!vertex && shader->GetShaderType() != EShaderType::Fragment))
			{
				EDITOR_LOG_ERROR("Graph shader binary is missing: {}", source.string());
				failed = true;
				return handle;
			}

			// 이름은 내용 해시라 같은 결과는 같은 파일을 쓰고, 이미 로드된 다른 바이트코드와 키가 겹치지 않는다.
			// 로더가 파일 이름 끝(VS·PS)으로 단계를 정하므로 _VS·_PS로 끝낸다.
			const auto ext = source.extension().wstring();
			const wchar_t* format = ext == L".spv" ? L"spirv" : ext == L".wgsl" ? L"wgsl" : L"dxil";
			const auto name = fmt::format("{:016x}_P{}_{}", static_cast<unsigned long long>(std::hash<std::string>{}(bytes)), pass,
				vertex ? "VS" : "PS");
			const std::wstring stem(name.begin(), name.end());
			const std::wstring uri = root + L"Shader/bin/" + format + L"/Material/" + folder.generic_wstring() + L"/" +
				stem + ext;
			const fs::path target = Engine::PlatformPath::ResolveUri(uri);
			std::error_code error;
			fs::create_directories(target.parent_path(), error);
			if (!fs::exists(target, error) && !fs::copy_file(source, target, error))
			{
				EDITOR_LOG_ERROR("Could not copy graph shader to {}: {}", target.string(), error.message());
				failed = true;
				return handle;
			}
			outKept.push_back(target);

			// DX12 <-> Vulkan 전환 시 동일 머티리얼 그래프가 즉시 동작하도록 동반 바이너리(.spv / .cso)도 같은 파일명으로 게시한다.
			fs::path companionTarget;
			const bool primaryIsSpirv = (ext == L".spv");
			const bool primaryIsDxil = (ext == L".cso" || ext == L".dxil");
			if (primaryIsDxil || primaryIsSpirv)
			{
				const fs::path companionSource = primaryIsDxil ? fs::path(shader->GetSpirvPath()) : fs::path(shader->GetDxilPath());
				if (!companionSource.empty() && fs::exists(companionSource, error))
				{
					const wchar_t* companionFormat = primaryIsDxil ? L"spirv" : L"dxil";
					const wchar_t* companionExt = primaryIsDxil ? L".spv" : L".cso";
					const std::wstring companionUri = root + L"Shader/bin/" + companionFormat + L"/Material/" +
						folder.generic_wstring() + L"/" + stem + companionExt;
					companionTarget = Engine::PlatformPath::ResolveUri(companionUri);
					if (!companionTarget.empty())
					{
						fs::create_directories(companionTarget.parent_path(), error);
						if (!fs::exists(companionTarget, error))
							(void)fs::copy_file(companionSource, companionTarget, error);
						if (fs::exists(companionTarget, error))
							outKept.push_back(companionTarget);
						else
							companionTarget.clear();
					}
				}
			}

			auto result = rm.GetResourceHandle<Engine::Shader>(uri);
			if (!result.IsValid())
			{
				ShaderDesc desc{};
				desc.Key = uri;
				desc.Path = uri;
				if (ext == L".spv")
				{
					desc.spirvPath = target.wstring();
					if (!companionTarget.empty()) desc.dxilPath = companionTarget.wstring();
				}
				else if (ext == L".wgsl")
				{
					desc.wgslPath = target.wstring();
				}
				else
				{
					desc.dxilPath = target.wstring();
					if (!companionTarget.empty()) desc.spirvPath = companionTarget.wstring();
				}
				desc.shaderType = shader->GetShaderType();
				desc.entryPoint = "main";
				result = rm.LoadResource<Engine::Shader>(&desc);
			}
			if (!result.IsValid()) failed = true;
			published.emplace(shader, result);
			return result.IsValid() ? result : handle;
		};

		bool changed = false;
		const auto passes = m_Material->GetPassShaders(); // 복사본: SetPassShader가 목록을 바꾼다
		for (const auto& pass : passes)
		{
			const auto vs = publish(pass.vertexShader, static_cast<unsigned>(pass.passType));
			const auto ps = publish(pass.pixelShader, static_cast<unsigned>(pass.passType));
			if (vs.Get() != pass.vertexShader.Get() || ps.Get() != pass.pixelShader.Get())
			{
				m_Material->SetPassShader(pass.passType, vs, ps);
				changed = true;
			}
		}
		const auto primary = static_cast<unsigned>(m_Material->GetPrimaryPassType());
		if (const auto vs = publish(m_Material->GetVertexShaderHandle(), primary); vs.Get() != m_Material->GetVertexShaderHandle().Get())
		{
			m_Material->SetVertexShaderHandle(vs);
			changed = true;
		}
		if (const auto ps = publish(m_Material->GetPixelShaderHandle(), primary); ps.Get() != m_Material->GetPixelShaderHandle().Get())
		{
			m_Material->SetPixelShaderHandle(ps);
			changed = true;
		}
		if (changed) m_Material->IncreaseVersion();
		// 묶인 셰이더가 이번 세션의 컴파일 결과임을 저장 뒤에도 알 수 있게 내보낸 핸들로 바꾼다(SaveTarget의 재컴파일 판단).
		if (const auto found = published.find(m_LiveVertexShader.Get()); found != published.end() && found->second.IsValid())
			m_LiveVertexShader = found->second;
		if (const auto found = published.find(m_LivePixelShader.Get()); found != published.end() && found->second.IsValid())
			m_LivePixelShader = found->second;
		return !failed;
	}

	void MaterialEditor::RemoveStalePublishedShaders(const std::vector<std::filesystem::path>& kept)
	{
		namespace fs = std::filesystem;
		std::error_code error;
		for (const auto& file : kept)
		{
			// 이 머티리얼 전용 폴더라 지금 쓰지 않는 파일은 예전 저장의 결과다.
			for (const auto& entry : fs::directory_iterator(file.parent_path(), error))
				if (entry.is_regular_file(error) && entry.path().extension() == file.extension() &&
					std::ranges::find(kept, entry.path()) == kept.end())
					fs::remove(entry.path(), error);
		}
	}

	void MaterialEditor::InvalidateShaderBuild()
	{
		auto& build = m_ShaderGraph.ShaderBuild;
		build.SourceCurrent = false;
		build.MaterialCurrent = false;
		build.StatusKey = "GraphPanel.ShaderChanged";
		build.Details.clear();
	}

	Engine::GraphDiagnostic MaterialEditor::GenerateMaterialPixelHlsl(const Engine::Graph& graph, std::string& outSource) const
	{
		// 머티리얼의 도메인·주 패스에 맞는 픽셀 생성기. 장면 색·깊이 같은 패스 전용 노드는 그 생성기만 허용한다.
		if (IsPostProcessDomain()) return Engine::ShaderGraphCompiler::GeneratePostProcessMaterialHlsl(graph, m_GraphRegistry, outSource);
		if (IsDecalDomain()) return Engine::ShaderGraphCompiler::GenerateDecalMaterialHlsl(graph, m_GraphRegistry, outSource);
		if (IsTerrainDomain()) return Engine::ShaderGraphCompiler::GenerateTerrainMaterialHlsl(graph, m_GraphRegistry, outSource);
		if (IsParticleDomain()) return Engine::ShaderGraphCompiler::GenerateParticleMaterialHlsl(graph, m_GraphRegistry, outSource);
		if (m_Material && m_Material->GetPrimaryPassType() == Engine::ERenderPassType::ForwardTransparent)
			return Engine::ShaderGraphCompiler::GenerateForwardTransparentMaterialHlsl(graph, m_GraphRegistry, outSource);
		return Engine::ShaderGraphCompiler::GenerateGBufferMaterialHlsl(graph, m_GraphRegistry, outSource);
	}

	bool MaterialEditor::GenerateShaderSource()
	{
		auto& build = m_ShaderGraph.ShaderBuild;
		std::string candidate;

		// 머티리얼에 연결된 그래프는 실제 컴파일과 같은 생성기로 미리 본다. 범용 색 생성기는 반투명·후처리 전용 노드를 거부한다.
		m_LastGraphDiagnostic = m_Material && SupportsGraphPass(m_Material->GetPrimaryPassType())
			? GenerateMaterialPixelHlsl(m_ShaderGraph.Data, candidate)
			: Engine::ShaderGraphCompiler::GenerateColorHlsl(m_ShaderGraph.Data, m_GraphRegistry, candidate);
		build.Details.clear();

		if (!m_LastGraphDiagnostic.Succeeded())
		{
			build.SourceCurrent = false;
			build.StatusKey = "MaterialEditor.CompileFailed";
			build.Details = LocalizeGraphMessage(m_LastGraphDiagnostic.Message);
			return false;
		}

		build.Source.swap(candidate);
		build.SourceCurrent = true;
		build.StatusKey = "MaterialEditor.SourceGenerated";
		return true;
	}

	bool MaterialEditor::CompileShaderGraph(Engine::ERHIType target)
	{
		if (!GenerateShaderSource()) return false;

		auto& build = m_ShaderGraph.ShaderBuild;
		try
		{
			const auto sourcePath = ReserveMaterialShaderDirectory() / "MaterialPS.hlsl";

			std::ofstream file;
			file.exceptions(std::ios::badbit | std::ios::failbit);
			file.open(sourcePath, std::ios::binary | std::ios::trunc);
			file.write(build.Source.data(), static_cast<std::streamsize>(build.Source.size()));
			file.close();

			auto result = ShaderCompiler::Compile(sourcePath, EShaderType::Fragment, target, "main");
			build.Details = LocalizeShaderCompilerOutput(result.ErrorMessage);

			if (!result.Success || result.Bytecode.empty())
			{
				build.StatusKey = "MaterialEditor.CompileFailed";
				return false;
			}

			build.LastGood = std::move(result);
			build.LastTarget = target;
			build.StatusKey = "MaterialEditor.CompilePassed";
			return true;
		}
		catch (const std::exception& error)
		{
			build.StatusKey = "MaterialEditor.CompileFailed";
			build.Details = error.what();
			return false;
		}
	}

	void MaterialEditor::CompileMaterialShader()
	{
		auto& build = m_ShaderGraph.ShaderBuild;
		const auto primaryPass = m_Material ? m_Material->GetPrimaryPassType() : Engine::ERenderPassType::Geometry;
		if (!SupportsGraphPass(primaryPass))
		{
			build.MaterialCurrent = false;
			build.StatusKey = "MaterialEditor.GraphPassUnsupported";
			build.Details = LOCAL("MaterialEditor.GraphPassUnsupported");
			return;
		}
		std::string candidateVs;
		std::string candidatePs;
		// 지형 도메인: 정점 셰이더는 엔진 terrainVS를 쓰므로 그래프는 픽셀 표면만 만든다. G-Buffer 패스만 지원한다.
		const bool terrainDomain = IsTerrainDomain();
		const bool decalDomain = IsDecalDomain();
		const bool postProcessDomain = IsPostProcessDomain();
		const bool engineVertex = terrainDomain || decalDomain || postProcessDomain; // 정점 셰이더는 엔진 것(terrainVS·decalVS·FullscreenQuadVS)
		if ((terrainDomain || decalDomain) && primaryPass != Engine::ERenderPassType::Geometry)
		{
			build.MaterialCurrent = false;
			build.StatusKey = "MaterialEditor.TerrainNeedsGeometry";
			build.Details = LOCAL("MaterialEditor.TerrainNeedsGeometry");
			return;
		}
		// 후처리 도메인과 PostProcess 패스는 함께 쓴다(다른 도메인의 PostProcess 패스는 그래프로 만들지 않는다).
		if (postProcessDomain != (primaryPass == Engine::ERenderPassType::PostProcess))
		{
			build.MaterialCurrent = false;
			build.StatusKey = "MaterialEditor.PostProcessNeedsPass";
			build.Details = LOCAL("MaterialEditor.PostProcessNeedsPass");
			return;
		}

		if (!engineVertex)
		{
			m_LastGraphDiagnostic = IsParticleDomain()
				? Engine::ShaderGraphCompiler::GenerateParticleMaterialVS(m_ShaderGraph.Data, m_GraphRegistry, candidateVs)
				: Engine::ShaderGraphCompiler::GenerateGBufferMaterialVS(m_ShaderGraph.Data, m_GraphRegistry, candidateVs,
					primaryPass == Engine::ERenderPassType::ForwardTransparent ? Engine::EShaderOutputTarget::ForwardTransparent
					: Engine::EShaderOutputTarget::GBuffer);
			if (!m_LastGraphDiagnostic.Succeeded())
			{
				build.MaterialCurrent = false;
				build.StatusKey = "MaterialEditor.CompileFailed";
				build.Details = LocalizeGraphMessage(m_LastGraphDiagnostic.Message);
				return;
			}
		}

		m_LastGraphDiagnostic = GenerateMaterialPixelHlsl(m_ShaderGraph.Data, candidatePs);
		build.Details.clear();

		if (!m_LastGraphDiagnostic.Succeeded())
		{
			build.MaterialCurrent = false;
			build.StatusKey = "MaterialEditor.CompileFailed";
			build.Details = LocalizeGraphMessage(m_LastGraphDiagnostic.Message);
			return;
		}

		try
		{
			const auto hlslDir = ReserveMaterialShaderDirectory();
			const auto vsPath = hlslDir / "MaterialVS.hlsl";
			const auto psPath = hlslDir / "MaterialPS.hlsl";

			if (!engineVertex)
			{
				std::ofstream file(vsPath, std::ios::binary | std::ios::trunc);
				file.write(candidateVs.data(), static_cast<std::streamsize>(candidateVs.size()));
			}
			{
				std::ofstream file(psPath, std::ios::binary | std::ios::trunc);
				file.write(candidatePs.data(), static_cast<std::streamsize>(candidatePs.size()));
			}

			const auto syntaxRhi = Engine::Renderer::IsCreated() ? Engine::Renderer::Get().GetRHIType() : Engine::ERHIType::DirectX12;
			if (!engineVertex)
			{
				auto vsResult = ShaderCompiler::Compile(vsPath, EShaderType::Vertex, syntaxRhi, "main");
				if (!vsResult.Success || vsResult.Bytecode.empty())
				{
					build.MaterialCurrent = false;
					build.StatusKey = "MaterialEditor.CompileFailed";
					build.Details = "[VS Compile Error] " + LocalizeShaderCompilerOutput(vsResult.ErrorMessage);
					return;
				}
			}

			auto psResult = ShaderCompiler::Compile(psPath, EShaderType::Fragment, syntaxRhi, "main");
			build.Details = LocalizeShaderCompilerOutput(psResult.ErrorMessage);

			if (!psResult.Success || psResult.Bytecode.empty())
			{
				build.MaterialCurrent = false;
				build.StatusKey = "MaterialEditor.CompileFailed";
				build.Details = "[PS Compile Error] " + LocalizeShaderCompilerOutput(psResult.ErrorMessage);
				return;
			}

			build.MaterialLastGood = std::move(psResult);
			build.MaterialCurrent = true;
			build.StatusKey = "MaterialEditor.CompilePassed";
		}
		catch (const std::exception& error)
		{
			build.MaterialCurrent = false;
			build.StatusKey = "MaterialEditor.CompileFailed";
			build.Details = error.what();
		}
	}

	bool MaterialEditor::BuildGraphShaderPair(const Engine::Graph& graph, Engine::ResourceHandle<Engine::Shader>& outVs,
		Engine::ResourceHandle<Engine::Shader>& outPs, ShaderCompileResult& outPsResult)
	{
		auto& build = m_ShaderGraph.ShaderBuild;
		const auto primaryPass = m_Material->GetPrimaryPassType();
		if (!SupportsGraphPass(primaryPass))
		{
			build.StatusKey = "MaterialEditor.GraphPassUnsupported";
			build.Details = LOCAL("MaterialEditor.GraphPassUnsupported");
			return false;
		}

		// 지형 도메인: 정점 셰이더는 엔진 terrainVS(높이 변위·그림자·모션 벡터와 같은 식)를 쓰고 픽셀 셰이더만 만든다.
		const bool terrainDomain = IsTerrainDomain();
		const bool decalDomain = IsDecalDomain();
		const bool postProcessDomain = IsPostProcessDomain();
		const bool engineVertex = terrainDomain || decalDomain || postProcessDomain; // 정점 셰이더는 엔진 것(terrainVS·decalVS·FullscreenQuadVS)
		if ((terrainDomain || decalDomain) && primaryPass != Engine::ERenderPassType::Geometry)
		{
			build.StatusKey = "MaterialEditor.TerrainNeedsGeometry";
			build.Details = LOCAL("MaterialEditor.TerrainNeedsGeometry");
			return false;
		}
		if (postProcessDomain != (primaryPass == Engine::ERenderPassType::PostProcess))
		{
			build.StatusKey = "MaterialEditor.PostProcessNeedsPass";
			build.Details = LOCAL("MaterialEditor.PostProcessNeedsPass");
			return false;
		}

		// 1. VS 및 PS HLSL 소스 코드 동시 생성
		std::string candidateVsHlsl;
		if (!engineVertex)
		{
			auto diagVs = IsParticleDomain()
				? Engine::ShaderGraphCompiler::GenerateParticleMaterialVS(graph, m_GraphRegistry, candidateVsHlsl)
				: Engine::ShaderGraphCompiler::GenerateGBufferMaterialVS(graph, m_GraphRegistry, candidateVsHlsl,
					primaryPass == Engine::ERenderPassType::ForwardTransparent ? Engine::EShaderOutputTarget::ForwardTransparent
					: Engine::EShaderOutputTarget::GBuffer);
			if (!diagVs.Succeeded())
			{
				build.StatusKey = "MaterialEditor.CompileFailed";
				build.Details = LocalizeGraphMessage(diagVs.Message);
				return false;
			}
		}

		std::string candidatePsHlsl;
		// 출력 미리보기는 편집 중인 그래프의 G-Buffer 패스에서만 쓴다(CanPreviewCustomOutput).
		const bool aovPreview = m_AovPreviewNode != 0 && &graph == &m_ShaderGraph.Data && CanPreviewCustomOutput();
		auto diagPs = aovPreview
			? Engine::ShaderGraphCompiler::GenerateAovPreviewHlsl(graph, m_GraphRegistry, m_AovPreviewNode, candidatePsHlsl)
			: GenerateMaterialPixelHlsl(graph, candidatePsHlsl);
		if (!diagPs.Succeeded())
		{
			build.StatusKey = "MaterialEditor.CompileFailed";
			build.Details = LocalizeGraphMessage(diagPs.Message);
			return false;
		}

		try
		{
			const auto hlslDir = ReserveMaterialShaderDirectory();
			const auto vsPath = hlslDir / "MaterialVS.hlsl";
			const auto psPath = hlslDir / "MaterialPS.hlsl";

			// 파일 쓰기
			if (!engineVertex)
			{
				std::ofstream file(vsPath, std::ios::binary | std::ios::trunc);
				file.write(candidateVsHlsl.data(), static_cast<std::streamsize>(candidateVsHlsl.size()));
			}
			{
				std::ofstream file(psPath, std::ios::binary | std::ios::trunc);
				file.write(candidatePsHlsl.data(), static_cast<std::streamsize>(candidatePsHlsl.size()));
			}

			const auto rhiType = Engine::Renderer::IsCreated() ? Engine::Renderer::Get().GetRHIType() : Engine::ERHIType::DirectX12;

			// 2. Vertex Shader 컴파일 (지형 도메인은 엔진 셰이더를 그대로 쓴다)
			ShaderCompileResult vsResult;
			if (!engineVertex)
			{
				vsResult = ShaderCompiler::Compile(vsPath, EShaderType::Vertex, rhiType, "main");
				if (!vsResult.Success || vsResult.Bytecode.empty())
				{
					build.StatusKey = "MaterialEditor.CompileFailed";
					build.Details = "[VS Compile Error] " + LocalizeShaderCompilerOutput(vsResult.ErrorMessage);
					return false;
				}
			}

			// 3. Pixel Shader 컴파일
			auto psResult = ShaderCompiler::Compile(psPath, EShaderType::Fragment, rhiType, "main");
			if (!psResult.Success || psResult.Bytecode.empty())
			{
				build.StatusKey = "MaterialEditor.CompileFailed";
				build.Details = "[PS Compile Error] " + LocalizeShaderCompilerOutput(psResult.ErrorMessage);
				return false;
			}

			// 3-1. 크로스 백엔드(DX12 <-> Vulkan) 동반 바이너리 컴파일 (실패해도 현재 백엔드 적용은 유지)
			ShaderCompileResult companionVsResult;
			ShaderCompileResult companionPsResult;
			const bool hasCompanion = (rhiType == Engine::ERHIType::DirectX12 || rhiType == Engine::ERHIType::Vulkan);
			if (hasCompanion)
			{
				const auto companionRhi = (rhiType == Engine::ERHIType::DirectX12)
					? Engine::ERHIType::Vulkan : Engine::ERHIType::DirectX12;
				if (!engineVertex)
					companionVsResult = ShaderCompiler::Compile(vsPath, EShaderType::Vertex, companionRhi, "main");
				companionPsResult = ShaderCompiler::Compile(psPath, EShaderType::Fragment, companionRhi, "main");
			}

			// 새 셰이더 쌍을 준비한 뒤에만 현재 바인딩을 교체한다.
			auto& rm = Engine::ResourceManager::Get();
			const auto asset = Engine::PlatformPath::ToVirtualUri(m_TargetResourcePath);
			const auto key = L"LiveShader/" + (asset.empty() ? m_TargetResourcePath.generic_wstring() : asset) +
				L"/" + std::to_wstring(static_cast<unsigned>(primaryPass)) +
				L"/" + std::to_wstring(static_cast<unsigned>(rhiType)) + L"/" + hlslDir.parent_path().filename().wstring();

			const auto create = [&](const auto& result, const auto& companionResult, EShaderType stage, const wchar_t* suffix)
				-> Engine::ResourceHandle<Engine::Shader>
			{
				ShaderDesc desc{};
				desc.Key = key + suffix;
				desc.Path = result.OutputPath.wstring();
				if (rhiType == Engine::ERHIType::DirectX12)
				{
					desc.dxilPath = desc.Path;
					if (companionResult.Success && !companionResult.OutputPath.empty())
						desc.spirvPath = companionResult.OutputPath.wstring();
				}
				else if (rhiType == Engine::ERHIType::WebGPU)
				{
					desc.wgslPath = desc.Path;
				}
				else
				{
					desc.spirvPath = desc.Path;
					if (companionResult.Success && !companionResult.OutputPath.empty())
						desc.dxilPath = companionResult.OutputPath.wstring();
				}
				desc.shaderType = stage;
				desc.entryPoint = "main";
				auto* shader = Engine::Shader::Create(&desc);
				return shader ? rm.AddResource<Engine::Shader>(desc.Key, shader) : Engine::ResourceHandle<Engine::Shader>{};
			};
			auto vs = postProcessDomain ? Engine::ResourceManager::Get().GetResourceHandle<Engine::Shader>(L"FullscreenQuadVS")
				: decalDomain ? GetDecalVertexShader() : terrainDomain ? GetTerrainVertexShader() : create(vsResult, companionVsResult, EShaderType::Vertex, L"/VS");
			auto ps = vs.IsValid() ? create(psResult, companionPsResult, EShaderType::Fragment, L"/PS") : Engine::ResourceHandle<Engine::Shader>{};
			if (!vs.IsValid() || !ps.IsValid())
			{
				// 엔진 지형·데칼 정점 셰이더는 공유 리소스라 지우지 않는다.
				if (vs.IsValid() && !engineVertex) (void)rm.DestroyResource(vs.GetRawHandle());
				build.StatusKey = "MaterialEditor.CompileFailed";
				build.Details = LOCAL("MaterialEditor.GraphShaderPublishFailed");
				return false;
			}

			outVs = std::move(vs);
			outPs = std::move(ps);
			outPsResult = std::move(psResult);
			return true;
		}
		catch (const std::exception& e)
		{
			build.StatusKey = "MaterialEditor.CompileFailed";
			build.Details = e.what();
			return false;
		}
	}

	void MaterialEditor::LiveHotReloadShader()
	{
		// 그래프가 연결되어 실제로 읽힌 머티리얼에만 컴파일 결과를 적용한다. 읽기 전용 머티리얼의 셰이더는 바꾸지 않는다.
		if (!CanEditShaderGraph() || !m_GraphReady || !HasLinkedShaderGraph()) return;

		auto& build = m_ShaderGraph.ShaderBuild;
		build.MaterialCurrent = false;
		Engine::ResourceHandle<Engine::Shader> vs;
		Engine::ResourceHandle<Engine::Shader> ps;
		ShaderCompileResult psResult;
		if (!BuildGraphShaderPair(m_ShaderGraph.Data, vs, ps, psResult)) return;

		const auto primaryPass = m_Material->GetPrimaryPassType();
		auto layout = Engine::ShaderGraphCompiler::BuildMaterialBufferLayout(m_ShaderGraph.Data);
		const auto& previousLayout = m_Material->GetBufferLayout();
		const bool layoutChanged = layout.TotalBufferSize != previousLayout.TotalBufferSize ||
			!std::ranges::equal(layout.Entries, previousLayout.Entries,
				[](const auto& a, const auto& b)
				{
					return a.Name == b.Name && a.Type == b.Type && a.Offset == b.Offset && a.Size == b.Size;
				});
		std::vector<Engine::ERenderPassType> stalePasses;
		if (layoutChanged)
		{
			for (const auto& pass : m_Material->GetPassShaders())
				if (pass.passType != primaryPass && IsGraphShader(pass.vertexShader) && IsGraphShader(pass.pixelShader))
					stalePasses.push_back(pass.passType);
		}

		m_Material->SetPassShader(primaryPass, vs, ps);
		for (const auto pass : stalePasses)
			m_Material->RemovePassShader(pass);
		m_Material->SetBufferLayout(std::move(layout));
		auto texDescriptors = Engine::ShaderGraphCompiler::CollectTextureDescriptors(m_ShaderGraph.Data);
		m_Material->SyncTextureBindings(texDescriptors);
		m_Material->SetSamplerDescriptors(Engine::ShaderGraphCompiler::CollectSamplerDescriptors(m_ShaderGraph.Data));
		m_Material->SetVertexShaderHandle(vs);
		m_Material->SetPixelShaderHandle(ps);
		m_LiveVertexShader = std::move(vs);
		m_LivePixelShader = std::move(ps);
		m_Material->IncreaseVersion();
		m_PreviewDirtyTimer = 0.5f;

		build.MaterialLastGood = std::move(psResult);
		build.MaterialCurrent = true;
		build.StatusKey = "MaterialEditor.CompilePassed";
		if (!m_TargetResourcePath.empty() && AssetCache::IsCreated())
			AssetCache::Get().RequestInvalidate(m_TargetResourcePath);
		// 그림자 패스만 다른 WPO를 쓰면 그림자가 표면에서 어긋난다(G5 O3). 컴파일은 성공으로 두고 상세에 경고를 남긴다.
		const bool mismatch = Engine::ShaderGraphCompiler::HasShadowVertexMismatch(m_ShaderGraph.Data, m_GraphRegistry,
			primaryPass == Engine::ERenderPassType::ForwardTransparent ? Engine::EShaderOutputTarget::ForwardTransparent
			: Engine::EShaderOutputTarget::GBuffer);
		build.Details = mismatch ? LOCAL("MaterialEditor.ShadowVertexMismatch") : std::string{};
	}

	bool MaterialEditor::CanPreviewCustomOutput() const
	{
		return m_Material && m_Material->GetPrimaryPassType() == Engine::ERenderPassType::Geometry && !IsTerrainDomain() && !IsDecalDomain();
	}

	void MaterialEditor::DrawOutputPreview()
	{
		if (!m_GraphReady) return;
		std::vector<const Engine::GraphNode*> outputs;
		for (const auto& node : m_ShaderGraph.Data.GetNodes())
			if (Engine::ShaderGraphCompiler::IsCustomOutputNode(node.Type)) outputs.push_back(&node);
		const auto label = [](const Engine::GraphNode& node)
		{
			const auto name = node.InputValues.find("name");
			const auto* text = name == node.InputValues.end() ? nullptr : std::get_if<std::string>(&name->second);
			return fmt::format("{} ({})##{}", text && !text->empty() ? *text : std::string("AOV"), node.Type.substr(19), node.Id);
		};
		// 고른 노드가 지워졌으면 표면으로 되돌린다.
		if (m_AovPreviewNode != 0 && std::ranges::none_of(outputs, [&](const auto* node) { return node->Id == m_AovPreviewNode; }))
		{
			m_AovPreviewNode = 0;
			LiveHotReloadShader();
		}
		if (outputs.empty()) return;

		ImGui::SeparatorText(LOCAL_CSTR("MaterialEditor.OutputPreview"));
		const auto* current = m_ShaderGraph.Data.FindNode(m_AovPreviewNode);
		const auto preview = current ? label(*current) : LOCAL("MaterialEditor.OutputPreviewSurface");
		const bool canPreview = CanPreviewCustomOutput() && CanEditShaderGraph() && HasLinkedShaderGraph();
		ImGui::BeginDisabled(!canPreview);
		ImGui::SetNextItemWidth(-FLT_MIN);
		if (ImGui::BeginCombo("##OutputPreview", preview.c_str()))
		{
			Engine::GraphNodeId picked = m_AovPreviewNode;
			if (ImGui::Selectable(LOCAL_CSTR("MaterialEditor.OutputPreviewSurface"), m_AovPreviewNode == 0)) picked = 0;
			for (const auto* node : outputs)
				if (ImGui::Selectable(label(*node).c_str(), node->Id == m_AovPreviewNode)) picked = node->Id;
			ImGui::EndCombo();
			if (picked != m_AovPreviewNode)
			{
				m_AovPreviewNode = picked;
				LiveHotReloadShader();
			}
		}
		ImGui::EndDisabled();
		if (!canPreview && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
			ImGui::SetTooltip("%s", LOCAL_CSTR("MaterialEditor.OutputPreviewUnsupported"));
	}

	const Engine::GraphVariable* MaterialEditor::FindStaticParameter(const std::string& name) const
	{
		const auto* variable = m_GraphReady ? m_ShaderGraph.Data.FindVariable(name) : (m_InheritedGraph ? m_InheritedGraph->FindVariable(name) : nullptr);
		return variable && variable->Static ? variable : nullptr;
	}

	void MaterialEditor::RefreshInstanceStaticVariant()
	{
		// 인스턴스가 정적 값을 원본과 다르게 덮어쓰면 그 조합으로 원본 그래프를 다시 컴파일해 인스턴스 셰이더로 쓴다(G4b).
		auto* instance = dynamic_cast<Engine::MaterialInstance*>(m_Material);
		if (!instance || m_IsReadOnly || !m_InheritedGraph) return;

		auto graph = *m_InheritedGraph;
		bool customCombination = false;
		for (const auto& variable : m_InheritedGraph->GetVariables())
		{
			const auto parameter = instance->GetParameters().find(variable.Name);
			if (!variable.Static || parameter == instance->GetParameters().end() || parameter->second.data.empty()) continue;
			const bool value = *reinterpret_cast<const bool*>(parameter->second.data.data());
			if (std::holds_alternative<bool>(variable.DefaultValue) && value == std::get<bool>(variable.DefaultValue)) continue;
			(void)graph.SetVariableDefault(variable.Name, value);
			customCombination = true;
		}

		const auto primaryPass = instance->GetPrimaryPassType();
		if (!customCombination)
		{
			// 원본과 같은 조합이면 인스턴스 셰이더를 지워 원본 셰이더를 쓴다. 그래프로 만든 셰이더만 지운다.
			const auto& passes = instance->GetPassShaders();
			const auto own = std::find_if(passes.begin(), passes.end(), [&](const auto& pass) { return pass.passType == primaryPass; });
			if (own != passes.end() && IsGraphShader(own->pixelShader))
			{
				instance->RemovePassShader(primaryPass);
				instance->SetVertexShaderHandle({});
				instance->SetPixelShaderHandle({});
				instance->SetSamplerDescriptors({});
				instance->IncreaseVersion();
				m_PreviewDirtyTimer = 0.2f;
			}
			return;
		}

		Engine::ResourceHandle<Engine::Shader> vs;
		Engine::ResourceHandle<Engine::Shader> ps;
		ShaderCompileResult psResult;
		if (!BuildGraphShaderPair(graph, vs, ps, psResult))
		{
			NotificationManager::Get().AddNotification(GetDisplayName(),
				LOCAL_FMT("MaterialEditor.StaticVariantFailed", m_ShaderGraph.ShaderBuild.Details), ELogLevel::Error);
			return;
		}
		// 버퍼 레이아웃·텍스처는 정적 값과 무관해 원본 것을 그대로 쓰고, 샘플러만 인스턴스 셰이더 기준으로 둔다.
		instance->SetPassShader(primaryPass, vs, ps);
		instance->SetVertexShaderHandle(vs);
		instance->SetPixelShaderHandle(ps);
		instance->SetSamplerDescriptors(Engine::ShaderGraphCompiler::CollectSamplerDescriptors(graph));
		m_LiveVertexShader = std::move(vs);
		m_LivePixelShader = std::move(ps);
		instance->IncreaseVersion();
		m_PreviewDirtyTimer = 0.5f;
	}

	void MaterialEditor::CreateRuntimeMaterial()
	{
		CompileMaterialShader();
		LiveHotReloadShader();
	}
}
