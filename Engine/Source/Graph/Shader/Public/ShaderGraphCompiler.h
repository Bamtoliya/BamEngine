#pragma once

#include "Graph.h"
#include "MaterialInterface.h"
#include <string>

namespace Engine
{
	struct ShaderGraphCompiledVS
	{
		std::string VertexShaderSource;
		std::string ShadowVertexShaderSource;
	};

	// 출력 노드의 target 핀 값(O3). 생성기는 자기 패스 대상의 활성 출력을 먼저 쓰고 없으면 All을 쓴다.
	enum class EShaderOutputTarget : std::uint8_t { All = 0, GBuffer = 1, ForwardTransparent = 2, ShadowDepth = 3 };

	class ENGINE_API ShaderGraphCompiler final
	{
	public:
		[[nodiscard]] static bool SupportsNode(const std::string& type);
		// 재질 텍스처 슬롯 번호(0~7)를 받는 상수 핀인지(TextureSample.slot, 저장소 노드의 TextureSlotPins).
		[[nodiscard]] static bool IsTextureSlotPin(const std::string& type, const std::string& pin);
		[[nodiscard]] static bool HasWorldPositionOffset(const Graph& graph);

		[[nodiscard]] static MaterialBufferLayout BuildMaterialBufferLayout(const Graph& graph);
		[[nodiscard]] static std::vector<MaterialTextureDescriptor> CollectTextureDescriptors(const Graph& graph);
		[[nodiscard]] static std::vector<MaterialTextureDescriptor> CollectTextureParameters(const Graph& graph);
		// TextureSample에 연결된 Shader.Sampler 노드의 고정 샘플러와 배정한 레지스터(설정이 같은 노드는 하나로 합친다).
		[[nodiscard]] static std::vector<MaterialSamplerDescriptor> CollectSamplerDescriptors(const Graph& graph);

		// target: 정점 출력을 고를 패스(반투명 머티리얼은 ForwardTransparent). 그림자 정점 셰이더는 항상 ShadowDepth 대상으로 만든다.
		[[nodiscard]] static GraphDiagnostic GenerateGBufferMaterialVS(const Graph& graph, const GraphRegistry& registry, std::string& outSource,
			EShaderOutputTarget target = EShaderOutputTarget::GBuffer);

		[[nodiscard]] static GraphDiagnostic GenerateGBufferMaterialVS(const Graph& graph, const GraphRegistry& registry,
			ShaderGraphCompiledVS& outCompiled, EShaderOutputTarget target = EShaderOutputTarget::GBuffer);

		[[nodiscard]] static GraphDiagnostic GenerateShadowDepthMaterialVS(
			const Graph& graph, const GraphRegistry& registry, std::string& outShadowVertexShaderSource);

		[[nodiscard]] static GraphDiagnostic GenerateColorHlsl(
			const Graph& graph, const GraphRegistry& registry, std::string& outSource);

		[[nodiscard]] static GraphDiagnostic GenerateUnlitMaterialHlsl(
			const Graph& graph, const GraphRegistry& registry, std::string& outSource);

		[[nodiscard]] static GraphDiagnostic GenerateGBufferMaterialHlsl(
			const Graph& graph, const GraphRegistry& registry, std::string& outSource);

		[[nodiscard]] static GraphDiagnostic GenerateForwardTransparentMaterialHlsl(
			const Graph& graph, const GraphRegistry& registry, std::string& outSource);

		// Particle 도메인 픽셀 셰이더(E1). 정점 셰이더는 gbufferGpuParticleVS를 쓰며 ParticleColor/ParticleAge/ParticleRandom 노드를 지원한다.
		[[nodiscard]] static GraphDiagnostic GenerateParticleMaterialHlsl(
			const Graph& graph, const GraphRegistry& registry, std::string& outSource);

		// Particle 도메인 프리뷰 정점 셰이더(E1). gbufferGpuParticleVS/GenerateParticleMaterialHlsl과 동일한 VS_OUTPUT 시그니처를 제공한다.
		[[nodiscard]] static GraphDiagnostic GenerateParticleMaterialVS(
			const Graph& graph, const GraphRegistry& registry, std::string& outSource);

		// AOV 미리보기(O4, 에디터 전용): G-Buffer 픽셀 셰이더와 같되 고른 Shader.CustomOutput* 노드의 value를 Unlit 색으로 낸다.
		[[nodiscard]] static GraphDiagnostic GenerateAovPreviewHlsl(const Graph& graph, const GraphRegistry& registry,
			GraphNodeId customOutputNode, std::string& outSource);
		[[nodiscard]] static bool IsCustomOutputNode(const std::string& type);
		// 그림자(ShadowDepth)와 pass의 worldPositionOffset 연결이 다르면 true. 그림자가 표면에서 어긋나므로 에디터가 경고한다.
		[[nodiscard]] static bool HasShadowVertexMismatch(const Graph& graph, const GraphRegistry& registry, EShaderOutputTarget pass);

		// Terrain 도메인 픽셀 셰이더. 정점 셰이더는 엔진 terrainVS를 쓰므로(높이 변위·그림자·모션 벡터 공유) 픽셀 표면만 만든다.
		// MaterialOutput의 정점 입력(worldPositionOffset·customUV)은 쓰지 않는다. baseColor가 연결되지 않으면 레이어 합성을 쓴다.
		// Terrain.* 노드는 이 생성기에서만 컴파일된다.
		[[nodiscard]] static GraphDiagnostic GenerateTerrainMaterialHlsl(
			const Graph& graph, const GraphRegistry& registry, std::string& outSource);

		// PostProcess 도메인 픽셀 셰이더(G11b). 정점 셰이더는 엔진 FullscreenQuadVS. 후처리 스택의 톤매핑 전(HDR) 효과로 쓰인다.
		// 출력 = ColorOutput.color 또는 MaterialOutput.baseColor의 rgb(연결이 없으면 장면 색 그대로). 입력: 장면 색(t0), G-Buffer 위치(t1)·법선(t2, space3).
		// Scene Color·Screen UV·Scene Depth를 쓸 수 있고, 인스턴스 값·정점 전용·Depth Fade는 오류다.
		[[nodiscard]] static GraphDiagnostic GeneratePostProcessMaterialHlsl(
			const Graph& graph, const GraphRegistry& registry, std::string& outSource);

		// Decal 도메인 픽셀 셰이더(G11). 정점 셰이더는 엔진 decalVS, 투영·페이드·접선 틀은 decalProjection.hlsli가 맡고
		// 그래프는 표면 값만 낸다. RT0~2(색·법선·PBR)는 각 출력 핀이 연결됐을 때만 섞고(알파 0이면 그대로), RT5는 쓰지 않는다.
		// 불투명도 = baseColor.a(연결 시) × opacityMask(연결 시) × 데칼 컴포넌트 색 알파·불투명도·페이드.
		[[nodiscard]] static GraphDiagnostic GenerateDecalMaterialHlsl(
			const Graph& graph, const GraphRegistry& registry, std::string& outSource);

		// 기본 지형 그래프: terrainPS.hlsl과 같은 결과(칠한 레이어 합성, 경사 0.55~0.78에서 레이어 1로 전환하는 절벽,
		// 거칠기 0.85→0.65, 금속성 0, 캐비티 0.5, AO 1)를 노드로 만든다. 지형 도메인 머티리얼의 새 그래프 시작점이다.
		[[nodiscard]] static GraphDiagnostic BuildDefaultTerrainGraph(const GraphRegistry& registry, Graph& outGraph);
	};
}
