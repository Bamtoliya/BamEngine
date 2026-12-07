#pragma once

#include "Engine_API.h"
#include "GraphRegistry.h"

#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace Engine
{

// 셰이더 그래프의 샘플러 연결 핀(Object 핀)의 ObjectType. Shader.Sampler 출력 → TextureSample.sampler 입력에만 쓴다.
inline constexpr const char* ShaderSamplerObjectType = "ShaderSampler";

// 셰이더 그래프 노드 하나의 스키마와 HLSL 생성 규칙. 엔진 기본 노드와 플러그인·클라이언트 노드가 같은 형식을 쓴다.
//
// 식 템플릿의 자리표시:
//   {입력 핀 키}            그 입력의 HLSL 식(괄호로 감싼다). 연결이 없으면 DefaultExpressions 또는 핀 기본값.
//   {슬롯 핀 키.texture}    TextureSlotPins의 슬롯 텍스처 이름(Texture2D)
//   {슬롯 핀 키.sampler}    같은 슬롯의 SamplerState 이름
//   {슬롯 핀 키.bound}      그 슬롯에 텍스처가 묶였는지(bool 식)
//   {슬롯 핀 키.index}      슬롯 번호(정수 리터럴, 예: IsBC5MaterialTexture 인자)
struct ShaderNodeDefinition
{
	// Pins가 비어 있으면 스키마는 GraphRegistry 기본 등록에 있는 것으로 보고 생성 규칙만 등록한다(공용 Core·Math 노드).
	GraphNodeDefinition Node;
	std::vector<std::pair<std::string, std::string>> Outputs;          // 출력 핀 키 → 식 템플릿
	std::vector<std::pair<std::string, std::string>> DefaultExpressions; // 입력 핀 키 → 연결이 없을 때 쓸 식(예: "input.TexCoord")
	std::vector<std::string> TextureSlotPins;  // Int·LiteralOnly 입력: 재질 텍스처 슬롯 번호(0~7)
	std::string TextureType = "Texture2D";     // TextureSlotPins 슬롯의 HLSL 선언 형식(TextureCube·Texture3D·Texture2DArray는 슬롯 1~7만)
	std::vector<std::string> Includes;         // 노드를 쓰는 셰이더에 넣을 #include 파일 이름
	std::string Functions;                     // 노드를 쓰는 셰이더에 한 번만 넣을 HLSL(함수 정의 등)
	bool PixelOnly = false;                    // 화면 미분·텍스처 샘플 등 픽셀 단계에서만 쓸 수 있는 노드
	bool Hoist = false;                        // 출력을 main 앞부분의 지역 변수로 한 번만 계산한다(반복문이 든 비싼 노드)
};

// 프로세스에 하나인 셰이더 노드 저장소. GraphRegistry::RegisterBuiltins가 여기 등록된 스키마를 함께 등록하고,
// ShaderGraphCompiler가 생성 규칙을 조회한다. 플러그인은 에디터 레지스트리가 만들어지기 전(모듈 초기화)에 등록한다.
class ENGINE_API ShaderNodeLibrary
{
public:
	static ShaderNodeLibrary& Get();

	// 중복 타입, 템플릿이 없는 출력 핀, 정의에 없는 핀을 가리키는 설정은 거부하고 저장소를 바꾸지 않는다.
	[[nodiscard]] GraphDiagnostic Register(ShaderNodeDefinition definition);
	// 등록 뒤에는 지우지 않으므로 반환한 포인터는 프로세스가 끝날 때까지 유효하다.
	const ShaderNodeDefinition* Find(const std::string& type) const;
	// 스키마가 있는 정의를 registry에 등록한다. 하나라도 실패하면 그 오류를 돌려준다.
	[[nodiscard]] GraphDiagnostic RegisterSchemas(GraphRegistry& registry) const;

private:
	ShaderNodeLibrary();

	mutable std::mutex m_Mutex;
	std::unordered_map<std::string, ShaderNodeDefinition> m_Definitions;
	std::vector<std::string> m_Order; // 등록 순서(스키마 등록 결과를 결정적으로 만든다)
};

}
