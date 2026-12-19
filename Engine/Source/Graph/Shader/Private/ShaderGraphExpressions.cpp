#include "ShaderGraphCompilerInternal.h"
#include <algorithm>
#include <cmath>
#include <sstream>
#include <unordered_set>

namespace Engine::ShaderGraphInternal
{
	// 출력 핀이 연결돼 있으면 그 식으로 바꾼다. 연결이 없으면 expression(기본 식)을 그대로 둔다.
	GraphDiagnostic ResolveLinkedOutput(const Graph& graph, const GraphRegistry& registry, const ShaderOutputs& outputs,
		const char* pin, EGraphPinType type, EShaderStage stage, std::vector<GraphPinReference>& callStack, std::string& expression,
		bool* outLinked)
	{
		if (!outputs.Linked(graph, registry, pin)) return {};
		if (outLinked) *outLinked = true;
		return ResolveInputExpression(graph, registry, { outputs.Owner(registry, pin)->Id, pin }, type, stage, callStack, expression);
	}

	// 상수 값을 HLSL 식으로 쓴다. 불은 머티리얼 매개변수와 같은 uint 표기다.
	GraphDiagnostic LiteralExpression(const GraphValue& value, EGraphPinType expectedType, const GraphPinReference& inputPin,
		std::string& outExpression)
	{
		if (!IsFiniteGraphValue(value) || !GraphValueMatchesType(value, expectedType))
			return { EGraphError::InvalidDefault, inputPin.Node, inputPin.Pin, 0, "GRAPH_ERROR_SHADER_INVALID_COLOR" };

		if (expectedType == EGraphPinType::Float)
		{
			outExpression = FormatFloat(std::get<float>(value));
			return {};
		}
		if (expectedType == EGraphPinType::Float2)
		{
			outExpression = FormatFloat2(std::get<std::array<float, 2>>(value));
			return {};
		}
		if (expectedType == EGraphPinType::Float3)
		{
			outExpression = FormatFloat3(std::get<std::array<float, 3>>(value));
			return {};
		}
		if (expectedType == EGraphPinType::Float4)
		{
			outExpression = FormatFloat4(std::get<std::array<float, 4>>(value));
			return {};
		}
		if (expectedType == EGraphPinType::Int)
		{
			outExpression = std::to_string(std::get<std::int64_t>(value));
			return {};
		}
		if (expectedType == EGraphPinType::Bool)
		{
			outExpression = std::get<bool>(value) ? "1u" : "0u";
			return {};
		}

		return { EGraphError::UnsupportedCompilation, inputPin.Node, inputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
	}

	// StaticSwitch 조건을 컴파일 시 값으로 구한다. 정적 변수·Core.Bool·Logic.Not·리루트·연결 없는 상수만 따라간다.
	// 그래프는 데이터 순환을 허용하지 않으므로(Graph::CheckConnection) 반복은 끝난다.
	GraphDiagnostic EvaluateStaticCondition(const Graph& graph, const GraphRegistry& registry, GraphPinReference input, bool& outValue)
	{
		const GraphNodeId switchNode = input.Node;
		bool invert = false;
		const auto links = graph.GetLinks();
		while (true)
		{
			const auto link = std::find_if(links.begin(), links.end(), [&](const GraphLink& item) { return item.To == input; });
			if (link == links.end())
			{
				const auto* node = graph.FindNode(input.Node);
				if (!node) break;
				const auto* pin = registry.FindPin(node->Type, input.Pin);
				const auto value = node->InputValues.find(input.Pin);
				const GraphValue* literal = value != node->InputValues.end() ? &value->second : (pin ? &pin->DefaultValue : nullptr);
				if (!literal || !std::holds_alternative<bool>(*literal)) break;
				outValue = std::get<bool>(*literal) != invert;
				return {};
			}
			const auto* producer = graph.FindNode(link->From.Node);
			if (!producer) break;
			const auto& type = producer->Type;
			if (type.rfind("Variable.Get.", 0) == 0)
			{
				const auto* variable = graph.FindVariable(type.substr(13));
				if (!variable || !variable->Static || !std::holds_alternative<bool>(variable->DefaultValue)) break;
				outValue = std::get<bool>(variable->DefaultValue) != invert;
				return {};
			}
			if (type == "Core.Bool") input = { producer->Id, "value" };
			else if (type == "Core.Reroute.Bool") input = { producer->Id, "In" };
			else if (type == "Logic.Not") { input = { producer->Id, "value" }; invert = !invert; }
			else break;
		}
		return { EGraphError::UnsupportedCompilation, switchNode, "condition", 0, "GRAPH_ERROR_STATIC_SWITCH_NOT_CONSTANT" };
	}

	GraphDiagnostic ResolveInputExpression(
		const Graph& graph, const GraphRegistry& registry,
		GraphPinReference inputPin, EGraphPinType expectedType, EShaderStage stage,
		std::vector<GraphPinReference>& callStack, std::string& outExpression)
	{
		if (std::find(callStack.begin(), callStack.end(), inputPin) != callStack.end() ||
			callStack.size() > graph.GetNodes().size() * 8)
		{
			return { EGraphError::DataCycle, inputPin.Node, inputPin.Pin, 0, "GRAPH_ERROR_SHADER_CYCLE" };
		}

		const auto* node = graph.FindNode(inputPin.Node);
		const auto* pin = node ? registry.FindPin(node->Type, inputPin.Pin) : nullptr;
		if (!pin || pin->Direction != EGraphPinDirection::Input || pin->Type != expectedType)
			return { EGraphError::PinNotFound, inputPin.Node, inputPin.Pin, 0, "GRAPH_ERROR_SHADER_INVALID_INPUT" };

		const auto links = graph.GetLinks();
		const auto link = std::find_if(links.begin(), links.end(),
			[&](const GraphLink& item) { return item.To == inputPin; });

		if (link != links.end())
		{
			callStack.push_back(inputPin);
			const auto result = ResolveProducerOutput(
				graph, registry, link->From, expectedType, stage, callStack, outExpression);
			callStack.pop_back();
			return result;
		}

		const auto overrideValue = node->InputValues.find(inputPin.Pin);
		const auto& value = overrideValue != node->InputValues.end() ? overrideValue->second : pin->DefaultValue;
		return LiteralExpression(value, expectedType, inputPin, outExpression);
	}

	GraphDiagnostic ResolveProducerOutput(
		const Graph& graph, const GraphRegistry& registry,
		GraphPinReference outputPin, EGraphPinType expectedType, EShaderStage stage,
		std::vector<GraphPinReference>& callStack, std::string& outExpression)
	{
		const auto* producer = graph.FindNode(outputPin.Node);
		if (!producer)
			return { EGraphError::PinNotFound, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_INVALID_INPUT" };

		const auto* outPinSchema = registry.FindPin(producer->Type, outputPin.Pin);
		if (!outPinSchema || outPinSchema->Direction != EGraphPinDirection::Output || outPinSchema->Type != expectedType)
			return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };

		const auto& type = producer->Type;
		const auto resolvePin = [&](const char* pinKey, EGraphPinType pinType, std::string& dst)
		{
			return ResolveInputExpression(graph, registry, { outputPin.Node, pinKey }, pinType, stage, callStack, dst);
		};

		if (type.rfind("Variable.Get.", 0) == 0 && type.size() > 13)
		{
			if (outputPin.Pin != "value")
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
			const std::string varName = type.substr(13);
			const auto* variable = graph.FindVariable(varName);
			if (!variable)
				return { EGraphError::PinNotFound, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_INVALID_INPUT" };
			// 정적 변수는 상수 버퍼에 없고 값 그대로 들어간다(머티리얼 Bool 매개변수와 같은 uint 표기).
			if (variable->Static && std::holds_alternative<bool>(variable->DefaultValue))
			{
				outExpression = std::get<bool>(variable->DefaultValue) ? "1u" : "0u";
				return {};
			}
			outExpression = "gMaterial." + SanitizeCustomMemberName(varName);
			return {};
		}

		// 서브그래프 문서를 단독으로 컴파일(미리보기)할 때 입력은 기본값이다. 호출될 때는 펼치기가 이 노드를 리루트로 바꾼다.
		if (type.rfind("Subgraph.Input.", 0) == 0)
		{
			const auto inputs = graph.GetSubgraphInputs();
			const auto input = std::find_if(inputs.begin(), inputs.end(), [&](const GraphSubgraphPin& pin) { return type == Graph::SubgraphInputNodeType(pin.Name); });
			if (outputPin.Pin != "value" || input == inputs.end())
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
			return LiteralExpression(input->DefaultValue, expectedType, outputPin, outExpression);
		}
		if (type.rfind("Subgraph.Call.", 0) == 0)
			return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SUBGRAPH_NOT_LOADED: " + type.substr(14) };

		if (type.rfind("Shader.StaticSwitch", 0) == 0)
		{
			if (outputPin.Pin != "result")
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
			bool condition = false;
			if (const auto result = EvaluateStaticCondition(graph, registry, { outputPin.Node, "condition" }, condition); !result.Succeeded())
				return result;
			// 고르지 않은 쪽은 식을 만들지 않으므로 그 노드는 생성 코드에 들어가지 않는다.
			return resolvePin(condition ? "true" : "false", expectedType, outExpression);
		}

		if (type.rfind("Custom.", 0) == 0)
		{
			const auto* function = graph.FindCustomFunction(type.substr(7));
			if (!function)
				return { EGraphError::UnsupportedCompilation, producer->Id, outputPin.Pin, 0, "GRAPH_ERROR_CUSTOM_FUNCTION_NOT_FOUND: " + type.substr(7) };
			if (outputPin.Pin != "result")
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
			std::string arguments;
			for (const auto& input : function->Inputs)
			{
				std::string argument;
				if (const auto result = resolvePin(input.Name.c_str(), input.Type, argument); !result.Succeeded()) return result;
				arguments += (arguments.empty() ? "" : ", ") + argument;
			}
			outExpression = "GraphCustom_" + function->Name + "(" + arguments + ")";
			return {};
		}

		if (type == "Core.Float" || type == "Core.Float2" || type == "Core.Float3" || type == "Core.Float4")
		{
			if (outputPin.Pin != "result")
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
			return resolvePin("value", expectedType, outExpression);
		}

		if (type.rfind("Core.Reroute.", 0) == 0)
		{
			if (outputPin.Pin != "Out")
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
			return resolvePin("In", expectedType, outExpression);
		}

		if (type.rfind("Terrain.", 0) == 0)
		{
			if (!t_TerrainDomain)
				return { EGraphError::UnsupportedCompilation, producer->Id, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_TERRAIN_DOMAIN_ONLY" };
			if (stage == EShaderStage::Vertex)
				return { EGraphError::UnsupportedCompilation, producer->Id, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_TERRAIN_PIXEL_ONLY" };

			if (type == "Terrain.Slope") { outExpression = "terrainPixel.Slope"; return {}; }
			if (type == "Terrain.Height") { outExpression = "terrainPixel.Height"; return {}; }
			if (type == "Terrain.CliffWeight") { outExpression = "TerrainCliffWeight(terrainPixel)"; return {}; }

			std::string color;
			if (type == "Terrain.LayerBlend")
				color = "TerrainBlendLayers(terrainPixel)";
			else if (type == "Terrain.CliffSample")
				color = "TerrainSampleCliffLayer(terrainPixel)";
			else
			{
				const int layer = TerrainLayerIndex(*producer);
				if (layer < 0)
					return { EGraphError::InvalidDefault, producer->Id, "layer", 0, "GRAPH_ERROR_SHADER_TERRAIN_LAYER_RANGE" };
				if (type == "Terrain.LayerWeight")
				{
					outExpression = "TerrainLayerWeight(terrainPixel, " + std::to_string(layer) + "u)";
					return {};
				}
				color = "TerrainSampleLayer(terrainPixel, " + std::to_string(layer) + "u)";
			}
			outExpression = outputPin.Pin == "rgb" ? "(" + color + ").rgb" : color;
			return {};
		}

		if (type == "Shader.TexCoord0" || type == "Shader.TexCoord1")
		{
			// 지형 정점 셰이더는 두 번째 UV를 내지 않는다.
			if (t_TerrainDomain && type == "Shader.TexCoord1")
				return { EGraphError::UnsupportedCompilation, producer->Id, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_TERRAIN_NO_UV1" };
			if (outputPin.Pin != "uv" || expectedType != EGraphPinType::Float2)
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
			outExpression = type == "Shader.TexCoord0" ? "input.TexCoord" : "input.TexCoord1";
			return {};
		}

		if (type == "Shader.Time")
		{
			if (outputPin.Pin != "time" || expectedType != EGraphPinType::Float)
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
			outExpression = "commonData.Time";
			return {};
		}

		if (type == "Shader.InstanceCustomData")
		{
			// 지형 정점 셰이더(terrainVS)는 인스턴스 버퍼를 쓰지 않으므로 값을 넘기지 않는다.
			if (t_TerrainDomain || t_DecalDomain || t_PostProcessDomain || outputPin.Pin != "data" || expectedType != EGraphPinType::Float4)
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
			outExpression = stage == EShaderStage::Vertex ? "GetInstanceMaterialCustomData(g_Instances[instanceId])" : "input.CustomData";
			return {};
		}

		if (type == "Shader.ParticleColor")
		{
			if (stage == EShaderStage::Vertex)
				return { EGraphError::UnsupportedCompilation, producer->Id, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_NODE_PIXEL_ONLY" };
			if (outputPin.Pin != "color" || expectedType != EGraphPinType::Float4)
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
			outExpression = t_ParticleDomain ? "input.Color" : "float4(1.0f, 1.0f, 1.0f, 1.0f)";
			return {};
		}

		if (type == "Shader.ParticleAge")
		{
			if (stage == EShaderStage::Vertex)
				return { EGraphError::UnsupportedCompilation, producer->Id, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_NODE_PIXEL_ONLY" };
			if (expectedType != EGraphPinType::Float)
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
			if (!t_ParticleDomain)
			{
				if (outputPin.Pin != "normalizedAge" && outputPin.Pin != "age" && outputPin.Pin != "lifetime")
					return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
				outExpression = outputPin.Pin == "lifetime" ? "1.0f" : "0.0f";
				return {};
			}
			if (outputPin.Pin == "normalizedAge") { outExpression = "input.ParticleData.x"; return {}; }
			if (outputPin.Pin == "age") { outExpression = "input.ParticleData.y"; return {}; }
			if (outputPin.Pin == "lifetime") { outExpression = "input.ParticleData.z"; return {}; }
			return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
		}

		if (type == "Shader.ParticleRandom")
		{
			if (stage == EShaderStage::Vertex)
				return { EGraphError::UnsupportedCompilation, producer->Id, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_NODE_PIXEL_ONLY" };
			if (outputPin.Pin != "value" || expectedType != EGraphPinType::Float)
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
			outExpression = t_ParticleDomain ? "input.ParticleData.w" : "0.0f";
			return {};
		}

		if (type == "Shader.Weather")
		{
			if (expectedType != EGraphPinType::Float)
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
			if (outputPin.Pin == "accumulation") { outExpression = "commonData.WeatherParams.x"; return {}; }
			if (outputPin.Pin == "accumulationType") { outExpression = "commonData.WeatherParams.y"; return {}; }
			if (outputPin.Pin == "rainIntensity") { outExpression = "commonData.WeatherParams.z"; return {}; }
			if (outputPin.Pin == "wetness") { outExpression = "commonData.SurfaceWetness"; return {}; }
			return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
		}

		if (type == "Shader.WeatherOcclusion")
		{
			if (outputPin.Pin != "exposure" || expectedType != EGraphPinType::Float)
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
			std::string worldPosExpr = stage == EShaderStage::Vertex ? "worldPosition.xyz" : "input.WorldPos";
			if (HasInputLink(graph, producer->Id, "worldPos"))
				if (auto result = resolvePin("worldPos", EGraphPinType::Float3, worldPosExpr); !result.Succeeded()) return result;
			outExpression = "SampleWeatherOcclusion(" + worldPosExpr + ")";
			return {};
		}

		if (type == "Shader.WorldStamp")
		{
			std::string worldPosExpr = stage == EShaderStage::Vertex ? "worldPosition.xyz" : "input.WorldPos";
			if (HasInputLink(graph, producer->Id, "worldPos"))
				if (auto result = resolvePin("worldPos", EGraphPinType::Float3, worldPosExpr); !result.Succeeded()) return result;
			if (outputPin.Pin == "depth" && expectedType == EGraphPinType::Float)
			{
				outExpression = "SampleWorldStamp(" + worldPosExpr + ").x";
				return {};
			}
			if (outputPin.Pin == "rim" && expectedType == EGraphPinType::Float)
			{
				outExpression = "SampleWorldStamp(" + worldPosExpr + ").y";
				return {};
			}
			if (outputPin.Pin == "normal" && expectedType == EGraphPinType::Float3)
			{
				outExpression = "SampleWorldStampNormal(" + worldPosExpr + ")";
				return {};
			}
			return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
		}

		if (type == "Shader.LiquidSurface")
		{
			if (!t_PostProcessDomain || stage != EShaderStage::Pixel)
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
			if (outputPin.Pin == "hasLiquid" && expectedType == EGraphPinType::Float)
			{
				outExpression = "graphLiquid.HasLiquid";
				return {};
			}
			if (outputPin.Pin == "normal" && expectedType == EGraphPinType::Float3)
			{
				outExpression = "graphLiquid.WorldNormal";
				return {};
			}
			if (outputPin.Pin == "thickness" && expectedType == EGraphPinType::Float)
			{
				outExpression = "graphLiquid.Thickness";
				return {};
			}
			if (outputPin.Pin == "foam" && expectedType == EGraphPinType::Float)
			{
				outExpression = "graphLiquid.Foam";
				return {};
			}
			if (outputPin.Pin == "surfaceGap" && expectedType == EGraphPinType::Float)
			{
				outExpression = "graphLiquid.SurfaceGap";
				return {};
			}
			return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
		}

		if (type == "Shader.GlobalWind")
		{
			if (outputPin.Pin == "direction" && expectedType == EGraphPinType::Float3)
			{
				outExpression = "float3(commonData.FoliageWind.DirectionSpeedStrength.x, 0.0f, commonData.FoliageWind.DirectionSpeedStrength.y)";
				return {};
			}
			if (expectedType == EGraphPinType::Float)
			{
				if (outputPin.Pin == "speed") { outExpression = "commonData.FoliageWind.DirectionSpeedStrength.z"; return {}; }
				if (outputPin.Pin == "strength") { outExpression = "commonData.FoliageWind.DirectionSpeedStrength.w"; return {}; }
			}
			return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
		}

		if (type == "Shader.GlobalParam")
		{
			int paramIndex = 0;
			if (const auto it = producer->InputValues.find("index"); it != producer->InputValues.end())
				if (const auto* val = std::get_if<std::int64_t>(&it->second))
					paramIndex = std::clamp<int>(static_cast<int>(*val), 0, 15);
			const std::string slotExpr = "commonData.GlobalMaterialParams[" + std::to_string(paramIndex) + "]";
			if (outputPin.Pin == "value" && expectedType == EGraphPinType::Float4) { outExpression = slotExpr; return {}; }
			if (expectedType == EGraphPinType::Float &&
				(outputPin.Pin == "x" || outputPin.Pin == "y" || outputPin.Pin == "z" || outputPin.Pin == "w"))
			{
				outExpression = slotExpr + "." + outputPin.Pin;
				return {};
			}
			return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
		}

		if (type == "Shader.WorldPosition")
		{
			if (outputPin.Pin != "position" || expectedType != EGraphPinType::Float3)
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
			outExpression = stage == EShaderStage::Vertex ? "worldPosition.xyz" : "input.WorldPos";
			return {};
		}

		if (type == "Shader.WorldNormal")
		{
			if (outputPin.Pin != "normal" || expectedType != EGraphPinType::Float3)
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
			outExpression = stage == EShaderStage::Vertex ? "worldNormal" : "normalize(input.Normal)";
			return {};
		}

		if (type == "Shader.ViewDirection")
		{
			if (outputPin.Pin != "direction" || expectedType != EGraphPinType::Float3)
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
			outExpression = stage == EShaderStage::Vertex
				? "normalize(commonData.CameraPos - worldPosition.xyz)"
				: "normalize(commonData.CameraPos - input.WorldPos)";
			return {};
		}

		if (type == "Shader.Fresnel")
		{
			if (outputPin.Pin != "result" || expectedType != EGraphPinType::Float)
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };

			std::string normalExpr = stage == EShaderStage::Vertex ? "worldNormal" : "normalize(input.Normal)";
			if (HasInputLink(graph, producer->Id, "normal"))
			{
				auto res = resolvePin("normal", EGraphPinType::Float3, normalExpr);
				if (!res.Succeeded()) return res;
			}

			std::string viewExpr = stage == EShaderStage::Vertex
				? "normalize(commonData.CameraPos - worldPosition.xyz)"
				: "normalize(commonData.CameraPos - input.WorldPos)";
			if (HasInputLink(graph, producer->Id, "viewDir"))
			{
				auto res = resolvePin("viewDir", EGraphPinType::Float3, viewExpr);
				if (!res.Succeeded()) return res;
			}

			std::string powerExpr;
			auto res = resolvePin("power", EGraphPinType::Float, powerExpr);
			if (!res.Succeeded()) return res;

			outExpression = "pow(1.0f - saturate(dot(normalize(" + normalExpr + "), normalize(" + viewExpr + "))), " + powerExpr + ")";
			return {};
		}

		if (type == "Shader.TextureSample")
		{
			if (stage == EShaderStage::Vertex)
				return { EGraphError::UnsupportedCompilation, producer->Id, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_TEXTURE_SAMPLE_PIXEL_ONLY" };

			const int slot = GraphTextureSlot(*producer);
			if (slot < 0)
				return { EGraphError::InvalidDefault, producer->Id, "slot", 0, "GRAPH_ERROR_SHADER_TEXTURE_SLOT_RANGE" };

			std::string uv = "input.TexCoord";
			if (HasInputLink(graph, producer->Id, "uv"))
			{
				auto result = resolvePin("uv", EGraphPinType::Float2, uv);
				if (!result.Succeeded()) return result;
			}

			const int mode = GraphTextureMode(*producer);
			if (mode < 0)
				return { EGraphError::InvalidDefault, producer->Id, "mode", 0, "GRAPH_ERROR_SHADER_TEXTURE_SAMPLE_MODE" };
			// 방식 1·2는 LOD 또는 UV 미분을 직접 받는다(POM으로 바뀐 UV, 화면 미분이 없는 반복문 안).
			std::string arguments = uv;
			if (mode == 1)
			{
				std::string lod;
				if (auto result = resolvePin("lod", EGraphPinType::Float, lod); !result.Succeeded()) return result;
				arguments += ", " + lod;
			}
			else if (mode == 2)
			{
				std::string uvDx, uvDy;
				if (auto result = resolvePin("ddx", EGraphPinType::Float2, uvDx); !result.Succeeded()) return result;
				if (auto result = resolvePin("ddy", EGraphPinType::Float2, uvDy); !result.Succeeded()) return result;
				arguments += ", " + uvDx + ", " + uvDy;
			}
			const char* modeSuffix = mode == 1 ? "Level" : mode == 2 ? "Grad" : "";
			// Shader.Sampler가 연결되면 그 노드에 배정한 레지스터의 샘플러를 첫 인자로 넘기는 S 함수를 부른다.
			std::string samplerSuffix;
			if (const GraphNodeId samplerNode = LinkedSamplerNode(graph, producer->Id); samplerNode != 0)
			{
				const auto reg = BuildGraphSamplerPlan(graph).Find(samplerNode);
				if (!reg)
					return { EGraphError::InvalidDocument, samplerNode, "sampler", 0, "GRAPH_ERROR_SHADER_SAMPLER_LIMIT" };
				samplerSuffix = "S";
				arguments = GraphNodeSamplerName(*reg) + ", " + arguments;
			}
			const std::string sampleCall = "SampleGraphTexture" + std::string(modeSuffix) + std::to_string(slot) + samplerSuffix + "(" + arguments + ")";
			if (outputPin.Pin == "rgba")
			{
				if (expectedType != EGraphPinType::Float4)
					return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
				outExpression = sampleCall;
			}
			else if (outputPin.Pin == "rgb")
			{
				if (expectedType != EGraphPinType::Float3)
					return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
				outExpression = "(" + sampleCall + ").rgb";
			}
			else if (outputPin.Pin == "normal")
			{
				if (expectedType != EGraphPinType::Float3)
					return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
				outExpression = "SampleGraphTextureNormal" + std::string(modeSuffix) + std::to_string(slot) + samplerSuffix + "(" + arguments + ")";
			}
			else if (outputPin.Pin == "r")
			{
				if (expectedType != EGraphPinType::Float)
					return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
				outExpression = "(" + sampleCall + ").r";
			}
			else if (outputPin.Pin == "g")
			{
				if (expectedType != EGraphPinType::Float)
					return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
				outExpression = "(" + sampleCall + ").g";
			}
			else if (outputPin.Pin == "b")
			{
				if (expectedType != EGraphPinType::Float)
					return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
				outExpression = "(" + sampleCall + ").b";
			}
			else if (outputPin.Pin == "a")
			{
				if (expectedType != EGraphPinType::Float)
					return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
				outExpression = "(" + sampleCall + ").a";
			}
			else
			{
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
			}
			return {};
		}

		if (type == "Shader.ObjectPosition")
		{
			if (outputPin.Pin != "position" || expectedType != EGraphPinType::Float3)
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
			// 지형 정점 셰이더(terrainVS)는 인스턴스 행렬을 쓰지 않는다.
			if (stage != EShaderStage::Vertex || t_TerrainDomain)
				return { EGraphError::UnsupportedCompilation, producer->Id, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_NODE_VERTEX_ONLY" };
			outExpression = "float3(world[0][3], world[1][3], world[2][3])"; // 생성 VS의 mul(world, v) 열 벡터 규칙
			return {};
		}

		if (type == "Shader.ObjectBounds")
		{
			if (t_TerrainDomain || t_DecalDomain || t_PostProcessDomain)
				return { EGraphError::UnsupportedCompilation, producer->Id, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_NODE_DOMAIN_UNSUPPORTED" };
			if (expectedType != EGraphPinType::Float3)
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
			const std::string boundsMin = "graphObjectBoundsMin", boundsMax = "graphObjectBoundsMax";
			const std::string& pin = outputPin.Pin;
			if (pin == "localMin") outExpression = boundsMin;
			else if (pin == "localMax") outExpression = boundsMax;
			else if (pin == "localSize") outExpression = "(" + boundsMax + " - " + boundsMin + ")";
			else if (pin == "worldCenter" || pin == "worldExtents")
			{
				// 인스턴스 월드 행렬은 정점 단계에만 있다(생성 VS의 world, mul(world, v) 열 벡터 규칙).
				if (stage != EShaderStage::Vertex)
					return { EGraphError::UnsupportedCompilation, producer->Id, pin, 0, "GRAPH_ERROR_SHADER_NODE_VERTEX_ONLY" };
				outExpression = pin == "worldCenter"
					? "mul(world, float4((" + boundsMin + " + " + boundsMax + ") * 0.5f, 1.0f)).xyz"
					: "mul(abs((float3x3)world), (" + boundsMax + " - " + boundsMin + ") * 0.5f)";
			}
			else
				return { EGraphError::UnsupportedCompilation, outputPin.Node, pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
			return {};
		}

		if (type == "Shader.SceneDepth" || type == "Shader.DepthFade")
		{
			if (stage == EShaderStage::Vertex)
				return { EGraphError::UnsupportedCompilation, producer->Id, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_NODE_PIXEL_ONLY" };
			// 후처리는 장면 깊이만 읽는다(깊이 페이드는 그릴 표면이 없다).
			if (!t_ForwardTransparentDomain && !(t_PostProcessDomain && type == "Shader.SceneDepth"))
				return { EGraphError::UnsupportedCompilation, producer->Id, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_FORWARD_TRANSPARENT_ONLY" };
			if (expectedType != EGraphPinType::Float || outputPin.Pin != (type == "Shader.SceneDepth" ? "depth" : "fade"))
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
			if (type == "Shader.SceneDepth")
			{
				std::string uv = "screenUV";
				if (HasInputLink(graph, producer->Id, "uv"))
					if (auto result = resolvePin("uv", EGraphPinType::Float2, uv); !result.Succeeded()) return result;
				outExpression = "GraphSceneDepth(" + uv + ")";
				return {};
			}
			std::string distance;
			if (auto result = resolvePin("distance", EGraphPinType::Float, distance); !result.Succeeded()) return result;
			outExpression = "GraphDepthFade(screenUV, input.WorldPos, " + distance + ")";
			return {};
		}

		if (type == "Shader.ScreenUV")
		{
			if (stage == EShaderStage::Vertex)
				return { EGraphError::UnsupportedCompilation, producer->Id, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_SCREEN_UV_PIXEL_ONLY" };
			if (!t_ForwardTransparentDomain && !t_PostProcessDomain)
				return { EGraphError::UnsupportedCompilation, producer->Id, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_FORWARD_TRANSPARENT_ONLY" };
			if (outputPin.Pin != "uv" || expectedType != EGraphPinType::Float2)
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };

			outExpression = "screenUV";
			return {};
		}

		if (type == "Shader.SceneColor")
		{
			if (stage == EShaderStage::Vertex)
				return { EGraphError::UnsupportedCompilation, producer->Id, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_SCENE_COLOR_PIXEL_ONLY" };
			if (!t_ForwardTransparentDomain && !t_PostProcessDomain)
				return { EGraphError::UnsupportedCompilation, producer->Id, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_FORWARD_TRANSPARENT_ONLY" };

			std::string uv = "screenUV";
			if (HasInputLink(graph, producer->Id, "uv"))
			{
				auto result = resolvePin("uv", EGraphPinType::Float2, uv);
				if (!result.Succeeded()) return result;
			}

			const std::string sampleCall = "SampleSceneColor(" + uv + ", screenUV)";
			if (outputPin.Pin == "rgba")
			{
				if (expectedType != EGraphPinType::Float4)
					return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
				outExpression = sampleCall;
			}
			else if (outputPin.Pin == "rgb")
			{
				if (expectedType != EGraphPinType::Float3)
					return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
				outExpression = "(" + sampleCall + ").rgb";
			}
			else if (outputPin.Pin == "r")
			{
				if (expectedType != EGraphPinType::Float)
					return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
				outExpression = "(" + sampleCall + ").r";
			}
			else if (outputPin.Pin == "g")
			{
				if (expectedType != EGraphPinType::Float)
					return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
				outExpression = "(" + sampleCall + ").g";
			}
			else if (outputPin.Pin == "b")
			{
				if (expectedType != EGraphPinType::Float)
					return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
				outExpression = "(" + sampleCall + ").b";
			}
			else if (outputPin.Pin == "a")
			{
				if (expectedType != EGraphPinType::Float)
					return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
				outExpression = "(" + sampleCall + ").a";
			}
			else
			{
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
			}
			return {};
		}

		// 셰이더 노드 저장소(엔진 기본 식·플러그인 노드): 출력 핀의 식 템플릿에 입력 식을 끼워 넣는다.
		if (const auto* definition = ShaderNodeLibrary::Get().Find(type))
		{
			const auto output = std::find_if(definition->Outputs.begin(), definition->Outputs.end(),
				[&](const auto& item) { return item.first == outputPin.Pin; });
			const auto* schema = registry.Find(type);
			if (output == definition->Outputs.end() || !schema)
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
			if (definition->PixelOnly && stage == EShaderStage::Vertex)
				return { EGraphError::UnsupportedCompilation, producer->Id, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_NODE_PIXEL_ONLY" };

			const std::string hoistName = "graphNode" + std::to_string(producer->Id) + "_" + outputPin.Pin;
			if (definition->Hoist && t_HoistedLocals && std::any_of(t_HoistedLocals->begin(), t_HoistedLocals->end(),
				[&](const auto& local) { return local.first == hoistName; }))
			{
				outExpression = hoistName;
				return {};
			}

			std::string text = output->second;
			for (const auto& key : definition->TextureSlotPins)
			{
				const int slot = LibraryTextureSlot(*producer, *definition, key);
				if (slot < 0)
					return { EGraphError::InvalidDefault, producer->Id, key, 0, "GRAPH_ERROR_SHADER_TEXTURE_SLOT_RANGE" };
				if (definition->TextureType != "Texture2D" && (slot == 0 || GraphSlotTextureType(graph, slot) != definition->TextureType))
					return { EGraphError::InvalidDefault, producer->Id, key, 0, "GRAPH_ERROR_SHADER_TEXTURE_SLOT_TYPE_CONFLICT" };
				ReplaceAll(text, "{" + key + ".texture}", GraphTextureName(slot));
				ReplaceAll(text, "{" + key + ".sampler}", GraphSamplerName(slot));
				ReplaceAll(text, "{" + key + ".index}", std::to_string(slot));
				ReplaceAll(text, "{" + key + ".bound}",
					"((gMaterial.materialFlags & " + std::to_string(MaterialTextureFlag(static_cast<uint32>(slot))) + "u) != 0u)");
			}
			for (const auto& pin : schema->Pins)
			{
				if (pin.Direction != EGraphPinDirection::Input) continue;
				const std::string placeholder = "{" + pin.Key + "}";
				if (text.find(placeholder) == std::string::npos) continue;
				std::string input;
				const auto fallback = std::find_if(definition->DefaultExpressions.begin(), definition->DefaultExpressions.end(),
					[&](const auto& item) { return item.first == pin.Key; });
				if (fallback != definition->DefaultExpressions.end() && !HasInputLink(graph, producer->Id, pin.Key))
					input = fallback->second;
				else if (const auto res = ResolveInputExpression(graph, registry, { outputPin.Node, pin.Key }, pin.Type, stage, callStack, input);
					!res.Succeeded())
					return res;
				ReplaceAll(text, placeholder, "(" + input + ")");
			}
			// 템플릿의 핀 키가 스키마와 다르면 자리표시가 남는다(HLSL 식에는 중괄호가 없다).
			if (text.find('{') != std::string::npos)
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
			outExpression = "(" + text + ")";
			if (definition->Hoist && t_HoistedLocals)
			{
				t_HoistedLocals->emplace_back(hoistName, std::string(HlslTypeForPin(outPinSchema->Type)) + " " + hoistName + " = " + outExpression + ";\n");
				outExpression = hoistName;
			}
			return {};
		}

		// 이항 산술 연산 (+, -, *, /)
		auto tryBinaryOp = [&](const char* op, EGraphPinType operandType) -> std::optional<GraphDiagnostic>
		{
			if (outputPin.Pin != "result" || expectedType != operandType)
				return GraphDiagnostic{ EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };

			std::string a, b;
			auto res = resolvePin("a", operandType, a);
			if (!res.Succeeded()) return res;
			res = resolvePin("b", operandType, b);
			if (!res.Succeeded()) return res;

			outExpression = "(" + a + op + b + ")";
			return GraphDiagnostic{};
		};

		if (type == "Math.AddFloat")      return *tryBinaryOp(" + ", EGraphPinType::Float);
		if (type == "Math.SubtractFloat") return *tryBinaryOp(" - ", EGraphPinType::Float);
		if (type == "Math.MultiplyFloat") return *tryBinaryOp(" * ", EGraphPinType::Float);
		if (type == "Math.DivideFloat")   return *tryBinaryOp(" / ", EGraphPinType::Float);
		if (type == "Math.AddFloat2")      return *tryBinaryOp(" + ", EGraphPinType::Float2);
		if (type == "Math.SubtractFloat2") return *tryBinaryOp(" - ", EGraphPinType::Float2);
		if (type == "Math.MultiplyFloat2") return *tryBinaryOp(" * ", EGraphPinType::Float2);
		if (type == "Math.AddFloat3")      return *tryBinaryOp(" + ", EGraphPinType::Float3);
		if (type == "Math.SubtractFloat3") return *tryBinaryOp(" - ", EGraphPinType::Float3);
		if (type == "Math.MultiplyFloat3") return *tryBinaryOp(" * ", EGraphPinType::Float3);
		if (type == "Math.AddFloat4")      return *tryBinaryOp(" + ", EGraphPinType::Float4);
		if (type == "Math.SubtractFloat4") return *tryBinaryOp(" - ", EGraphPinType::Float4);
		if (type == "Math.MultiplyFloat4") return *tryBinaryOp(" * ", EGraphPinType::Float4);

		if (type == "Math.ScaleFloat3" || type == "Math.ScaleFloat4")
		{
			const auto vecType = (type == "Math.ScaleFloat3") ? EGraphPinType::Float3 : EGraphPinType::Float4;
			if (outputPin.Pin != "result" || expectedType != vecType)
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };

			std::string value, scale;
			auto res = resolvePin("value", vecType, value);
			if (!res.Succeeded()) return res;
			res = resolvePin("scale", EGraphPinType::Float, scale);
			if (!res.Succeeded()) return res;

			outExpression = "(" + value + " * " + scale + ")";
			return {};
		}

		// 단항 HLSL 내장 함수
		auto tryUnaryFn = [&](const char* fn, EGraphPinType pinType) -> GraphDiagnostic
		{
			if (outputPin.Pin != "result" || expectedType != pinType)
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };

			std::string val;
			auto res = resolvePin("value", pinType, val);
			if (!res.Succeeded()) return res;

			outExpression = std::string(fn) + "(" + val + ")";
			return {};
		};

		if (type == "Math.SaturateFloat")   return tryUnaryFn("saturate", EGraphPinType::Float);
		if (type == "Math.AbsFloat")        return tryUnaryFn("abs", EGraphPinType::Float);
		if (type == "Math.SinFloat")        return tryUnaryFn("sin", EGraphPinType::Float);
		if (type == "Math.CosFloat")        return tryUnaryFn("cos", EGraphPinType::Float);
		if (type == "Math.NormalizeFloat2") return tryUnaryFn("normalize", EGraphPinType::Float2);
		if (type == "Math.NormalizeFloat3") return tryUnaryFn("normalize", EGraphPinType::Float3);
		if (type == "Math.NormalizeFloat4") return tryUnaryFn("normalize", EGraphPinType::Float4);

		// 이항 HLSL 내장 함수
		auto tryBinaryFn = [&](const char* fn, const char* pin0, const char* pin1,
			EGraphPinType argType, EGraphPinType retType) -> GraphDiagnostic
		{
			if (outputPin.Pin != "result" || expectedType != retType)
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };

			std::string p0, p1;
			auto res = resolvePin(pin0, argType, p0);
			if (!res.Succeeded()) return res;
			res = resolvePin(pin1, argType, p1);
			if (!res.Succeeded()) return res;

			outExpression = std::string(fn) + "(" + p0 + ", " + p1 + ")";
			return {};
		};

		if (type == "Math.MinFloat")  return tryBinaryFn("min", "a", "b", EGraphPinType::Float, EGraphPinType::Float);
		if (type == "Math.MaxFloat")  return tryBinaryFn("max", "a", "b", EGraphPinType::Float, EGraphPinType::Float);
		if (type == "Math.PowFloat")  return tryBinaryFn("pow", "base", "exponent", EGraphPinType::Float, EGraphPinType::Float);
		if (type == "Math.StepFloat") return tryBinaryFn("step", "edge", "value", EGraphPinType::Float, EGraphPinType::Float);
		if (type == "Math.DotFloat2") return tryBinaryFn("dot", "a", "b", EGraphPinType::Float2, EGraphPinType::Float);
		if (type == "Math.DotFloat3") return tryBinaryFn("dot", "a", "b", EGraphPinType::Float3, EGraphPinType::Float);
		if (type == "Math.DotFloat4") return tryBinaryFn("dot", "a", "b", EGraphPinType::Float4, EGraphPinType::Float);

		// 삼항 HLSL 내장 함수
		auto tryTernaryFn = [&](const char* fn, const char* pin0, EGraphPinType type0,
			const char* pin1, EGraphPinType type1, const char* pin2, EGraphPinType type2,
			EGraphPinType retType) -> GraphDiagnostic
		{
			if (outputPin.Pin != "result" || expectedType != retType)
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };

			std::string p0, p1, p2;
			auto res = resolvePin(pin0, type0, p0);
			if (!res.Succeeded()) return res;
			res = resolvePin(pin1, type1, p1);
			if (!res.Succeeded()) return res;
			res = resolvePin(pin2, type2, p2);
			if (!res.Succeeded()) return res;

			outExpression = std::string(fn) + "(" + p0 + ", " + p1 + ", " + p2 + ")";
			return {};
		};

		if (type == "Math.LerpFloat")
			return tryTernaryFn("lerp", "a", EGraphPinType::Float, "b", EGraphPinType::Float, "t", EGraphPinType::Float, EGraphPinType::Float);
		if (type == "Math.LerpFloat2")
			return tryTernaryFn("lerp", "a", EGraphPinType::Float2, "b", EGraphPinType::Float2, "t", EGraphPinType::Float, EGraphPinType::Float2);
		if (type == "Math.LerpFloat3")
			return tryTernaryFn("lerp", "a", EGraphPinType::Float3, "b", EGraphPinType::Float3, "t", EGraphPinType::Float, EGraphPinType::Float3);
		if (type == "Math.LerpFloat4")
			return tryTernaryFn("lerp", "a", EGraphPinType::Float4, "b", EGraphPinType::Float4, "t", EGraphPinType::Float, EGraphPinType::Float4);
		if (type == "Math.ClampFloat")
			return tryTernaryFn("clamp", "value", EGraphPinType::Float, "minimum", EGraphPinType::Float, "maximum", EGraphPinType::Float, EGraphPinType::Float);
		if (type == "Math.SmoothStepFloat")
			return tryTernaryFn("smoothstep", "edge0", EGraphPinType::Float, "edge1", EGraphPinType::Float, "value", EGraphPinType::Float, EGraphPinType::Float);

		if (type == "Math.MakeFloat3")
		{
			if (outputPin.Pin != "result" || expectedType != EGraphPinType::Float3)
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };

			std::string x, y, z;
			auto res = resolvePin("x", EGraphPinType::Float, x);
			if (!res.Succeeded()) return res;
			res = resolvePin("y", EGraphPinType::Float, y);
			if (!res.Succeeded()) return res;
			res = resolvePin("z", EGraphPinType::Float, z);
			if (!res.Succeeded()) return res;

			outExpression = "float3(" + x + ", " + y + ", " + z + ")";
			return {};
		}

		if (type == "Math.MakeFloat4")
		{
			if (outputPin.Pin != "result" || expectedType != EGraphPinType::Float4)
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };

			std::string x, y, z, w;
			auto res = resolvePin("x", EGraphPinType::Float, x);
			if (!res.Succeeded()) return res;
			res = resolvePin("y", EGraphPinType::Float, y);
			if (!res.Succeeded()) return res;
			res = resolvePin("z", EGraphPinType::Float, z);
			if (!res.Succeeded()) return res;
			res = resolvePin("w", EGraphPinType::Float, w);
			if (!res.Succeeded()) return res;

			outExpression = "float4(" + x + ", " + y + ", " + z + ", " + w + ")";
			return {};
		}

		if (type == "Math.BreakFloat3")
		{
			if (expectedType != EGraphPinType::Float)
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };

			if (!HasInputLink(graph, outputPin.Node, "value"))
			{
				const auto overrideValue = producer->InputValues.find("value");
				const auto* pin = registry.FindPin(type, "value");
				const auto& val = overrideValue != producer->InputValues.end() ? overrideValue->second : pin->DefaultValue;
				if (!IsFiniteGraphValue(val) || !GraphValueMatchesType(val, EGraphPinType::Float3))
					return { EGraphError::InvalidDefault, outputPin.Node, "value", 0, "GRAPH_ERROR_SHADER_INVALID_COLOR" };

				const auto& arr = std::get<std::array<float, 3>>(val);
				float ch = 0.0f;
				if (outputPin.Pin == "x") ch = arr[0];
				else if (outputPin.Pin == "y") ch = arr[1];
				else if (outputPin.Pin == "z") ch = arr[2];
				else return { EGraphError::PinNotFound, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_INVALID_INPUT" };

				outExpression = FormatFloat(ch);
				return {};
			}

			std::string vecExpr;
			const auto res = resolvePin("value", EGraphPinType::Float3, vecExpr);
			if (!res.Succeeded()) return res;

			outExpression = "(" + vecExpr + ")." + outputPin.Pin;
			return {};
		}

		if (type == "Math.BreakFloat4")
		{
			if (expectedType != EGraphPinType::Float)
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };

			if (!HasInputLink(graph, outputPin.Node, "value"))
			{
				const auto overrideValue = producer->InputValues.find("value");
				const auto* pin = registry.FindPin(type, "value");
				const auto& val = overrideValue != producer->InputValues.end() ? overrideValue->second : pin->DefaultValue;
				if (!IsFiniteGraphValue(val) || !GraphValueMatchesType(val, EGraphPinType::Float4))
					return { EGraphError::InvalidDefault, outputPin.Node, "value", 0, "GRAPH_ERROR_SHADER_INVALID_COLOR" };

				const auto& arr = std::get<std::array<float, 4>>(val);
				float ch = 0.0f;
				if (outputPin.Pin == "x") ch = arr[0];
				else if (outputPin.Pin == "y") ch = arr[1];
				else if (outputPin.Pin == "z") ch = arr[2];
				else if (outputPin.Pin == "w") ch = arr[3];
				else return { EGraphError::PinNotFound, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_INVALID_INPUT" };

				outExpression = FormatFloat(ch);
				return {};
			}

			std::string vecExpr;
			const auto res = resolvePin("value", EGraphPinType::Float4, vecExpr);
			if (!res.Succeeded()) return res;

			outExpression = "(" + vecExpr + ")." + outputPin.Pin;
			return {};
		}

		return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
	}

	GraphDiagnostic ResolveShaderOutputColor(const Graph& graph, const GraphRegistry& registry,
		ShaderOutputs& outputs, std::vector<GraphPinReference>& callStack, std::string& outColor)
	{
		const auto diagnostic = ValidateShaderGraph(graph, registry, outputs);
		if (!diagnostic.Succeeded()) return diagnostic;

		// 연결이 없으면 핀 기본값. 표면 출력이 없는 머티리얼(Vertex·Displacement만)은 흰색.
		const char* colorPin = outputs.Color ? "color" : "baseColor";
		const auto* owner = outputs.Owner(registry, colorPin);
		if (!owner)
		{
			outColor = FormatFloat4({ 1.0f, 1.0f, 1.0f, 1.0f });
			return {};
		}
		return ResolveInputExpression(graph, registry, { owner->Id, colorPin },
			EGraphPinType::Float4, EShaderStage::Pixel, callStack, outColor);
	}
}
