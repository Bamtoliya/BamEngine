// G13: 프로젝트 조명 셰이더 형식 예시. 엔진 빌드가 이 파일을 컴파일해 lightingPS의 프로젝트 모델 훅을 검사한다(런타임에는 쓰지 않음).
// 프로젝트는 Project://Shader/hlsl/projectLightingPS.hlsl에 같은 두 줄을 쓰고 include 이름만 "projectShadingModels.hlsli"로 바꾼다.
#define BAM_PROJECT_SHADING_MODELS "shadingModelExample.hlsli"
#include "lightingPS.hlsl"
