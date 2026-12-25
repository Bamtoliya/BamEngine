#include "TerrainUtility.h"
#include "Vertex.h"
#include "TerrainComponent.h"
#include "RenderCommands.h"
#include "FoliageAppearance.h"
#include "FoliageRenderData.h"
#include "Model.h"
#include "MaterialInterface.h"
#include "MaterialInstance.h"
#include "LandscapeComponent.h"
#include "HierarchyComponent.h"
#include "TransformComponent.h"
#include "WorldComponents.h"
#include "ComponentEnable.h"
#include "SplineComponent.h"
#include "SplineCurve.h"
#include <stb_image.h>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>
#include <filesystem>
#include <fstream>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <functional>
#include <tuple>
#include <type_traits>
#include <optional>
#include <cwctype>
#include <vector>

namespace
{
	bool TryGetHeightmapSize(uint32 resolution, uint32& axisCount, std::size_t& sampleCount)
	{
		if (resolution == 0) return false;
		const uint64 axis = static_cast<uint64>(resolution) + 1;
		const uint64 maxSamples = (std::numeric_limits<uint32>::max)() / sizeof(f32);
		if (axis > maxSamples / axis) return false;
		axisCount = static_cast<uint32>(axis);
		sampleCount = static_cast<std::size_t>(axis * axis);
		return true;
	}
	bool TryGetHeightDataLayout(const Engine::TerrainComponent& terrain, uint32& axisCount, std::size_t& sampleCount)
	{
		return TryGetHeightmapSize(terrain.Resolution, axisCount, sampleCount) &&
			terrain.HeightData.size() == sampleCount;
	}

	// ── 하이트맵 입출력 (16비트, UTF-8 경로) ──
	// 파일은 넓은 문자 경로로 직접 읽고 쓴다. stb의 파일 함수는 char* 경로(ACP)를 써서 한글 경로에서 실패한다.
	bool IsRawHeightmap(const std::filesystem::path& path)
	{
		auto ext = path.extension().wstring();
		for (auto& ch : ext) ch = static_cast<wchar_t>(std::towlower(ch));
		return ext == L".raw" || ext == L".r16";
	}

	bool ReadFileBytes(const std::filesystem::path& path, std::vector<unsigned char>& bytes)
	{
		std::ifstream file(path, std::ios::binary | std::ios::ate);
		if (!file) return false;
		const auto size = static_cast<std::streamoff>(file.tellg());
		if (size <= 0 || size > (std::numeric_limits<int>::max)()) return false;
		bytes.resize(static_cast<std::size_t>(size));
		file.seekg(0);
		return static_cast<bool>(file.read(reinterpret_cast<char*>(bytes.data()), size));
	}

	// 높이 이미지: 값은 0~1, 가로·세로가 다를 수 있다.
	struct HeightImage
	{
		int Width = 0;
		int Height = 0;
		std::vector<float> Values;
	};

	bool DecodeHeightImage(const std::filesystem::path& path, HeightImage& image)
	{
		std::vector<unsigned char> bytes;
		if (!ReadFileBytes(path, bytes)) return false;

		if (IsRawHeightmap(path))
		{
			// RAW: 리틀 엔디언 uint16 정사각형(머리말 없음). 한 변은 파일 크기에서 구한다.
			if (bytes.size() % 2 != 0) return false;
			const std::size_t count = bytes.size() / 2;
			const auto side = static_cast<std::size_t>(std::llround(std::sqrt(static_cast<double>(count))));
			if (side < 2 || side * side != count) return false;
			image.Width = image.Height = static_cast<int>(side);
			image.Values.resize(count);
			for (std::size_t i = 0; i < count; ++i)
				image.Values[i] = static_cast<float>(bytes[i * 2] | (bytes[i * 2 + 1] << 8)) / 65535.0f;
			return true;
		}

		// PNG 등: 8비트 이미지도 16비트로 넓혀 읽으므로 같은 경로로 처리한다.
		int width = 0;
		int height = 0;
		int channels = 0;
		stbi_us* pixels = stbi_load_16_from_memory(bytes.data(), static_cast<int>(bytes.size()), &width, &height, &channels, 1);
		if (!pixels || width <= 0 || height <= 0)
		{
			if (pixels) stbi_image_free(pixels);
			return false;
		}
		image.Width = width;
		image.Height = height;
		image.Values.resize(static_cast<std::size_t>(width) * height);
		for (std::size_t i = 0; i < image.Values.size(); ++i)
			image.Values[i] = static_cast<float>(pixels[i]) / 65535.0f;
		stbi_image_free(pixels);
		return true;
	}

	void AppendBigEndian32(std::vector<unsigned char>& out, uint32 value)
	{
		for (int shift = 24; shift >= 0; shift -= 8) out.push_back(static_cast<unsigned char>(value >> shift));
	}

	void AppendPngChunk(std::vector<unsigned char>& out, const char* type, const unsigned char* data, std::size_t size)
	{
		AppendBigEndian32(out, static_cast<uint32>(size));
		const std::size_t typeStart = out.size();
		out.insert(out.end(), type, type + 4);
		if (size > 0) out.insert(out.end(), data, data + size);
		const unsigned int crc = stbiw__crc32(out.data() + typeStart, static_cast<int>(size + 4));
		AppendBigEndian32(out, crc);
	}

	// 16비트 그레이스케일 PNG(색 형식 0, 비트 깊이 16). stb_image_write는 8비트만 쓰므로 압축과 CRC만 빌려 직접 조립한다.
	bool EncodeGray16Png(const std::vector<uint16>& samples, int side, std::vector<unsigned char>& png)
	{
		const std::size_t rowBytes = static_cast<std::size_t>(side) * 2 + 1;
		std::vector<unsigned char> filtered(rowBytes * side);
		for (int y = 0; y < side; ++y)
		{
			unsigned char* row = filtered.data() + rowBytes * y;
			row[0] = 0; // 필터 없음
			for (int x = 0; x < side; ++x)
			{
				const uint16 value = samples[static_cast<std::size_t>(y) * side + x];
				row[1 + x * 2] = static_cast<unsigned char>(value >> 8);
				row[2 + x * 2] = static_cast<unsigned char>(value & 0xFF);
			}
		}

		int zlibSize = 0;
		unsigned char* zlib = stbi_zlib_compress(filtered.data(), static_cast<int>(filtered.size()), &zlibSize, 8);
		if (!zlib || zlibSize <= 0) return false;

		static constexpr unsigned char signature[] = { 137, 80, 78, 71, 13, 10, 26, 10 };
		png.assign(std::begin(signature), std::end(signature));
		std::vector<unsigned char> header;
		AppendBigEndian32(header, static_cast<uint32>(side));
		AppendBigEndian32(header, static_cast<uint32>(side));
		header.insert(header.end(), { 16, 0, 0, 0, 0 }); // 비트 깊이 16, 그레이스케일, 압축·필터·인터레이스 기본
		AppendPngChunk(png, "IHDR", header.data(), header.size());
		AppendPngChunk(png, "IDAT", zlib, static_cast<std::size_t>(zlibSize));
		AppendPngChunk(png, "IEND", nullptr, 0);
		STBIW_FREE(zlib);
		return true;
	}
	// ── 1. 레이아웃 구조체 먼저 선언 ──
	struct TerrainGridMeshLayout
	{
		uint32 Columns = 0;
		uint32 Rows = 0;
		uint32 VertexCount = 0;
		uint32 IndexCount = 0;
	};
	bool TryGetTerrainGridMeshLayout(uint32 segmentsX, uint32 segmentsZ, TerrainGridMeshLayout& layout)
	{
		if (segmentsX == 0 || segmentsZ == 0)
			return false;
		constexpr uint64 maxBytes = (std::numeric_limits<uint32>::max)();
		constexpr uint64 maxVertices = maxBytes / std::max(sizeof(Engine::VertexPosition), sizeof(Engine::VertexMaterial));
		constexpr uint64 maxQuads = maxBytes / (6 * sizeof(uint32));
		const uint64 columns = static_cast<uint64>(segmentsX) + 1;
		const uint64 rows = static_cast<uint64>(segmentsZ) + 1;
		const uint64 quads = static_cast<uint64>(segmentsX) * segmentsZ;
		if (columns > maxVertices / rows || quads > maxQuads)
			return false;
		layout.Columns = static_cast<uint32>(columns);
		layout.Rows = static_cast<uint32>(rows);
		layout.VertexCount = static_cast<uint32>(columns * rows);
		layout.IndexCount = static_cast<uint32>(quads * 6);
		return true;
	}
	// ── 2. TerrainGridMeshLayout 이후에 DDC 캐시 헬퍼 선언 ──
	constexpr uint32_t TERRAIN_GRID_MAGIC = 0x43475442; // "BTGC" (Bam Terrain Grid Cache)
	constexpr uint32_t TERRAIN_GRID_VERSION = 2;
	std::filesystem::path GetTerrainGridCachePath(float width, float length,
		uint32 segmentsX, uint32 segmentsZ, bool reverseWinding)
	{
		std::error_code ec;
		uint64_t hash = 14695981039346656037ULL;
		auto hashCombine = [&hash](const void* data, size_t size)
			{
				const auto* bytes = static_cast<const uint8_t*>(data);
				for (size_t i = 0; i < size; ++i)
				{
					hash ^= bytes[i];
					hash *= 1099511628211ULL;
				}
			};

		hashCombine(&width, sizeof(width));
		hashCombine(&length, sizeof(length));
		hashCombine(&segmentsX, sizeof(segmentsX));
		hashCombine(&segmentsZ, sizeof(segmentsZ));
		const uint8_t rw = reverseWinding ? 1 : 0;
		hashCombine(&rw, sizeof(rw));
		const char versionTag[] = "terrain_grid_v2";
		hashCombine(versionTag, sizeof(versionTag) - 1);

		char buf[32];
		std::snprintf(buf, sizeof(buf), "%016llx.bin", static_cast<unsigned long long>(hash));

		const auto cacheDir = Engine::PlatformPath::GetProjectRoot() / ".bam" / "cache" / "terrain";
		std::filesystem::create_directories(cacheDir, ec);
		return cacheDir / buf;
	}
	bool TryLoadTerrainGridFromCache(const std::filesystem::path& cachePath,
		std::vector<Engine::VertexPosition>& positions,
		std::vector<Engine::VertexMaterial>& materials,
		std::vector<uint32>& indices,
		const TerrainGridMeshLayout& layout)
	{
		std::error_code ec;
		if (cachePath.empty() || !std::filesystem::exists(cachePath, ec)) return false;
		std::ifstream file(cachePath, std::ios::binary);
		if (!file.is_open()) return false;
		uint32_t magic = 0, version = 0;
		file.read(reinterpret_cast<char*>(&magic), sizeof(magic));
		file.read(reinterpret_cast<char*>(&version), sizeof(version));
		if (magic != TERRAIN_GRID_MAGIC || version != TERRAIN_GRID_VERSION) return false;
		TerrainGridMeshLayout cachedLayout;
		file.read(reinterpret_cast<char*>(&cachedLayout), sizeof(cachedLayout));
		if (!file || cachedLayout.VertexCount != layout.VertexCount || cachedLayout.IndexCount != layout.IndexCount)
			return false;
		positions.resize(layout.VertexCount);
		materials.resize(layout.VertexCount);
		indices.resize(layout.IndexCount);
		file.read(reinterpret_cast<char*>(positions.data()), layout.VertexCount * sizeof(Engine::VertexPosition));
		file.read(reinterpret_cast<char*>(materials.data()), layout.VertexCount * sizeof(Engine::VertexMaterial));
		file.read(reinterpret_cast<char*>(indices.data()), layout.IndexCount * sizeof(uint32));
		return file.good();
	}
	void SaveTerrainGridToCache(const std::filesystem::path& cachePath,
		const std::vector<Engine::VertexPosition>& positions,
		const std::vector<Engine::VertexMaterial>& materials,
		const std::vector<uint32>& indices,
		const TerrainGridMeshLayout& layout)
	{
		if (cachePath.empty() || positions.empty() || indices.empty()) return;
		std::error_code ec;
		const auto tmpPath = cachePath.string() + ".tmp";
		std::ofstream file(tmpPath, std::ios::binary | std::ios::trunc);
		if (!file.is_open()) return;
		file.write(reinterpret_cast<const char*>(&TERRAIN_GRID_MAGIC), sizeof(TERRAIN_GRID_MAGIC));
		file.write(reinterpret_cast<const char*>(&TERRAIN_GRID_VERSION), sizeof(TERRAIN_GRID_VERSION));
		file.write(reinterpret_cast<const char*>(&layout), sizeof(layout));
		file.write(reinterpret_cast<const char*>(positions.data()), layout.VertexCount * sizeof(Engine::VertexPosition));
		file.write(reinterpret_cast<const char*>(materials.data()), layout.VertexCount * sizeof(Engine::VertexMaterial));
		file.write(reinterpret_cast<const char*>(indices.data()), layout.IndexCount * sizeof(uint32));
		file.close();
		std::filesystem::rename(tmpPath, cachePath, ec);
	}
	// ── L2 절차적 노이즈 & 경사 헬퍼 ──
	uint32 Hash2D(int32 x, int32 z, uint32 seed)
	{
		uint32 h = static_cast<uint32>(x) * 374761393u + static_cast<uint32>(z) * 668265263u + seed * 1442695041u;
		h = (h ^ (h >> 13u)) * 1274126177u;
		return h ^ (h >> 16u);
	}

	float SampleValueNoise2D(float x, float z, uint32 seed)
	{
		const int32 ix = static_cast<int32>(std::floor(x));
		const int32 iz = static_cast<int32>(std::floor(z));
		const float fx = x - static_cast<float>(ix);
		const float fz = z - static_cast<float>(iz);
		const float ux = fx * fx * (3.0f - 2.0f * fx);
		const float uz = fz * fz * (3.0f - 2.0f * fz);
		const auto v = [seed](int32 gx, int32 gz) -> float
			{
				return static_cast<float>(Hash2D(gx, gz, seed) & 0xFFFFu) / 65535.0f;
			};
		const float a = glm::mix(v(ix, iz), v(ix + 1, iz), ux);
		const float b = glm::mix(v(ix, iz + 1), v(ix + 1, iz + 1), ux);
		return glm::mix(a, b, uz); // 0..1
	}

	Engine::vec2 ComputeVertexGradient(const Engine::TerrainComponent& terrain, uint32 x, uint32 z, uint32 axisCount)
	{
		const uint32 last = terrain.Resolution;
		const uint32 xL = x > 0 ? x - 1 : 0;
		const uint32 xR = x < last ? x + 1 : last;
		const uint32 zD = z > 0 ? z - 1 : 0;
		const uint32 zU = z < last ? z + 1 : last;
		const float stepX = terrain.Width / static_cast<float>(last);
		const float stepZ = terrain.Length / static_cast<float>(last);
		const float hL = terrain.HeightData[static_cast<std::size_t>(z) * axisCount + xL] * terrain.MaxHeight;
		const float hR = terrain.HeightData[static_cast<std::size_t>(z) * axisCount + xR] * terrain.MaxHeight;
		const float hD = terrain.HeightData[static_cast<std::size_t>(zD) * axisCount + x] * terrain.MaxHeight;
		const float hU = terrain.HeightData[static_cast<std::size_t>(zU) * axisCount + x] * terrain.MaxHeight;
		const float dx = static_cast<float>((std::max)(1u, xR - xL)) * stepX;
		const float dz = static_cast<float>((std::max)(1u, zU - zD)) * stepZ;
		const float sx = (hR - hL) / dx;
		const float sz = (hU - hD) / dz;
		return { sx, sz };
	}
} // namespace

Mesh* TerrainUtility::CreateGridMesh(float width, float length, uint32 resolution)
{
	return CreateGridMesh(width, length, resolution, resolution, false);
}

Mesh* TerrainUtility::CreateGridMesh(float width, float length, uint32 segmentsX, uint32 segmentsZ, bool reverseWinding, const std::vector<f32>* vertexColorAlpha)
{
	TerrainGridMeshLayout layout;
	if (!std::isfinite(width) || width <= 0.0f || !std::isfinite(length) || length <= 0.0f ||
		!TryGetTerrainGridMeshLayout(segmentsX, segmentsZ, layout))
		return nullptr;

	const float startX = -width * 0.5f;
	const float startZ = -length * 0.5f;

	std::vector<VertexPosition> positions;
	std::vector<VertexMaterial> materials;
	std::vector<uint32> indices;

	// ── 0. 지형 그리드 메시 디스크 캐시 확인 ──
	const auto cachePath = GetTerrainGridCachePath(width, length, segmentsX, segmentsZ, reverseWinding);
	const bool cacheHit = TryLoadTerrainGridFromCache(cachePath, positions, materials, indices, layout);

	if (!cacheHit)
	{
		const float dx = width / static_cast<float>(segmentsX);
		const float dz = length / static_cast<float>(segmentsZ);

		if (!std::isfinite(dx) || dx <= 0.0f || !std::isfinite(dz) || dz <= 0.0f ||
			!std::isfinite(startX + static_cast<float>(segmentsX) * dx) ||
			!std::isfinite(startZ + static_cast<float>(segmentsZ) * dz))
			return nullptr;

		positions.resize(layout.VertexCount);
		materials.resize(layout.VertexCount);
		indices.resize(layout.IndexCount);

		uint32 vertexIndex = 0;
		for (uint32 z = 0; z < layout.Rows; ++z)
		{
			const float currentZ = startZ + static_cast<float>(z) * dz;
			const float v = static_cast<float>(z) / static_cast<float>(segmentsZ);

			for (uint32 x = 0; x < layout.Columns; ++x)
			{
				const float currentX = startX + static_cast<float>(x) * dx;
				const float u = static_cast<float>(x) / static_cast<float>(segmentsX);
				positions[vertexIndex].position = vec3(currentX, 0.0f, currentZ);

				auto& material = materials[vertexIndex];
				material.texCoord = vec2(u, v);
				material.texCoord1 = material.texCoord;
				material.normal = vec3(0.0f, 1.0f, 0.0f);
				material.tangent = vec3(1.0f, 0.0f, 0.0f);
				material.binormal = vec3(0.0f, 0.0f, 1.0f);
				material.color = vec4(1.0f);
				++vertexIndex;
			}
		}

		uint32 index = 0;
		const auto appendTriangle = [&](uint32 a, uint32 b, uint32 c)
			{
				if (reverseWinding)
					std::swap(b, c);

				indices[index++] = a;
				indices[index++] = b;
				indices[index++] = c;
			};

		for (uint32 z = 0; z < segmentsZ; ++z)
		{
			for (uint32 x = 0; x < segmentsX; ++x)
			{
				const uint32 i0 = z * layout.Columns + x;
				const uint32 i1 = i0 + 1;
				const uint32 i2 = i0 + layout.Columns;
				const uint32 i3 = i2 + 1;

				appendTriangle(i0, i2, i1);
				appendTriangle(i1, i2, i3);
			}
		}

		// ── 디스크 캐시에 원자적 저장 ──
		SaveTerrainGridToCache(cachePath, positions, materials, indices, layout);
	}

	// 정점 색 A에 호출자 값(물 수체의 정지 수심, R6c-3)을 넣는다. 캐시에는 저장하지 않아 다른 호출자는 1을 받는다.
	if (vertexColorAlpha && vertexColorAlpha->size() == layout.VertexCount)
		for (uint32 i = 0; i < layout.VertexCount; ++i) materials[i].color.a = (*vertexColorAlpha)[i];

	MeshCreateDesc desc{};
	desc.Streams[static_cast<uint32>(EMeshStream::Position)] =
	{ positions.data(), layout.VertexCount, sizeof(VertexPosition) };
	desc.Streams[static_cast<uint32>(EMeshStream::Material)] =
	{ materials.data(), layout.VertexCount, sizeof(VertexMaterial) };
	desc.IndexData = indices.data();
	desc.IndexCount = layout.IndexCount;
	desc.IndexStride = sizeof(uint32);
	desc.BoundingBoxMin = vec3(startX, 0.0f, startZ);
	desc.BoundingBoxMax = vec3(-startX, 0.0f, -startZ);
	desc.Flags = EMeshFlag::KeepRawData | EMeshFlag::HasPosition | EMeshFlag::HasNormal |
		EMeshFlag::HasTexCoord | EMeshFlag::HasTangent;

	return Mesh::Create(&desc);
}

Mesh* TerrainUtility::CreateChunkGridMesh(float width, float length, uint32 resolution, uint32 minVertexX, uint32 maxVertexX, uint32 minVertexZ, uint32 maxVertexZ, uint32 lodStep, float skirtDepth)
{
	if (!std::isfinite(width) || width <= 0.0f || !std::isfinite(length) || length <= 0.0f ||
		resolution == 0 || resolution > TerrainComponent::MaxResolution ||
		minVertexX >= maxVertexX || maxVertexX > resolution ||
		minVertexZ >= maxVertexZ || maxVertexZ > resolution || lodStep == 0)
		return nullptr;

	const bool hasSkirt = std::isfinite(skirtDepth) && skirtDepth > 0.0f;

	std::vector<uint32> xs;
	std::vector<uint32> zs;
	for (uint32 x = minVertexX; x < maxVertexX; x += lodStep) xs.push_back(x);
	xs.push_back(maxVertexX);
	for (uint32 z = minVertexZ; z < maxVertexZ; z += lodStep) zs.push_back(z);
	zs.push_back(maxVertexZ);

	const uint32 segmentsX = static_cast<uint32>(xs.size() - 1);
	const uint32 segmentsZ = static_cast<uint32>(zs.size() - 1);
	TerrainGridMeshLayout layout;
	if (!TryGetTerrainGridMeshLayout(segmentsX, segmentsZ, layout))
		return nullptr;

	const uint32 skirtVertexCount = hasSkirt ? 2u * (layout.Columns + layout.Rows) : 0u;
	const uint32 skirtIndexCount = hasSkirt ? 2u * (segmentsX + segmentsZ) * 6u : 0u;
	const uint32 totalVertexCount = layout.VertexCount + skirtVertexCount;
	const uint32 totalIndexCount = layout.IndexCount + skirtIndexCount;

	const float startX = -width * 0.5f;
	const float startZ = -length * 0.5f;
	const float invResolution = 1.0f / static_cast<float>(resolution);

	std::vector<VertexPosition> positions(totalVertexCount);
	std::vector<VertexMaterial> materials(totalVertexCount);
	std::vector<uint32> indices(totalIndexCount);

	uint32 vertexIndex = 0;
	for (uint32 iz = 0; iz < layout.Rows; ++iz)
	{
		const float v = static_cast<float>(zs[iz]) * invResolution;
		const float currentZ = startZ + v * length;

		for (uint32 ix = 0; ix < layout.Columns; ++ix)
		{
			const float u = static_cast<float>(xs[ix]) * invResolution;
			const float currentX = startX + u * width;

			positions[vertexIndex].position = vec3(currentX, 0.0f, currentZ);

			auto& material = materials[vertexIndex];
			material.texCoord = vec2(u, v);
			material.texCoord1 = material.texCoord;
			material.normal = vec3(0.0f, 1.0f, 0.0f);
			material.tangent = vec3(1.0f, 0.0f, 0.0f);
			material.binormal = vec3(0.0f, 0.0f, 1.0f);
			material.color = vec4(1.0f);
			++vertexIndex;
		}
	}

	uint32 index = 0;
	for (uint32 z = 0; z < segmentsZ; ++z)
	{
		for (uint32 x = 0; x < segmentsX; ++x)
		{
			const uint32 i0 = z * layout.Columns + x;
			const uint32 i1 = i0 + 1;
			const uint32 i2 = i0 + layout.Columns;
			const uint32 i3 = i2 + 1;

			indices[index++] = i0;
			indices[index++] = i2;
			indices[index++] = i1;
			indices[index++] = i1;
			indices[index++] = i2;
			indices[index++] = i3;
		}
	}

	if (hasSkirt)
	{
		const auto appendSkirtEdge = [&](uint32 count, auto getTopVertexIndex, bool flipWinding)
			{
				const uint32 skirtStart = vertexIndex;
				for (uint32 i = 0; i < count; ++i)
				{
					const uint32 topIdx = getTopVertexIndex(i);
					positions[vertexIndex].position = positions[topIdx].position - vec3(0.0f, skirtDepth, 0.0f);
					materials[vertexIndex] = materials[topIdx];
					++vertexIndex;
				}
				for (uint32 i = 0; i + 1 < count; ++i)
				{
					const uint32 t0 = getTopVertexIndex(i);
					const uint32 t1 = getTopVertexIndex(i + 1);
					const uint32 b0 = skirtStart + i;
					const uint32 b1 = skirtStart + i + 1;
					if (!flipWinding)
					{
						indices[index++] = t0; indices[index++] = t1; indices[index++] = b0;
						indices[index++] = t1; indices[index++] = b1; indices[index++] = b0;
					}
					else
					{
						indices[index++] = t0; indices[index++] = b0; indices[index++] = t1;
						indices[index++] = t1; indices[index++] = b0; indices[index++] = b1;
					}
				}
			};

		// North(z=0, -Z), South(z=Rows-1, +Z), West(x=0, -X), East(x=Columns-1, +X)
		appendSkirtEdge(layout.Columns, [&](uint32 i) { return i; }, false);
		appendSkirtEdge(layout.Columns, [&](uint32 i) { return (layout.Rows - 1u) * layout.Columns + i; }, true);
		appendSkirtEdge(layout.Rows, [&](uint32 i) { return i * layout.Columns; }, true);
		appendSkirtEdge(layout.Rows, [&](uint32 i) { return i * layout.Columns + (layout.Columns - 1u); }, false);
	}

	const float minLocalX = startX + (static_cast<float>(minVertexX) * invResolution) * width;
	const float maxLocalX = startX + (static_cast<float>(maxVertexX) * invResolution) * width;
	const float minLocalZ = startZ + (static_cast<float>(minVertexZ) * invResolution) * length;
	const float maxLocalZ = startZ + (static_cast<float>(maxVertexZ) * invResolution) * length;

	MeshCreateDesc desc{};
	desc.Streams[static_cast<uint32>(EMeshStream::Position)] =
	{ positions.data(), totalVertexCount, sizeof(VertexPosition) };
	desc.Streams[static_cast<uint32>(EMeshStream::Material)] =
	{ materials.data(), totalVertexCount, sizeof(VertexMaterial) };
	desc.IndexData = indices.data();
	desc.IndexCount = totalIndexCount;
	desc.IndexStride = sizeof(uint32);
	desc.BoundingBoxMin = vec3(minLocalX, hasSkirt ? -skirtDepth : 0.0f, minLocalZ);
	desc.BoundingBoxMax = vec3(maxLocalX, 0.0f, maxLocalZ);
	desc.Flags = EMeshFlag::KeepRawData | EMeshFlag::HasPosition | EMeshFlag::HasNormal |
		EMeshFlag::HasTexCoord | EMeshFlag::HasTangent;

	return Mesh::Create(&desc);
}

Mesh* TerrainUtility::CreateWaterMesh(const TerrainComponent& terrain, uint32 minVertexX, uint32 maxVertexX, uint32 minVertexZ, uint32 maxVertexZ)
{
	uint32 axisCount = 0;
	std::size_t sampleCount = 0;
	if (!TryGetHeightDataLayout(terrain, axisCount, sampleCount) || terrain.WaterHeightData.size() != sampleCount ||
		terrain.Width <= 0.0f || terrain.Length <= 0.0f || terrain.MaxHeight <= 0.0f ||
		minVertexX >= maxVertexX || minVertexZ >= maxVertexZ || maxVertexX > terrain.Resolution || maxVertexZ > terrain.Resolution)
		return nullptr;

	const uint32 subCols = maxVertexX - minVertexX + 1u;
	const uint32 subRows = maxVertexZ - minVertexZ + 1u;
	std::vector<uint32> vertexMap(static_cast<std::size_t>(subCols) * subRows, UINT32_MAX);
	std::vector<VertexPosition> positions;
	std::vector<VertexMaterial> materials;
	std::vector<uint32> indices;

	const f32 invRes = 1.0f / static_cast<f32>(terrain.Resolution);
	const f32 startX = -terrain.Width * 0.5f;
	const f32 startZ = -terrain.Length * 0.5f;
	vec3 minBounds(FLT_MAX);
	vec3 maxBounds(-FLT_MAX);

	const f32 maxCellStep = MaxWaterCellSlope * (std::min)(terrain.Width, terrain.Length) * invRes;
	// 정점의 수면 높이(정규화). 물이 없는 정점은 인접 수면 높이를 쓴다.
	const auto surfaceHeight = [&](uint32 vx, uint32 vz) -> f32
		{
			const std::size_t idx = static_cast<std::size_t>(vz) * axisCount + vx;
			const f32 wh = terrain.WaterHeightData[idx];
			f32 normH = wh;
			if (wh < 0.0f || wh <= terrain.HeightData[idx])
			{
				// 수면이 없는 경계 코너는 지형 높이로 꺾어 내리지 않고 인접 수면 높이로 수평 연장해
				// 지형 사면 속으로 파고들게 하여 1m 격자 톱니를 방지한다.
				f32 sumH = 0.0f;
				uint32 countH = 0u;
				for (int32 dz = -1; dz <= 1; ++dz)
				{
					const int32 nz = static_cast<int32>(vz) + dz;
					if (nz < 0 || nz > static_cast<int32>(terrain.Resolution)) continue;
					for (int32 dx = -1; dx <= 1; ++dx)
					{
						const int32 nx = static_cast<int32>(vx) + dx;
						if (nx < 0 || nx > static_cast<int32>(terrain.Resolution)) continue;
						const std::size_t nIdx = static_cast<std::size_t>(nz) * axisCount + static_cast<uint32>(nx);
						if (terrain.WaterHeightData[nIdx] > terrain.HeightData[nIdx] + 1e-4f)
						{
							sumH += terrain.WaterHeightData[nIdx];
							++countH;
						}
					}
				}
				normH = (countH > 0u) ? (sumH / static_cast<f32>(countH)) : terrain.HeightData[idx];
			}
			return normH;
		};

	const auto getOrAddVertex = [&](uint32 vx, uint32 vz) -> uint32
		{
			const std::size_t subIdx = static_cast<std::size_t>(vz - minVertexZ) * subCols + (vx - minVertexX);
			if (vertexMap[subIdx] != UINT32_MAX) return vertexMap[subIdx];

			const f32 normH = surfaceHeight(vx, vz);
			const f32 u = static_cast<f32>(vx) * invRes;
			const f32 v = static_cast<f32>(vz) * invRes;
			const vec3 pos(startX + u * terrain.Width, normH * terrain.MaxHeight, startZ + v * terrain.Length);

			const uint32 outIdx = static_cast<uint32>(positions.size());
			vertexMap[subIdx] = outIdx;
			positions.push_back(VertexPosition{ pos });
			VertexMaterial mat{};
			mat.texCoord = vec2(u, v);
			mat.texCoord1 = mat.texCoord;
			mat.normal = vec3(0.0f, 1.0f, 0.0f);
			mat.tangent = vec3(1.0f, 0.0f, 0.0f);
			mat.binormal = vec3(0.0f, 0.0f, 1.0f);
			mat.color = vec4(1.0f);
			materials.push_back(mat);

			minBounds = glm::min(minBounds, pos);
			maxBounds = glm::max(maxBounds, pos);
			return outIdx;
		};

	for (uint32 z = minVertexZ; z < maxVertexZ; ++z)
	{
		for (uint32 x = minVertexX; x < maxVertexX; ++x)
		{
			const std::size_t idx0 = static_cast<std::size_t>(z) * axisCount + x;
			const std::size_t idx1 = idx0 + 1;
			const std::size_t idx2 = idx0 + axisCount;
			const std::size_t idx3 = idx2 + 1;
			const bool hasWater =
				terrain.WaterHeightData[idx0] > terrain.HeightData[idx0] + 1e-4f ||
				terrain.WaterHeightData[idx1] > terrain.HeightData[idx1] + 1e-4f ||
				terrain.WaterHeightData[idx2] > terrain.HeightData[idx2] + 1e-4f ||
				terrain.WaterHeightData[idx3] > terrain.HeightData[idx3] + 1e-4f;
			if (!hasWater) continue;
			// 모서리 수면 높이 차이가 정점 간격보다 큰(45°보다 가파른) 칸은 수위가 다른 두 물을 잇는 벽이라 그리지 않는다(R6c-1b).
			// 물 셰이더는 수평에 가까운 수면을 가정해 수직 벽을 눈높이에서 톱니로 자른다. 경사를 따라 생긴 단 사이의 완만한 칸은 그린다.
			const f32 h0 = surfaceHeight(x, z), h1 = surfaceHeight(x + 1u, z), h2 = surfaceHeight(x, z + 1u), h3 = surfaceHeight(x + 1u, z + 1u);
			if (((std::max)({ h0, h1, h2, h3 }) - (std::min)({ h0, h1, h2, h3 })) * terrain.MaxHeight > maxCellStep) continue;

			const uint32 i0 = getOrAddVertex(x, z);
			const uint32 i1 = getOrAddVertex(x + 1u, z);
			const uint32 i2 = getOrAddVertex(x, z + 1u);
			const uint32 i3 = getOrAddVertex(x + 1u, z + 1u);
			indices.push_back(i0); indices.push_back(i2); indices.push_back(i1);
			indices.push_back(i1); indices.push_back(i2); indices.push_back(i3);
		}
	}

	if (indices.empty()) return nullptr;

	MeshCreateDesc desc{};
	desc.Streams[static_cast<uint32>(EMeshStream::Position)] = { positions.data(), static_cast<uint32>(positions.size()), sizeof(VertexPosition) };
	desc.Streams[static_cast<uint32>(EMeshStream::Material)] = { materials.data(), static_cast<uint32>(materials.size()), sizeof(VertexMaterial) };
	desc.IndexData = indices.data();
	desc.IndexCount = static_cast<uint32>(indices.size());
	desc.IndexStride = sizeof(uint32);
	desc.BoundingBoxMin = minBounds;
	desc.BoundingBoxMax = maxBounds;
	desc.Flags = EMeshFlag::KeepRawData | EMeshFlag::HasPosition | EMeshFlag::HasNormal | EMeshFlag::HasTexCoord | EMeshFlag::HasTangent;
	return Mesh::Create(&desc);
}

Mesh* TerrainUtility::CreateRiverSplineMesh(const SplineComponent& spline, const mat4& splineWorldMatrix, f32 width, f32 flowSpeed, uint32 subdivisions,
	std::vector<std::vector<vec3>>* outOutlines, const entt::registry* sceneRegistry,
	bool conformToTerrain, f32 terrainSurfaceOffset, f32 slopeFlowBoost)
{
	if (!spline.IsValid() || width <= 0.01f || subdivisions < 2u) return nullptr;

	std::vector<vec3> controlPoints;
	controlPoints.reserve(spline.Points.size());
	for (const auto& pt : spline.Points) controlPoints.push_back(pt.Position);

	const uint32 ringCount = subdivisions + 1u;
	constexpr uint32 crossCount = 5u;
	std::vector<VertexPosition> positions(static_cast<std::size_t>(ringCount) * crossCount);
	std::vector<VertexMaterial> materials(static_cast<std::size_t>(ringCount) * crossCount);
	std::vector<uint32> indices;
	indices.reserve(static_cast<std::size_t>(subdivisions) * (crossCount - 1u) * 6u);

	const f32 halfW = width * 0.5f;
	const mat3 rotWorld = mat3(splineWorldMatrix);
	const f32 detWorld = glm::determinant(splineWorldMatrix);
	const bool canConform = conformToTerrain && sceneRegistry != nullptr && std::isfinite(detWorld) && std::abs(detWorld) > 1e-6f;
	const mat4 invSplineWorld = canConform ? glm::inverse(splineWorldMatrix) : mat4(1.0f);

	std::vector<vec3> ringCenters(ringCount);
	std::vector<vec3> ringTangents(ringCount);
	std::vector<f32> ringMinFloorY(ringCount, -FLT_MAX);

	for (uint32 i = 0; i < ringCount; ++i)
	{
		const f64 t = static_cast<f64>(i) / static_cast<f64>(subdivisions);
		SplineSample sample{};
		if (!SplineCurve::Evaluate(controlPoints, spline.Closed, t, sample)) return nullptr;
		vec3 localTan = sample.Tangent;
		if (glm::length(localTan) < 1e-5f) localTan = vec3(0.0f, 0.0f, 1.0f);
		ringTangents[i] = glm::normalize(localTan);
		ringCenters[i] = sample.Position;

		if (canConform)
		{
			vec3 worldCenter = vec3(splineWorldMatrix * vec4(sample.Position, 1.0f));
			TerrainSurfaceSample centerSurf{};
			if (SampleSceneHeightWorld(*sceneRegistry, worldCenter.x, worldCenter.z, centerSurf))
			{
				// The river surface follows its bed, not the highest bank. Let terrain depth clip
				// submerged rails instead of lifting the entire channel above its surroundings.
				ringMinFloorY[i] = centerSurf.WorldY + 0.05f;
				worldCenter.y = (std::max)(ringMinFloorY[i], centerSurf.WorldY + terrainSurfaceOffset);
				ringCenters[i] = vec3(invSplineWorld * vec4(worldCenter, 1.0f));
			}
		}
	}

	// 지형 정점 격자에 의한 수면 꺾임을 완화하되 볼록한 지형 위로 항상 수면을 유지한다.
	if (canConform && ringCount >= 3u)
	{
		std::vector<vec3> smoothed = ringCenters;
		for (uint32 pass = 0; pass < 2u; ++pass)
		{
			for (uint32 i = 1u; i + 1u < ringCount; ++i)
			{
				const f32 avgLocalY = 0.25f * ringCenters[i - 1u].y + 0.5f * ringCenters[i].y + 0.25f * ringCenters[i + 1u].y;
				vec3 worldPt = vec3(splineWorldMatrix * vec4(ringCenters[i].x, avgLocalY, ringCenters[i].z, 1.0f));
				if (ringMinFloorY[i] > -FLT_MAX * 0.5f)
					worldPt.y = (std::max)(worldPt.y, ringMinFloorY[i]);
				smoothed[i] = vec3(invSplineWorld * vec4(worldPt, 1.0f));
			}
			ringCenters = smoothed;
		}
	}

	vec3 minBounds(FLT_MAX);
	vec3 maxBounds(-FLT_MAX);
	std::vector<f32> arcDistance(ringCount, 0.f);
	for (uint32 i = 1u; i < ringCount; ++i)
		arcDistance[i] = arcDistance[i - 1u] + glm::length(vec3(splineWorldMatrix * vec4(ringCenters[i], 1.f)) -
			vec3(splineWorldMatrix * vec4(ringCenters[i - 1u], 1.f)));

	// 급커브 내측 둑 정점 역전(자기 교차 삼각형 접힘)을 방지하기 위해 먼저 각 링의 접선을 부드럽게 정련하고
	// 좌·우 둑 레일이 항상 유로 전방으로 단조 전진하도록 클램핑한다.
	std::vector<vec3> smoothLocalTangents(ringCount, vec3(0.0f, 0.0f, 1.0f));
	for (uint32 i = 0; i < ringCount; ++i)
	{
		vec3 localTangent = ringTangents[i];
		if (ringCount >= 2u)
		{
			const uint32 prevIdx = (i > 0u) ? (i - 1u) : 0u;
			const uint32 nextIdx = (i + 1u < ringCount) ? (i + 1u) : (ringCount - 1u);
			const vec3 diff = ringCenters[nextIdx] - ringCenters[prevIdx];
			if (glm::length(diff) > 1e-5f)
				localTangent = glm::normalize(diff);
		}
		smoothLocalTangents[i] = localTangent;
	}
	if (!spline.Closed && ringCount >= 3u)
	{
		std::vector<vec3> filtered = smoothLocalTangents;
		for (uint32 pass = 0; pass < 2u; ++pass)
		{
			for (uint32 i = 1u; i + 1u < ringCount; ++i)
			{
				const vec3 blended = 0.25f * smoothLocalTangents[i - 1u] + 0.5f * smoothLocalTangents[i] + 0.25f * smoothLocalTangents[i + 1u];
				if (glm::length(blended) > 1e-5f)
					filtered[i] = glm::normalize(blended);
			}
			smoothLocalTangents = filtered;
		}
	}

	std::vector<vec3> leftRail(ringCount);
	std::vector<vec3> rightRail(ringCount);
	for (uint32 i = 0; i < ringCount; ++i)
	{
		const vec3& localTangent = smoothLocalTangents[i];
		vec3 localRight(-localTangent.z, 0.0f, localTangent.x);
		if (glm::length(localRight) < 1e-5f) localRight = vec3(1.0f, 0.0f, 0.0f);
		else localRight = glm::normalize(localRight);

		vec3 pLeft = ringCenters[i] - localRight * halfW;
		vec3 pRight = ringCenters[i] + localRight * halfW;

		if (!spline.Closed && i > 0u)
		{
			vec3 fwdXZ(ringCenters[i].x - ringCenters[i - 1u].x, 0.0f, ringCenters[i].z - ringCenters[i - 1u].z);
			const f32 centerStepXZ = glm::length(fwdXZ);
			if (centerStepXZ > 1e-4f)
			{
				fwdXZ /= centerStepXZ;
				const f32 minAdvance = centerStepXZ * 0.18f;
				const vec3 dL(pLeft.x - leftRail[i - 1u].x, 0.0f, pLeft.z - leftRail[i - 1u].z);
				const f32 advL = glm::dot(dL, fwdXZ);
				if (advL < minAdvance)
				{
					pLeft.x += fwdXZ.x * (minAdvance - advL);
					pLeft.z += fwdXZ.z * (minAdvance - advL);
				}
				const vec3 dR(pRight.x - rightRail[i - 1u].x, 0.0f, pRight.z - rightRail[i - 1u].z);
				const f32 advR = glm::dot(dR, fwdXZ);
				if (advR < minAdvance)
				{
					pRight.x += fwdXZ.x * (minAdvance - advR);
					pRight.z += fwdXZ.z * (minAdvance - advR);
				}
			}
		}
		leftRail[i] = pLeft;
		rightRail[i] = pRight;
	}

	for (uint32 i = 0; i < ringCount; ++i)
	{
		const vec3& localTangent = smoothLocalTangents[i];
		const vec3 worldTangent3D = glm::length(rotWorld * localTangent) > 1e-5f
			? glm::normalize(rotWorld * localTangent)
			: vec3(0.0f, 0.0f, 1.0f);
		vec3 worldTangentXZ(worldTangent3D.x, 0.0f, worldTangent3D.z);
		if (glm::length(worldTangentXZ) < 1e-5f) worldTangentXZ = vec3(0.0f, 0.0f, 1.0f);
		worldTangentXZ = glm::normalize(worldTangentXZ);

		vec3 localRight(-localTangent.z, 0.0f, localTangent.x);
		if (glm::length(localRight) < 1e-5f) localRight = vec3(1.0f, 0.0f, 0.0f);
		localRight = glm::normalize(localRight);

		vec3 localNormal = glm::cross(localTangent, localRight);
		if (glm::length(localNormal) < 1e-5f) localNormal = vec3(0.0f, 1.0f, 0.0f);
		else localNormal = glm::normalize(localNormal);
		if (localNormal.y < 0.0f) localNormal = -localNormal;

		const f32 downhillSlope = std::clamp(-worldTangent3D.y, 0.0f, 1.0f);
		const f32 boostedSpeed = flowSpeed * (1.0f + std::max(0.0f, slopeFlowBoost) * downhillSlope);
		const f32 encodedSpeed = std::clamp(boostedSpeed / 4.0f, 0.0f, 1.0f);

		const vec3& pLeft = leftRail[i];
		const vec3& pRight = rightRail[i];
		const std::size_t base = static_cast<std::size_t>(i) * crossCount;
		const f32 vCoord = arcDistance[i] / (std::max)(width, 1.0f);
		const f32 steep = glm::smoothstep(0.2f, 0.7f, std::abs(worldTangent3D.y));
		// A convex cross-section keeps the centerline and width intact while settling
		// steep water-sheet edges slightly into the cliff rather than floating as a plane.
		const f32 edgeDrop = (std::min)(width * 0.04f, 0.18f) * steep;
		const f32 capLength = (std::min)(width * 0.35f, arcDistance.back() * 0.25f);
		const f32 endDistance = (std::min)(arcDistance[i], arcDistance.back() - arcDistance[i]);
		const f32 capFade = !spline.Closed && capLength > 1e-4f
			? (1.f - glm::smoothstep(0.f, capLength, endDistance)) * steep : 0.f;
		const vec4 flowColor(worldTangentXZ.x * 0.5f + 0.5f, worldTangentXZ.z * 0.5f + 0.5f, encodedSpeed, capFade * 0.49f);
		for (uint32 side = 0; side < crossCount; ++side)
		{
			const f32 u = static_cast<f32>(side) / static_cast<f32>(crossCount - 1u);
			const f32 centeredU = 2.f * u - 1.f;
			const vec3 across = u <= 0.5f ? glm::mix(pLeft, ringCenters[i], u * 2.f)
				: glm::mix(ringCenters[i], pRight, u * 2.f - 1.f);
			const vec3 pos = across - localNormal * (edgeDrop * centeredU * centeredU);
			positions[base + side].position = pos;
			auto& mat = materials[base + side];
			mat.texCoord = vec2(u, vCoord);
			mat.texCoord1 = mat.texCoord;
			mat.normal = glm::normalize(localNormal + localRight * (2.f * edgeDrop * centeredU / halfW));
			mat.tangent = glm::normalize(glm::cross(mat.normal, localTangent));
			if (glm::dot(mat.tangent, localRight) < 0.f) mat.tangent = -mat.tangent;
			mat.binormal = localTangent;
			mat.color = flowColor;
			minBounds = glm::min(minBounds, pos);
			maxBounds = glm::max(maxBounds, pos);
		}

		if (i < subdivisions)
		{
			for (uint32 side = 0u; side + 1u < crossCount; ++side)
			{
				const uint32 i0 = static_cast<uint32>(base) + side;
				const uint32 i1 = i0 + 1u;
				const uint32 i2 = i0 + crossCount;
				const uint32 i3 = i2 + 1u;
			// 위(+Y)에서 볼 때 앞면이 되게 감는다(CreateGridMesh·ShallowWaterSolver와 같음). 왼쪽 점이 +right 반대편이라
			// 격자와 같은 (i0, i2, i1) 순서면 뒤집힌다. 새 물 셰이더는 보이는 면으로 물속 여부를 정한다(WaterVisibleFace).
				indices.push_back(i0); indices.push_back(i1); indices.push_back(i2);
				indices.push_back(i1); indices.push_back(i3); indices.push_back(i2);
			}
		}
	}

	MeshCreateDesc desc{};
	desc.Streams[static_cast<uint32>(EMeshStream::Position)] = { positions.data(), static_cast<uint32>(positions.size()), sizeof(VertexPosition) };
	desc.Streams[static_cast<uint32>(EMeshStream::Material)] = { materials.data(), static_cast<uint32>(materials.size()), sizeof(VertexMaterial) };
	desc.IndexData = indices.data();
	desc.IndexCount = static_cast<uint32>(indices.size());
	desc.IndexStride = sizeof(uint32);
	desc.BoundingBoxMin = minBounds;
	desc.BoundingBoxMax = maxBounds;
	desc.Flags = EMeshFlag::KeepRawData | EMeshFlag::HasPosition | EMeshFlag::HasNormal | EMeshFlag::HasTexCoord | EMeshFlag::HasTangent;

	if (outOutlines)
	{
		// 링마다 [왼쪽, 오른쪽] 순서다. 왼쪽 둑은 앞으로, 오른쪽 둑은 뒤로 돌아야 바깥 법선이 강 밖을 향한다.
		// 열린 강은 시작 끝(오른쪽→왼쪽)과 끝 끝을 이어 한 고리, 닫힌 강은 두 둑이 각각 고리다.
		outOutlines->clear();
		std::vector<vec3> left;
		std::vector<vec3> right;
		for (uint32 i = 0; i < ringCount; ++i)
		{
			left.push_back(positions[static_cast<std::size_t>(i) * crossCount].position);
			right.push_back(positions[static_cast<std::size_t>(i) * crossCount + crossCount - 1u].position);
		}
		std::reverse(right.begin(), right.end());
		if (spline.Closed)
		{
			outOutlines->push_back(std::move(left));
			outOutlines->push_back(std::move(right));
		}
		else
		{
			std::vector<vec3> loop = std::move(left);
			const std::size_t endBase = static_cast<std::size_t>(ringCount - 1u) * crossCount;
			for (uint32 side = 1u; side + 1u < crossCount; ++side)
				loop.push_back(positions[endBase + side].position);
			loop.insert(loop.end(), right.begin(), right.end());
			for (uint32 side = crossCount - 2u; side > 0u; --side)
				loop.push_back(positions[side].position);
			outOutlines->push_back(std::move(loop));
		}
	}
	return Mesh::Create(&desc);
}

Mesh* TerrainUtility::CreateWaterSkirtMesh(const std::vector<std::vector<vec4>>& outlines, const std::vector<std::vector<f32>>* waterDepths)
{
	std::vector<VertexPosition> positions;
	std::vector<VertexMaterial> materials;
	std::vector<uint32> indices;
	vec3 minBounds(FLT_MAX);
	vec3 maxBounds(-FLT_MAX);

	for (std::size_t loopIndex = 0; loopIndex < outlines.size(); ++loopIndex)
	{
		const auto& loop = outlines[loopIndex];
		const std::size_t count = loop.size();
		const std::vector<f32>* loopDepths = waterDepths && loopIndex < waterDepths->size() && (*waterDepths)[loopIndex].size() == count
			? &(*waterDepths)[loopIndex] : nullptr;
		for (std::size_t i = 0; count >= 2u && i < count; ++i)
		{
			const vec4 a = loop[i];
			const vec4 b = loop[(i + 1u) % count];
			const f32 waterDepthA = loopDepths ? (*loopDepths)[i] : 1.0f;
			const f32 waterDepthB = loopDepths ? (*loopDepths)[(i + 1u) % count] : 1.0f;
			vec3 dir = vec3(b) - vec3(a);
			dir.y = 0.0f;
			if (glm::length(dir) < 1e-5f) continue;
			dir = glm::normalize(dir);
			const vec3 outward(dir.z, 0.0f, -dir.x);

			// 사각형 [a 위, b 위, b 아래, a 아래]. (0,1,3)·(1,2,3) 순서면 바깥에서 볼 때 앞면이다(격자와 같은 감김).
			const vec3 corners[4] = { vec3(a), vec3(b), vec3(b.x, (std::min)(b.w, b.y), b.z), vec3(a.x, (std::min)(a.w, a.y), a.z) };
			const f32 depths[4] = { 0.0f, 0.0f, b.y - corners[2].y, a.y - corners[3].y };
			const uint32 base = static_cast<uint32>(positions.size());
			for (uint32 k = 0; k < 4u; ++k)
			{
				VertexPosition position{};
				position.position = corners[k];
				positions.push_back(position);
				VertexMaterial material{};
				material.texCoord = vec2(0.0f, depths[k]);
				material.texCoord1 = material.texCoord;
				material.normal = outward;
				material.tangent = dir;
				material.binormal = vec3(0.0f, 1.0f, 0.0f);
				material.color = vec4(1.0f, 1.0f, 1.0f, (k == 1u || k == 2u) ? waterDepthB : waterDepthA);
				materials.push_back(material);
				minBounds = glm::min(minBounds, corners[k]);
				maxBounds = glm::max(maxBounds, corners[k]);
			}
			for (const uint32 index : { 0u, 1u, 3u, 1u, 2u, 3u })
				indices.push_back(base + index);
		}
	}
	if (indices.empty()) return nullptr;

	MeshCreateDesc desc{};
	desc.Streams[static_cast<uint32>(EMeshStream::Position)] = { positions.data(), static_cast<uint32>(positions.size()), sizeof(VertexPosition) };
	desc.Streams[static_cast<uint32>(EMeshStream::Material)] = { materials.data(), static_cast<uint32>(materials.size()), sizeof(VertexMaterial) };
	desc.IndexData = indices.data();
	desc.IndexCount = static_cast<uint32>(indices.size());
	desc.IndexStride = sizeof(uint32);
	desc.BoundingBoxMin = minBounds;
	desc.BoundingBoxMax = maxBounds;
	desc.Flags = EMeshFlag::KeepRawData | EMeshFlag::HasPosition | EMeshFlag::HasNormal | EMeshFlag::HasTexCoord | EMeshFlag::HasTangent;
	return Mesh::Create(&desc);
}

Mesh* TerrainUtility::CreateProxyGridMesh(float width, float length, uint32 resolution, float skirtDepth)
{
	if (resolution == 0 || resolution > TerrainComponent::MaxResolution)
		return nullptr;
	const uint32 proxySegments = (std::min)(resolution, 16u);
	const uint32 lodStep = (std::max)(1u, resolution / proxySegments);
	return CreateChunkGridMesh(width, length, resolution, 0u, resolution, 0u, resolution, lodStep, skirtDepth);
}

Mesh* TerrainUtility::CreateRaytracedTerrainMesh(const TerrainComponent& terrain, uint32 maxSegments)
{
	uint32 axisCount = 0;
	std::size_t sampleCount = 0;
	if (!TryGetHeightDataLayout(terrain, axisCount, sampleCount) ||
		!std::isfinite(terrain.Width) || terrain.Width <= 0.0f ||
		!std::isfinite(terrain.Length) || terrain.Length <= 0.0f ||
		!std::isfinite(terrain.MaxHeight) || terrain.MaxHeight <= 0.0f)
		return nullptr;

	const uint32 clampedMax = std::clamp(maxSegments, 16u, 256u);
	const uint32 segments = (std::min)(terrain.Resolution, clampedMax);
	const uint32 lodStep = (std::max)(1u, (terrain.Resolution + segments - 1u) / segments);

	std::vector<uint32> xs;
	std::vector<uint32> zs;
	xs.reserve(segments + 2u);
	zs.reserve(segments + 2u);
	for (uint32 x = 0u; x < terrain.Resolution; x += lodStep) xs.push_back(x);
	xs.push_back(terrain.Resolution);
	for (uint32 z = 0u; z < terrain.Resolution; z += lodStep) zs.push_back(z);
	zs.push_back(terrain.Resolution);

	const uint32 cols = static_cast<uint32>(xs.size());
	const uint32 rows = static_cast<uint32>(zs.size());
	const uint32 vertexCount = cols * rows;
	if (vertexCount == 0u)
		return nullptr;

	const f32 startX = -terrain.Width * 0.5f;
	const f32 startZ = -terrain.Length * 0.5f;
	const f32 invRes = 1.0f / static_cast<f32>(terrain.Resolution);
	const f32 cellX = terrain.Width * invRes;
	const f32 cellZ = terrain.Length * invRes;
	const bool hasHoles = terrain.AttributeData.size() == sampleCount;
	const auto* bake = terrain.ColorBake.get();
	const bool hasColorBake = bake && bake->axisCount == axisCount && bake->pixels.size() == sampleCount;

	const auto sampleHeight = [&](uint32 gx, uint32 gz) -> f32
	{
		const f32 h = terrain.HeightData[static_cast<std::size_t>(gz) * axisCount + gx];
		return std::isfinite(h) ? (h * terrain.MaxHeight) : 0.0f;
	};
	static const std::array<f32, 256> kSrgbToLinearLut = []()
	{
		std::array<f32, 256> lut{};
		for (uint32 i = 0u; i < 256u; ++i)
		{
			const f32 s = static_cast<f32>(i) / 255.0f;
			lut[i] = (s <= 0.04045f) ? (s / 12.92f) : std::pow((s + 0.055f) / 1.055f, 2.4f);
		}
		return lut;
	}();
	const auto decodeBakeLinear = [&](uint32 gx, uint32 gz) -> vec3
	{
		const uint32 pixel = bake->pixels[static_cast<std::size_t>(gz) * axisCount + gx];
		return vec3(kSrgbToLinearLut[pixel & 0xFFu], kSrgbToLinearLut[(pixel >> 8) & 0xFFu], kSrgbToLinearLut[(pixel >> 16) & 0xFFu]);
	};

	std::vector<VertexPosition> positions(vertexCount);
	std::vector<VertexMaterial> materials(vertexCount);
	f32 minY = FLT_MAX;
	f32 maxY = -FLT_MAX;

	for (uint32 iz = 0u; iz < rows; ++iz)
	{
		const uint32 gz = zs[iz];
		const f32 v = static_cast<f32>(gz) * invRes;
		const f32 localZ = startZ + v * terrain.Length;
		const uint32 gzPrev = gz > 0u ? (gz - 1u) : gz;
		const uint32 gzNext = gz < terrain.Resolution ? (gz + 1u) : gz;
		const f32 spanZ = (std::max)(static_cast<f32>(gzNext - gzPrev) * cellZ, 1.0e-3f);

		for (uint32 ix = 0u; ix < cols; ++ix)
		{
			const uint32 gx = xs[ix];
			const f32 u = static_cast<f32>(gx) * invRes;
			const f32 localX = startX + u * terrain.Width;
			const uint32 gxPrev = gx > 0u ? (gx - 1u) : gx;
			const uint32 gxNext = gx < terrain.Resolution ? (gx + 1u) : gx;
			const f32 spanX = (std::max)(static_cast<f32>(gxNext - gxPrev) * cellX, 1.0e-3f);

			const f32 h = sampleHeight(gx, gz);
			minY = (std::min)(minY, h);
			maxY = (std::max)(maxY, h);

			const f32 dhdx = (sampleHeight(gxNext, gz) - sampleHeight(gxPrev, gz)) / spanX;
			const f32 dhdz = (sampleHeight(gx, gzNext) - sampleHeight(gx, gzPrev)) / spanZ;
			const vec3 normal = glm::normalize(vec3(-dhdx, 1.0f, -dhdz));
			const vec3 tangent = glm::normalize(vec3(1.0f, dhdx, 0.0f));
			const vec3 binormal = glm::normalize(glm::cross(normal, tangent));

			const uint32 vIdx = iz * cols + ix;
			positions[vIdx].position = vec3(localX, h, localZ);
			auto& mat = materials[vIdx];
			mat.texCoord = vec2(u, v);
			mat.texCoord1 = mat.texCoord;
			mat.normal = normal;
			mat.tangent = tangent;
			mat.binormal = binormal;
			if (hasColorBake)
			{
				mat.color = vec4(decodeBakeLinear(gx, gz), 1.0f);
			}
			else
			{
				const f32 slopeT = std::clamp((1.0f - normal.y - 0.12f) / 0.35f, 0.0f, 1.0f);
				const vec3 fallbackLinear = glm::mix(vec3(0.14f, 0.17f, 0.09f), vec3(0.20f, 0.14f, 0.10f), slopeT);
				mat.color = vec4(fallbackLinear, 1.0f);
			}
		}
	}

	std::vector<uint32> indices;
	indices.reserve(static_cast<std::size_t>(cols - 1u) * (rows - 1u) * 6u);
	const auto isHole = [&](uint32 ix, uint32 iz) -> bool
	{
		if (!hasHoles) return false;
		const std::size_t sIdx = static_cast<std::size_t>(zs[iz]) * axisCount + xs[ix];
		return terrain.AttributeData[sIdx] == static_cast<uint8>(ETerrainAttribute::Hole);
	};

	for (uint32 iz = 0u; iz + 1u < rows; ++iz)
	{
		for (uint32 ix = 0u; ix + 1u < cols; ++ix)
		{
			if (isHole(ix, iz) && isHole(ix + 1u, iz) && isHole(ix, iz + 1u) && isHole(ix + 1u, iz + 1u))
				continue;
			const uint32 i0 = iz * cols + ix;
			const uint32 i1 = i0 + 1u;
			const uint32 i2 = i0 + cols;
			const uint32 i3 = i2 + 1u;
			indices.push_back(i0);
			indices.push_back(i2);
			indices.push_back(i1);
			indices.push_back(i1);
			indices.push_back(i2);
			indices.push_back(i3);
		}
	}
	if (indices.empty())
		return nullptr;

	MeshCreateDesc desc{};
	desc.Streams[static_cast<uint32>(EMeshStream::Position)] = { positions.data(), vertexCount, sizeof(VertexPosition) };
	desc.Streams[static_cast<uint32>(EMeshStream::Material)] = { materials.data(), vertexCount, sizeof(VertexMaterial) };
	desc.IndexData = indices.data();
	desc.IndexCount = static_cast<uint32>(indices.size());
	desc.IndexStride = sizeof(uint32);
	desc.BoundingBoxMin = vec3(startX, minY, startZ);
	desc.BoundingBoxMax = vec3(-startX, maxY, -startZ);
	desc.Flags = EMeshFlag::HasPosition | EMeshFlag::HasNormal | EMeshFlag::HasTexCoord | EMeshFlag::HasTangent;
	return Mesh::Create(&desc);
}

bool TerrainUtility::SyncTileEdgeSeam(TerrainComponent& a, TerrainComponent& b, int32 dirX, int32 dirZ)
{
	if ((std::abs(dirX) + std::abs(dirZ)) != 1)
		return false;
	if (a.Resolution != b.Resolution)
		return false;

	uint32 axisCount = 0;
	std::size_t sampleCount = 0;
	if (!TryGetHeightDataLayout(a, axisCount, sampleCount) || !TryGetHeightDataLayout(b, axisCount, sampleCount))
		return false;

	const bool hasSplatA = a.SplatData.size() == sampleCount * 4 && a.SplatDataExtra.size() == sampleCount * 4;
	const bool hasSplatB = b.SplatData.size() == sampleCount * 4 && b.SplatDataExtra.size() == sampleCount * 4;
	const bool syncSplat = hasSplatA && hasSplatB;
	const uint32 last = a.Resolution;

	bool changedA = false;
	bool changedB = false;
	bool splatChangedA = false;
	bool splatChangedB = false;

	const auto syncVertexPair = [&](uint32 ax, uint32 az, uint32 bx, uint32 bz)
		{
			const std::size_t ia = static_cast<std::size_t>(az) * axisCount + ax;
			const std::size_t ib = static_cast<std::size_t>(bz) * axisCount + bx;
			const f32 avgH = std::clamp((a.HeightData[ia] + b.HeightData[ib]) * 0.5f, 0.0f, 1.0f);
			if (std::abs(a.HeightData[ia] - avgH) > 1e-5f) { a.HeightData[ia] = avgH; changedA = true; }
			if (std::abs(b.HeightData[ib] - avgH) > 1e-5f) { b.HeightData[ib] = avgH; changedB = true; }

			if (syncSplat)
			{
				for (uint32 c = 0; c < 4; ++c)
				{
					const uint8 avg0 = static_cast<uint8>((static_cast<uint32>(a.SplatData[ia * 4 + c]) + b.SplatData[ib * 4 + c] + 1u) / 2u);
					const uint8 avg1 = static_cast<uint8>((static_cast<uint32>(a.SplatDataExtra[ia * 4 + c]) + b.SplatDataExtra[ib * 4 + c] + 1u) / 2u);
					if (a.SplatData[ia * 4 + c] != avg0) { a.SplatData[ia * 4 + c] = avg0; splatChangedA = true; }
					if (b.SplatData[ib * 4 + c] != avg0) { b.SplatData[ib * 4 + c] = avg0; splatChangedB = true; }
					if (a.SplatDataExtra[ia * 4 + c] != avg1) { a.SplatDataExtra[ia * 4 + c] = avg1; splatChangedA = true; }
					if (b.SplatDataExtra[ib * 4 + c] != avg1) { b.SplatDataExtra[ib * 4 + c] = avg1; splatChangedB = true; }
				}
			}
		};

	PixelRect rectA{};
	PixelRect rectB{};
	if (dirX == 1) // b는 a의 +X(동쪽): a.x=last ↔ b.x=0
	{
		for (uint32 z = 0; z < axisCount; ++z) syncVertexPair(last, z, 0, z);
		rectA = { last, 0, axisCount, axisCount };
		rectB = { 0, 0, 1, axisCount };
	}
	else if (dirX == -1) // b는 a의 -X(서쪽): a.x=0 ↔ b.x=last
	{
		for (uint32 z = 0; z < axisCount; ++z) syncVertexPair(0, z, last, z);
		rectA = { 0, 0, 1, axisCount };
		rectB = { last, 0, axisCount, axisCount };
	}
	else if (dirZ == 1) // b는 a의 +Z(남쪽): a.z=last ↔ b.z=0
	{
		for (uint32 x = 0; x < axisCount; ++x) syncVertexPair(x, last, x, 0);
		rectA = { 0, last, axisCount, axisCount };
		rectB = { 0, 0, axisCount, 1 };
	}
	else // dirZ == -1: b는 a의 -Z(북쪽): a.z=0 ↔ b.z=last
	{
		for (uint32 x = 0; x < axisCount; ++x) syncVertexPair(x, 0, x, last);
		rectA = { 0, 0, axisCount, 1 };
		rectB = { 0, last, axisCount, axisCount };
	}

	if (changedA) { a.MarkHeightDirty(rectA); a.IsDataDirty = true; RebaseEditLayers(a); }
	if (changedB) { b.MarkHeightDirty(rectB); b.IsDataDirty = true; RebaseEditLayers(b); }
	if (splatChangedA) { a.MarkSplatDirty(rectA); a.IsDataDirty = true; }
	if (splatChangedB) { b.MarkSplatDirty(rectB); b.IsDataDirty = true; }
	return changedA || changedB || splatChangedA || splatChangedB;
}

uint32 TerrainUtility::SyncSceneTerrainSeams(entt::registry& registry, entt::entity editedEntity)
{
	auto* edited = registry.try_get<TerrainComponent>(editedEntity);
	if (!edited) return 0u;

	std::vector<entt::entity> syncedEntities;
	const auto markSynced = [&](entt::entity e)
		{
			if (e != editedEntity && std::ranges::none_of(syncedEntities, [e](entt::entity x) { return x == e; }))
				syncedEntities.push_back(e);
		};

	const entt::entity landscape = FindOwningLandscape(registry, editedEntity);
	std::vector<std::pair<entt::entity, TerrainComponent*>> sameLandscapeTiles;
	auto view = registry.view<TerrainComponent>();
	for (auto [otherEntity, other] : view.each())
	{
		if (otherEntity == editedEntity) continue;
		// 같은 랜드스케이프의 타일끼리만 잇는다. 랜드스케이프가 없는 지형끼리는 기존처럼 TileX·TileZ로 잇는다(R1-4).
		if (FindOwningLandscape(registry, otherEntity) != landscape) continue;
		sameLandscapeTiles.emplace_back(otherEntity, &other);
		const int32 dx = other.TileX - edited->TileX;
		const int32 dz = other.TileZ - edited->TileZ;
		if ((std::abs(dx) + std::abs(dz)) == 1 && SyncTileEdgeSeam(*edited, other, dx, dz))
			markSynced(otherEntity);
	}

	// R2-5: 4타일(또는 3타일/대각)이 만나는 모서리 정점을 한 번에 평균해 핀홀을 막는다.
	uint32 axisCount = 0;
	std::size_t sampleCount = 0;
	if (!TryGetHeightDataLayout(*edited, axisCount, sampleCount))
		return static_cast<uint32>(syncedEntities.size());
	const uint32 last = edited->Resolution;

	struct CornerSample
	{
		entt::entity Entity = entt::null;
		TerrainComponent* Terrain = nullptr;
		uint32 X = 0;
		uint32 Z = 0;
		std::size_t Index = 0;
	};

	for (const int32 cz : { -1, 1 })
	{
		for (const int32 cx : { -1, 1 })
		{
			CornerSample participants[4]{};
			uint32 count = 0;
			bool hasDiagonal = false;
			participants[count++] = { editedEntity, edited, cx > 0 ? last : 0u, cz > 0 ? last : 0u, 0 };

			const int32 offsets[3][2] = { { cx, 0 }, { 0, cz }, { cx, cz } };
			for (int oi = 0; oi < 3; ++oi)
			{
				const int32 targetX = edited->TileX + offsets[oi][0];
				const int32 targetZ = edited->TileZ + offsets[oi][1];
				for (const auto& [otherEntity, other] : sameLandscapeTiles)
				{
					if (other->TileX != targetX || other->TileZ != targetZ || other->Resolution != edited->Resolution) continue;
					uint32 otherAxis = 0;
					std::size_t otherSamples = 0;
					if (!TryGetHeightDataLayout(*other, otherAxis, otherSamples)) continue;
					const uint32 vx = offsets[oi][0] == 0 ? (cx > 0 ? last : 0u) : (cx > 0 ? 0u : last);
					const uint32 vz = offsets[oi][1] == 0 ? (cz > 0 ? last : 0u) : (cz > 0 ? 0u : last);
					participants[count++] = { otherEntity, other, vx, vz, 0 };
					if (oi == 2) hasDiagonal = true;
					break;
				}
			}

			if (count < 3 && !hasDiagonal) continue;

			f32 sumH = 0.0f;
			bool syncSplat = true;
			uint32 sumSplat0[4]{};
			uint32 sumSplat1[4]{};
			for (uint32 i = 0; i < count; ++i)
			{
				auto& p = participants[i];
				p.Index = static_cast<std::size_t>(p.Z) * axisCount + p.X;
				sumH += p.Terrain->HeightData[p.Index];
				const bool hasSplat = p.Terrain->SplatData.size() == sampleCount * 4 && p.Terrain->SplatDataExtra.size() == sampleCount * 4;
				if (!hasSplat) { syncSplat = false; continue; }
				for (uint32 c = 0; c < 4; ++c)
				{
					sumSplat0[c] += p.Terrain->SplatData[p.Index * 4 + c];
					sumSplat1[c] += p.Terrain->SplatDataExtra[p.Index * 4 + c];
				}
			}

			const f32 avgH = std::clamp(sumH / static_cast<f32>(count), 0.0f, 1.0f);
			uint8 avg0[4]{};
			uint8 avg1[4]{};
			if (syncSplat)
			{
				for (uint32 c = 0; c < 4; ++c)
				{
					avg0[c] = static_cast<uint8>((sumSplat0[c] + count / 2u) / count);
					avg1[c] = static_cast<uint8>((sumSplat1[c] + count / 2u) / count);
				}
			}

			for (uint32 i = 0; i < count; ++i)
			{
				const auto& p = participants[i];
				const PixelRect rect{ p.X, p.Z, p.X + 1u, p.Z + 1u };
				bool tileModified = false;
				if (std::abs(p.Terrain->HeightData[p.Index] - avgH) > 1e-5f)
				{
					p.Terrain->HeightData[p.Index] = avgH;
					p.Terrain->MarkHeightDirty(rect);
					p.Terrain->IsDataDirty = true;
					RebaseEditLayers(*p.Terrain);
					tileModified = true;
				}
				if (syncSplat)
				{
					bool splatDirty = false;
					for (uint32 c = 0; c < 4; ++c)
					{
						if (p.Terrain->SplatData[p.Index * 4 + c] != avg0[c]) { p.Terrain->SplatData[p.Index * 4 + c] = avg0[c]; splatDirty = true; }
						if (p.Terrain->SplatDataExtra[p.Index * 4 + c] != avg1[c]) { p.Terrain->SplatDataExtra[p.Index * 4 + c] = avg1[c]; splatDirty = true; }
					}
					if (splatDirty)
					{
						p.Terrain->MarkSplatDirty(rect);
						p.Terrain->IsDataDirty = true;
						tileModified = true;
					}
				}
				if (tileModified) markSynced(p.Entity);
			}
		}
	}

	return static_cast<uint32>(syncedEntities.size());
}

entt::entity TerrainUtility::FindOwningLandscape(const entt::registry& registry, entt::entity terrainEntity)
{
	if (!registry.valid(terrainEntity) || !registry.all_of<TerrainComponent>(terrainEntity)) return entt::null;
	const auto* hierarchy = registry.try_get<HierarchyComponent>(terrainEntity);
	if (!hierarchy || !registry.valid(hierarchy->parent) || !registry.all_of<LandscapeComponent>(hierarchy->parent)) return entt::null;
	return hierarchy->parent;
}

std::span<const char* const> TerrainUtility::GetLandscapeOwnedTerrainProperties()
{
	// SyncLandscapeTiles가 쓰는 필드와 같은 목록을 유지한다.
	static constexpr const char* names[] = { "Width", "Length", "MaxHeight", "Resolution", "EnableChunkLOD", "ChunkCountPerAxis",
		"LOD0Distance", "LOD1Distance", "LOD2Distance", "LODHysteresis", "StreamingLoadDistance", "TileStreamingDistance",
		"ProxyLodDistance", "TerrainMaterial", "WaterMaterial", "Layers", "HeightBlendContrast", "MacroTilingScale", "MacroBlendStartDistance",
		"MacroBlendEndDistance", "MacroBlendStrength", "ApplyCliffLayer", "CliffLayerIndex", "CliffStartSlopeDeg",
		"CliffEndSlopeDeg", "WalkableMaxSlopeDeg", "FoliageLayers", "EnableGpuFoliage" };
	return names;
}

void TerrainUtility::SyncLandscapeTiles(entt::registry& registry)
{
	const glm::quat identity = glm::quat::wxyz(1.0f, 0.0f, 0.0f, 0.0f);
	for (auto [entity, landscape, hierarchy] : registry.view<LandscapeComponent, HierarchyComponent>().each())
	{
		for (const entt::entity child : hierarchy.children)
		{
			auto* tile = registry.valid(child) ? registry.try_get<TerrainComponent>(child) : nullptr;
			if (!tile) continue;

			// 같은 값을 다시 써도 TerrainSystem은 Built* 값과 비교해 바뀐 경우에만 다시 만든다.
			tile->Width = landscape.TileWidth;
			tile->Length = landscape.TileLength;
			tile->MaxHeight = landscape.MaxHeight;
			tile->Resolution = landscape.TileResolution;
			tile->EnableChunkLOD = landscape.EnableChunkLOD;
			tile->ChunkCountPerAxis = landscape.ChunkCountPerAxis;
			tile->LOD0Distance = landscape.LOD0Distance;
			tile->LOD1Distance = landscape.LOD1Distance;
			tile->LOD2Distance = landscape.LOD2Distance;
			tile->LODHysteresis = landscape.LODHysteresis;
			tile->StreamingLoadDistance = landscape.StreamingLoadDistance;
			tile->TileStreamingDistance = landscape.TileStreamingDistance;
			tile->ProxyLodDistance = landscape.ProxyLodDistance;
			tile->TerrainMaterial = landscape.TerrainMaterial;
			tile->WaterMaterial = landscape.WaterMaterial;
			// 벡터는 다를 때만 복사해 매 프레임 할당을 피한다. 배치·드로우 무효화는 TerrainSystem의 두 해시가 판단한다.
			if (tile->Layers != landscape.Layers) tile->Layers = landscape.Layers;
			tile->HeightBlendContrast = landscape.HeightBlendContrast;
			tile->MacroTilingScale = landscape.MacroTilingScale;
			tile->MacroBlendStartDistance = landscape.MacroBlendStartDistance;
			tile->MacroBlendEndDistance = landscape.MacroBlendEndDistance;
			tile->MacroBlendStrength = landscape.MacroBlendStrength;
			tile->ApplyCliffLayer = landscape.ApplyCliffLayer;
			tile->CliffLayerIndex = landscape.CliffLayerIndex;
			tile->CliffStartSlopeDeg = landscape.CliffStartSlopeDeg;
			tile->CliffEndSlopeDeg = landscape.CliffEndSlopeDeg;
			tile->WalkableMaxSlopeDeg = landscape.WalkableMaxSlopeDeg;
			if (tile->FoliageLayers != landscape.FoliageLayers) tile->FoliageLayers = landscape.FoliageLayers;
			tile->EnableGpuFoliage = landscape.EnableGpuFoliage;

			// 타일 위치는 격자에서만 계산한다. 랜드스케이프를 옮기려면 부모 Transform을, 타일을 옮기려면 TileX·TileZ를 바꾼다.
			auto* transform = registry.try_get<TransformComponent>(child);
			if (!transform) continue;
			const vec3 gridPosition(static_cast<f32>(tile->TileX) * landscape.TileWidth, 0.0f, static_cast<f32>(tile->TileZ) * landscape.TileLength);
			transform->absolute = ETransformAbsolute::None;
			if (transform->position != gridPosition) static_cast<void>(transform->SetLocalPosition(gridPosition));
			if (transform->rotation != identity) static_cast<void>(transform->SetLocalRotation(identity));
			if (transform->scale != vec3(1.0f)) static_cast<void>(transform->SetLocalScale(vec3(1.0f)));
		}
	}
}

namespace
{
	using namespace Engine;

	// 정의는 EnsureLayerData 앞(같은 익명 네임스페이스). GatherLandscapeRegion이 먼저 쓴다.
	bool FitLayerPlane(std::vector<uint8>& data, uint32 channels, uint32 resolution, std::size_t sampleCount, uint8 firstChannelDefault);

	// 타일 (TileX, TileZ)가 덮는 랜드스케이프 정점 범위와 요청 영역의 겹침(양 끝 포함).
	bool TileRegionOverlap(const TerrainComponent& tile, uint32 resolution, int32 minX, int32 minZ, int32 maxX, int32 maxZ,
		int64& x0, int64& z0, int64& fromX, int64& fromZ, int64& toX, int64& toZ)
	{
		x0 = static_cast<int64>(tile.TileX) * resolution;
		z0 = static_cast<int64>(tile.TileZ) * resolution;
		fromX = (std::max)(x0, static_cast<int64>(minX));
		fromZ = (std::max)(z0, static_cast<int64>(minZ));
		toX = (std::min)(x0 + resolution, static_cast<int64>(maxX));
		toZ = (std::min)(z0 + resolution, static_cast<int64>(maxZ));
		return fromX <= toX && fromZ <= toZ;
	}

	void GrowRect(std::optional<PixelRect>& rect, uint32 x, uint32 z)
	{
		if (!rect) { rect = PixelRect{ x, z, x + 1, z + 1 }; return; }
		rect->minX = (std::min)(rect->minX, x);
		rect->minY = (std::min)(rect->minY, z);
		rect->maxX = (std::max)(rect->maxX, x + 1);
		rect->maxY = (std::max)(rect->maxY, z + 1);
	}
}

bool TerrainUtility::GatherLandscapeRegion(const entt::registry& registry, entt::entity landscapeEntity, int32 minX, int32 minZ, int32 maxX, int32 maxZ,
	TerrainRegionBuffer& out, ETerrainRegionChannels channels)
{
	const auto* landscape = registry.valid(landscapeEntity) ? registry.try_get<LandscapeComponent>(landscapeEntity) : nullptr;
	const auto* hierarchy = landscape ? registry.try_get<HierarchyComponent>(landscapeEntity) : nullptr;
	if (!hierarchy || maxX < minX || maxZ < minZ) return false;
	const uint32 resolution = landscape->TileResolution;
	uint32 axisCount = 0;
	std::size_t sampleCount = 0;
	if (!TryGetHeightmapSize(resolution, axisCount, sampleCount)) return false;
	const int64 width = static_cast<int64>(maxX) - minX + 1;
	const int64 height = static_cast<int64>(maxZ) - minZ + 1;
	// 브러시 영역은 타일 몇 개 크기면 충분하다. 잘못된 좌표로 거대한 버퍼를 만들지 않는다.
	if (width * height > static_cast<int64>(sampleCount) * 16) return false;

	const bool wantHeights = HasTerrainRegionChannel(channels, ETerrainRegionChannels::Heights);
	const bool wantSplat = HasTerrainRegionChannel(channels, ETerrainRegionChannels::Splat);
	const bool wantAttributes = HasTerrainRegionChannel(channels, ETerrainRegionChannels::Attributes);
	const bool wantWater = HasTerrainRegionChannel(channels, ETerrainRegionChannels::WaterHeights);

	// 호출자가 넘긴 out 벡터 용량을 재사용해 드래그 중 프레임당 힙 할당을 줄인다.
	out.MinX = minX;
	out.MinZ = minZ;
	out.Width = static_cast<uint32>(width);
	out.Height = static_cast<uint32>(height);
	out.Resolution = resolution;
	out.Channels = channels;
	out.TileWidth = landscape->TileWidth;
	out.TileLength = landscape->TileLength;
	out.MaxHeight = landscape->MaxHeight;
	out.Tiles.clear();
	const std::size_t count = static_cast<std::size_t>(width * height);
	if (wantHeights) out.Heights.assign(count, 0.0f); else out.Heights.clear();
	if (wantSplat) { out.Splat0.assign(count * 4, 0); out.Splat1.assign(count * 4, 0); } else { out.Splat0.clear(); out.Splat1.clear(); }
	if (wantAttributes) out.Attributes.assign(count, 0); else out.Attributes.clear();
	if (wantWater) out.WaterHeights.assign(count, -1.0f); else out.WaterHeights.clear();
	out.Coverage.assign(count, 0);

	for (const entt::entity child : hierarchy->children)
	{
		const auto* tile = registry.valid(child) ? registry.try_get<TerrainComponent>(child) : nullptr;
		int64 x0, z0, fromX, fromZ, toX, toZ;
		if (!tile || tile->Resolution != resolution || tile->HeightData.size() != sampleCount ||
			!TileRegionOverlap(*tile, resolution, minX, minZ, maxX, maxZ, x0, z0, fromX, fromZ, toX, toZ)) continue;
		out.Tiles.push_back(child);
	}
	std::ranges::sort(out.Tiles, [&](entt::entity l, entt::entity r)
	{
		const auto& a = registry.get<TerrainComponent>(l);
		const auto& b = registry.get<TerrainComponent>(r);
		return a.TileZ != b.TileZ ? a.TileZ < b.TileZ : a.TileX < b.TileX;
	});

	for (const entt::entity entity : out.Tiles)
	{
		const auto& tile = registry.get<TerrainComponent>(entity);
		std::vector<uint8> fitted0, fitted1, fittedAttributes;
		const auto* splat0 = &tile.SplatData;
		const auto* splat1 = &tile.SplatDataExtra;
		const auto* attributes = &tile.AttributeData;
		if (wantSplat)
		{
			if (splat0->size() != sampleCount * 4) { fitted0 = *splat0; FitLayerPlane(fitted0, 4, resolution, sampleCount, 255); splat0 = &fitted0; }
			if (splat1->size() != sampleCount * 4) { fitted1 = *splat1; FitLayerPlane(fitted1, 4, resolution, sampleCount, 0); splat1 = &fitted1; }
		}
		if (wantAttributes && attributes->size() != sampleCount)
		{
			fittedAttributes = *attributes;
			FitLayerPlane(fittedAttributes, 1, resolution, sampleCount, 0);
			attributes = &fittedAttributes;
		}

		int64 x0, z0, fromX, fromZ, toX, toZ;
		TileRegionOverlap(tile, resolution, minX, minZ, maxX, maxZ, x0, z0, fromX, fromZ, toX, toZ);
		for (int64 z = fromZ; z <= toZ; ++z)
			for (int64 x = fromX; x <= toX; ++x)
			{
				const std::size_t i = out.Index(static_cast<int32>(x), static_cast<int32>(z));
				if (out.Coverage[i]) continue;
				out.Coverage[i] = 1;
				const std::size_t local = static_cast<std::size_t>(z - z0) * axisCount + static_cast<std::size_t>(x - x0);
				if (wantHeights) out.Heights[i] = tile.HeightData[local];
				if (wantSplat)
				{
					std::copy_n(splat0->begin() + local * 4, 4, out.Splat0.begin() + i * 4);
					std::copy_n(splat1->begin() + local * 4, 4, out.Splat1.begin() + i * 4);
				}
				if (wantAttributes) out.Attributes[i] = (*attributes)[local];
				if (wantWater && tile.WaterHeightData.size() == sampleCount) out.WaterHeights[i] = tile.WaterHeightData[local];
			}
	}

	if (wantHeights) out.OriginalHeights = out.Heights; else out.OriginalHeights.clear();
	if (wantSplat) { out.OriginalSplat0 = out.Splat0; out.OriginalSplat1 = out.Splat1; } else { out.OriginalSplat0.clear(); out.OriginalSplat1.clear(); }
	if (wantAttributes) out.OriginalAttributes = out.Attributes; else out.OriginalAttributes.clear();
	if (wantWater) out.OriginalWaterHeights = out.WaterHeights; else out.OriginalWaterHeights.clear();
	return true;
}

uint32 TerrainUtility::ScatterLandscapeRegion(entt::registry& registry, const TerrainRegionBuffer& region)
{
	const std::size_t count = static_cast<std::size_t>(region.Width) * region.Height;
	uint32 axisCount = 0;
	std::size_t sampleCount = 0;
	const bool hasHeights = HasTerrainRegionChannel(region.Channels, ETerrainRegionChannels::Heights) &&
		region.Heights.size() == count && region.OriginalHeights.size() == count;
	const bool hasSplat = HasTerrainRegionChannel(region.Channels, ETerrainRegionChannels::Splat) &&
		region.Splat0.size() == count * 4 && region.OriginalSplat0.size() == count * 4 &&
		region.Splat1.size() == count * 4 && region.OriginalSplat1.size() == count * 4;
	const bool hasAttributes = HasTerrainRegionChannel(region.Channels, ETerrainRegionChannels::Attributes) &&
		region.Attributes.size() == count && region.OriginalAttributes.size() == count;
	const bool hasWater = HasTerrainRegionChannel(region.Channels, ETerrainRegionChannels::WaterHeights) &&
		region.WaterHeights.size() == count && region.OriginalWaterHeights.size() == count;
	if (count == 0 || !TryGetHeightmapSize(region.Resolution, axisCount, sampleCount) ||
		region.Coverage.size() != count || (!hasHeights && !hasSplat && !hasAttributes && !hasWater))
		return 0u;
	const int32 maxX = region.MinX + static_cast<int32>(region.Width) - 1;
	const int32 maxZ = region.MinZ + static_cast<int32>(region.Height) - 1;

	uint32 changedTiles = 0u;
	for (const entt::entity entity : region.Tiles)
	{
		auto* tile = registry.valid(entity) ? registry.try_get<TerrainComponent>(entity) : nullptr;
		int64 x0, z0, fromX, fromZ, toX, toZ;
		if (!tile || tile->Resolution != region.Resolution || tile->HeightData.size() != sampleCount ||
			!TileRegionOverlap(*tile, region.Resolution, region.MinX, region.MinZ, maxX, maxZ, x0, z0, fromX, fromZ, toX, toZ)) continue;

		const bool writeActiveEditLayer = tile->ActiveEditLayerIndex >= 0
			&& static_cast<std::size_t>(tile->ActiveEditLayerIndex) < tile->EditLayers.size()
			&& tile->BaseHeightData.size() == sampleCount
			&& tile->EditLayers[static_cast<std::size_t>(tile->ActiveEditLayerIndex)].HeightDelta.size() == sampleCount
			&& tile->EditLayers[static_cast<std::size_t>(tile->ActiveEditLayerIndex)].Visible
			&& std::abs(tile->EditLayers[static_cast<std::size_t>(tile->ActiveEditLayerIndex)].Weight) > 1e-4f;

		std::optional<PixelRect> heightRect, splatRect, attributeRect;
		bool waterChanged = false;
		for (int64 z = fromZ; z <= toZ; ++z)
			for (int64 x = fromX; x <= toX; ++x)
			{
				const std::size_t i = region.Index(static_cast<int32>(x), static_cast<int32>(z));
				if (!region.Coverage[i]) continue;
				const uint32 lx = static_cast<uint32>(x - x0);
				const uint32 lz = static_cast<uint32>(z - z0);
				const std::size_t local = static_cast<std::size_t>(lz) * axisCount + lx;
				// 비트 단위로 비교해 바뀌지 않은 정점은 건드리지 않는다(NaN·-0.0도 그대로 둔다).
				if (hasHeights && std::memcmp(&region.Heights[i], &region.OriginalHeights[i], sizeof(f32)) != 0)
				{
					if (writeActiveEditLayer)
					{
						auto& activeLayer = tile->EditLayers[static_cast<std::size_t>(tile->ActiveEditLayerIndex)];
						const f32 delta = region.Heights[i] - region.OriginalHeights[i];
						activeLayer.HeightDelta[local] += delta / activeLayer.Weight;
						f32 composed = tile->BaseHeightData[local];
						for (const auto& layer : tile->EditLayers)
						{
							if (!layer.Visible || layer.HeightDelta.size() != sampleCount) continue;
							composed += layer.HeightDelta[local] * layer.Weight;
						}
						tile->HeightData[local] = std::clamp(composed, 0.0f, 1.0f);
					}
					else
					{
						tile->HeightData[local] = region.Heights[i];
					}
					GrowRect(heightRect, lx, lz);
				}
				const bool splatChanged = hasSplat && (
					!std::equal(region.Splat0.begin() + i * 4, region.Splat0.begin() + i * 4 + 4, region.OriginalSplat0.begin() + i * 4) ||
					!std::equal(region.Splat1.begin() + i * 4, region.Splat1.begin() + i * 4 + 4, region.OriginalSplat1.begin() + i * 4));
				const bool attributeChanged = hasAttributes && region.Attributes[i] != region.OriginalAttributes[i];
				if (splatChanged || attributeChanged) EnsureLayerData(*tile);
				if (splatChanged)
				{
					std::copy_n(region.Splat0.begin() + i * 4, 4, tile->SplatData.begin() + local * 4);
					std::copy_n(region.Splat1.begin() + i * 4, 4, tile->SplatDataExtra.begin() + local * 4);
					GrowRect(splatRect, lx, lz);
				}
				if (attributeChanged)
				{
					tile->AttributeData[local] = region.Attributes[i];
					GrowRect(attributeRect, lx, lz);
				}
				if (hasWater && std::memcmp(&region.WaterHeights[i], &region.OriginalWaterHeights[i], sizeof(f32)) != 0)
				{
					if (tile->WaterHeightData.size() != sampleCount) tile->WaterHeightData.assign(sampleCount, -1.0f);
					tile->WaterHeightData[local] = region.WaterHeights[i];
					waterChanged = true;
				}
			}

		if (heightRect)
		{
			tile->MarkHeightDirty(*heightRect);
			if (!writeActiveEditLayer) RebaseEditLayers(*tile);
		}
		if (splatRect) tile->MarkSplatDirty(*splatRect);
		if (attributeRect) tile->MarkAttributeDirty(*attributeRect);
		if (waterChanged) tile->MarkWaterDirty();
		if (heightRect || splatRect || attributeRect || waterChanged)
		{
			tile->IsDataDirty = true;
			++changedTiles;
		}
	}
	return changedTiles;
}

bool TerrainUtility::CanShareTerrainNormalEdge(const TerrainComponent& a, const TerrainComponent& b,
	const mat4& aWorld, const mat4& bWorld, int32 dirX, int32 dirZ)
{
	const bool cardinal = (dirX == 0 && (dirZ == -1 || dirZ == 1)) || (dirZ == 0 && (dirX == -1 || dirX == 1));
	if (!cardinal || a.Resolution != b.Resolution || a.Width != b.Width ||
		a.Length != b.Length || a.MaxHeight != b.MaxHeight)
		return false;
	if (aWorld[0] != bWorld[0] || aWorld[1] != bWorld[1] || aWorld[2] != bWorld[2])
		return false;

	const vec4 offset(static_cast<f32>(dirX) * a.Width, 0.0f, static_cast<f32>(dirZ) * a.Length, 1.0f);
	const vec3 delta(bWorld[3] - aWorld * offset);
	return glm::all(glm::lessThanEqual(glm::abs(delta), vec3(1e-3f)));
}

bool TerrainUtility::ComputeChunkRange(uint32 resolution, uint32 chunkCountPerAxis, uint32 chunkX, uint32 chunkZ, uint32& outMinVertexX, uint32& outMaxVertexX, uint32& outMinVertexZ, uint32& outMaxVertexZ, vec2& outUVOffset, vec2& outUVScale)
{
	if (resolution == 0 || resolution > TerrainComponent::MaxResolution || chunkCountPerAxis == 0)
		return false;

	const uint32 effectiveChunks = std::clamp(chunkCountPerAxis, 1u, std::min(resolution, TerrainComponent::MaxChunkCountPerAxis));
	if (chunkX >= effectiveChunks || chunkZ >= effectiveChunks)
		return false;

	outMinVertexX = static_cast<uint32>((static_cast<uint64>(chunkX) * resolution) / effectiveChunks);
	outMaxVertexX = static_cast<uint32>((static_cast<uint64>(chunkX + 1u) * resolution) / effectiveChunks);
	outMinVertexZ = static_cast<uint32>((static_cast<uint64>(chunkZ) * resolution) / effectiveChunks);
	outMaxVertexZ = static_cast<uint32>((static_cast<uint64>(chunkZ + 1u) * resolution) / effectiveChunks);
	if (outMinVertexX >= outMaxVertexX || outMinVertexZ >= outMaxVertexZ)
		return false;

	const f32 invResolution = 1.0f / static_cast<f32>(resolution);
	outUVOffset = vec2(static_cast<f32>(outMinVertexX) * invResolution, static_cast<f32>(outMinVertexZ) * invResolution);
	outUVScale = vec2(static_cast<f32>(outMaxVertexX - outMinVertexX) * invResolution, static_cast<f32>(outMaxVertexZ - outMinVertexZ) * invResolution);
	return true;
}

bool TerrainUtility::ComputeChunkLocalBounds(const TerrainComponent& terrain, uint32 minVertexX, uint32 maxVertexX, uint32 minVertexZ, uint32 maxVertexZ, BoundingBox& outLocalBounds)
{
	uint32 axisCount = 0;
	std::size_t sampleCount = 0;
	if (!std::isfinite(terrain.Width) || terrain.Width <= 0.0f ||
		!std::isfinite(terrain.Length) || terrain.Length <= 0.0f ||
		!std::isfinite(terrain.MaxHeight) || terrain.MaxHeight < 0.0f ||
		!TryGetGridLayout(terrain.Resolution, axisCount, sampleCount) ||
		minVertexX >= maxVertexX || maxVertexX > terrain.Resolution ||
		minVertexZ >= maxVertexZ || maxVertexZ > terrain.Resolution)
		return false;

	const f32 invResolution = 1.0f / static_cast<f32>(terrain.Resolution);
	const f32 minX = -terrain.Width * 0.5f + static_cast<f32>(minVertexX) * invResolution * terrain.Width;
	const f32 maxX = -terrain.Width * 0.5f + static_cast<f32>(maxVertexX) * invResolution * terrain.Width;
	const f32 minZ = -terrain.Length * 0.5f + static_cast<f32>(minVertexZ) * invResolution * terrain.Length;
	const f32 maxZ = -terrain.Length * 0.5f + static_cast<f32>(maxVertexZ) * invResolution * terrain.Length;

	f32 minY = 0.0f;
	f32 maxY = terrain.MaxHeight;
	if (terrain.HeightData.size() == sampleCount)
	{
		f32 minH = 1.0f;
		f32 maxH = 0.0f;
		for (uint32 z = minVertexZ; z <= maxVertexZ; ++z)
		{
			const std::size_t rowOffset = static_cast<std::size_t>(z) * axisCount;
			for (uint32 x = minVertexX; x <= maxVertexX; ++x)
			{
				const f32 raw = terrain.HeightData[rowOffset + x];
				const f32 h = std::isfinite(raw) ? std::clamp(raw, 0.0f, 1.0f) : 0.0f;
				minH = (std::min)(minH, h);
				maxH = (std::max)(maxH, h);
			}
		}
		minY = minH * terrain.MaxHeight;
		maxY = maxH * terrain.MaxHeight;
	}

	outLocalBounds = BoundingBox(vec3(minX, minY, minZ), vec3(maxX, maxY, maxZ));
	return outLocalBounds.IsValid();
}

bool TerrainUtility::ComputeChunkWorldBounds(const BoundingBox& localBounds, const mat4& worldMatrix, BoundingBox& outWorldBounds)
{
	return localBounds.TryTransformToAABB(worldMatrix, outWorldBounds);
}

f32 TerrainUtility::ComputeDistanceToBoundingBox(const vec3& point, const BoundingBox& bounds)
{
	const vec3 clamped = glm::clamp(point, bounds.min, bounds.max);
	return glm::length(point - clamped);
}

uint32 TerrainUtility::SelectChunkLOD(f32 distance, uint32 previousLOD, f32 lod0Distance, f32 lod1Distance, f32 lod2Distance, f32 hysteresis)
{
	const f32 d0 = std::isfinite(lod0Distance) ? (std::max)(0.0f, lod0Distance) : 80.0f;
	const f32 d1 = std::isfinite(lod1Distance) ? (std::max)(d0, lod1Distance) : (std::max)(d0, 180.0f);
	const f32 d2 = std::isfinite(lod2Distance) ? (std::max)(d1, lod2Distance) : (std::max)(d1, 350.0f);
	const f32 dist = std::isfinite(distance) ? (std::max)(0.0f, distance) : 0.0f;
	const f32 h = (previousLOD < TerrainComponent::MaxLODLevels && std::isfinite(hysteresis)) ? (std::max)(0.0f, hysteresis) : 0.0f;

	if (previousLOD >= TerrainComponent::MaxLODLevels || h <= 0.0f)
	{
		if (dist <= d0) return 0u;
		if (dist <= d1) return 1u;
		if (dist <= d2) return 2u;
		return 3u;
	}

	const f32 thresholds[3] = { d0, d1, d2 };
	uint32 lod = previousLOD;
	while (lod < TerrainComponent::MaxLODLevels - 1u && dist > thresholds[lod] + h)
		++lod;
	while (lod > 0u && dist < (std::max)(0.0f, thresholds[lod - 1u] - h))
		--lod;
	return lod;
}

bool TerrainUtility::ShouldChunkBeLoaded(f32 distance, bool currentlyLoaded, f32 loadDistance, f32 hysteresis)
{
	if (!std::isfinite(loadDistance) || loadDistance <= 0.0f)
		return true;

	const f32 dist = std::isfinite(distance) ? (std::max)(0.0f, distance) : 0.0f;
	const f32 h = std::isfinite(hysteresis) ? (std::max)(0.0f, hysteresis) : 0.0f;
	return currentlyLoaded ? (dist <= loadDistance + h) : (dist <= loadDistance);
}

bool TerrainUtility::IsChunkVisibleInFrustum(const Frustum& frustum, const BoundingBox& worldBounds)
{
	return FrustumCuller::TestBoundingBox(frustum, worldBounds);
}

f32 TerrainUtility::EvaluateFalloff(f32 normalizedDist, f32 falloff, ETerrainFalloffCurve curve)
{
	if (normalizedDist >= 1.0f) return 0.0f;
	if (normalizedDist <= 0.0f) return 1.0f;
	const f32 clampedFalloff = std::clamp(falloff, 0.01f, 1.0f);
	const f32 inner = 1.0f - clampedFalloff;
	if (normalizedDist <= inner) return 1.0f;
	const f32 t = std::clamp((normalizedDist - inner) / clampedFalloff, 0.0f, 1.0f);
	switch (curve)
	{
	case ETerrainFalloffCurve::Linear:
		return 1.0f - t;
	case ETerrainFalloffCurve::Spherical:
		return std::sqrt((std::max)(0.0f, 1.0f - t * t));
	case ETerrainFalloffCurve::Tip:
	{
		const f32 u = 1.0f - t;
		return u * u * u;
	}
	case ETerrainFalloffCurve::Smooth:
	default:
		return 1.0f - (t * t * (3.0f - 2.0f * t));
	}
}

f32 TerrainUtility::SampleAlphaStamp(const TerrainAlphaStamp& stamp, f32 u, f32 v)
{
	if (!stamp.IsValid() || u < 0.0f || u > 1.0f || v < 0.0f || v > 1.0f)
		return 0.0f;
	const f32 fx = u * static_cast<f32>(stamp.Width - 1u);
	const f32 fy = v * static_cast<f32>(stamp.Height - 1u);
	const uint32 x0 = static_cast<uint32>(fx);
	const uint32 y0 = static_cast<uint32>(fy);
	const uint32 x1 = (std::min)(x0 + 1u, stamp.Width - 1u);
	const uint32 y1 = (std::min)(y0 + 1u, stamp.Height - 1u);
	const f32 tx = fx - static_cast<f32>(x0);
	const f32 ty = fy - static_cast<f32>(y0);
	const auto at = [&](uint32 px, uint32 py) { return stamp.Data[static_cast<std::size_t>(py) * stamp.Width + px]; };
	const f32 top = at(x0, y0) * (1.0f - tx) + at(x1, y0) * tx;
	const f32 bot = at(x0, y1) * (1.0f - tx) + at(x1, y1) * tx;
	return std::clamp(top * (1.0f - ty) + bot * ty, 0.0f, 1.0f);
}

TerrainAlphaStamp TerrainUtility::MakeBuiltinAlphaStamp(uint32 presetIndex, uint32 size)
{
	TerrainAlphaStamp stamp{};
	const uint32 dim = std::clamp(size, 8u, 256u);
	stamp.Width = dim;
	stamp.Height = dim;
	stamp.Data.assign(static_cast<std::size_t>(dim) * dim, 0.0f);

	for (uint32 y = 0; y < dim; ++y)
	{
		const f32 ny = (static_cast<f32>(y) / static_cast<f32>(dim - 1u)) * 2.0f - 1.0f;
		for (uint32 x = 0; x < dim; ++x)
		{
			const f32 nx = (static_cast<f32>(x) / static_cast<f32>(dim - 1u)) * 2.0f - 1.0f;
			const f32 r = std::sqrt(nx * nx + ny * ny);
			f32 val = 0.0f;
			switch (presetIndex)
			{
			case 1: // SoftStar (5-point star)
			{
				const f32 ang = std::atan2(ny, nx);
				const f32 starR = 0.68f + 0.28f * std::cos(ang * 5.0f);
				val = EvaluateFalloff(r / starR, 0.65f, ETerrainFalloffCurve::Smooth);
				break;
			}
			case 2: // Crater (ring rim)
			{
				const f32 rim = std::exp(-((r - 0.62f) * (r - 0.62f)) / 0.035f);
				const f32 fade = EvaluateFalloff(r, 0.25f, ETerrainFalloffCurve::Smooth);
				val = std::clamp(rim * fade, 0.0f, 1.0f);
				break;
			}
			case 3: // RidgeNoise (rocky organic stamp)
			{
				const f32 n1 = 1.0f - std::abs(SampleValueNoise2D((nx + 2.0f) * 3.5f, (ny + 2.0f) * 3.5f, 701u) * 2.0f - 1.0f);
				const f32 n2 = 1.0f - std::abs(SampleValueNoise2D((nx + 2.0f) * 7.5f, (ny + 2.0f) * 7.5f, 919u) * 2.0f - 1.0f);
				const f32 fade = EvaluateFalloff(r, 0.55f, ETerrainFalloffCurve::Smooth);
				val = std::clamp((n1 * 0.65f + n2 * 0.35f) * fade, 0.0f, 1.0f);
				break;
			}
			case 4: // SquareSoft (rounded square)
			{
				const f32 d = (std::max)(std::abs(nx), std::abs(ny));
				val = EvaluateFalloff(d, 0.35f, ETerrainFalloffCurve::Smooth);
				break;
			}
			default:
				val = EvaluateFalloff(r, 0.5f, ETerrainFalloffCurve::Smooth);
				break;
			}
			stamp.Data[static_cast<std::size_t>(y) * dim + x] = std::clamp(val, 0.0f, 1.0f);
		}
	}
	return stamp;
}

bool TerrainUtility::LoadAlphaStampFromFile(const std::wstring& filePath, TerrainAlphaStamp& outStamp)
{
	HeightImage image;
	if (!DecodeHeightImage(std::filesystem::path(filePath), image) || image.Width <= 0 || image.Height <= 0)
		return false;
	outStamp.Width = static_cast<uint32>(image.Width);
	outStamp.Height = static_cast<uint32>(image.Height);
	outStamp.Data = std::move(image.Values);
	return outStamp.IsValid();
}

bool TerrainUtility::SampleHeightWorld(const TerrainComponent& terrain, const glm::mat4& worldMatrix, f32 worldX, f32 worldZ, f32& outWorldY, f32* outNormHeight)
{
	uint32 axisCount = 0;
	std::size_t sampleCount = 0;
	if (!TryGetHeightDataLayout(terrain, axisCount, sampleCount) || terrain.Width <= 0.0f || terrain.Length <= 0.0f)
		return false;

	const glm::mat4 invWorld = glm::inverse(worldMatrix);
	const vec3 localPos = vec3(invWorld * vec4(worldX, 0.0f, worldZ, 1.0f));
	const f32 u = (localPos.x + terrain.Width * 0.5f) / terrain.Width;
	const f32 v = (localPos.z + terrain.Length * 0.5f) / terrain.Length;
	if (u < 0.0f || u > 1.0f || v < 0.0f || v > 1.0f)
		return false;

	const f32 fx = u * static_cast<f32>(terrain.Resolution);
	const f32 fz = v * static_cast<f32>(terrain.Resolution);
	const uint32 x0 = (std::min)(static_cast<uint32>(fx), terrain.Resolution);
	const uint32 z0 = (std::min)(static_cast<uint32>(fz), terrain.Resolution);
	const uint32 x1 = (std::min)(x0 + 1u, terrain.Resolution);
	const uint32 z1 = (std::min)(z0 + 1u, terrain.Resolution);
	const f32 tx = fx - static_cast<f32>(x0);
	const f32 tz = fz - static_cast<f32>(z0);
	const auto at = [&](uint32 px, uint32 pz) { return terrain.HeightData[static_cast<std::size_t>(pz) * axisCount + px]; };
	const f32 h0 = at(x0, z0) * (1.0f - tx) + at(x1, z0) * tx;
	const f32 h1 = at(x0, z1) * (1.0f - tx) + at(x1, z1) * tx;
	const f32 normH = std::clamp(h0 * (1.0f - tz) + h1 * tz, 0.0f, 1.0f);
	if (outNormHeight) *outNormHeight = normH;

	const vec3 worldSurf = vec3(worldMatrix * vec4(localPos.x, normH * terrain.MaxHeight, localPos.z, 1.0f));
	outWorldY = worldSurf.y;
	return true;
}

bool TerrainUtility::SampleSceneHeightWorld(const entt::registry& registry, f32 worldX, f32 worldZ, TerrainSurfaceSample& outSample)
{
	auto view = registry.view<TerrainComponent, WorldTransformComponent, FlagComponent>();
	for (auto [entity, terrain, worldTransform, flag] : view.each())
	{
		if (!IsComponentEnabled<TerrainComponent>(registry, entity)) continue;
		if (!flag.IsActiveInHierarchy() || !flag.IsVisibleInHierarchy() || HasFlag(flag.effectiveFlags, EEntityFlag::Dead)) continue;
		if (!SampleHeightWorld(terrain, worldTransform.worldMatrix, worldX, worldZ, outSample.WorldY, &outSample.NormHeight)) continue;

		outSample.TileEntity = entity;
		outSample.Attribute = ETerrainAttribute::None;
		uint32 axisCount = 0;
		std::size_t sampleCount = 0;
		if (TryGetHeightDataLayout(terrain, axisCount, sampleCount) && terrain.AttributeData.size() == sampleCount)
		{
			const vec3 localPos = vec3(glm::inverse(worldTransform.worldMatrix) * vec4(worldX, 0.0f, worldZ, 1.0f));
			const f32 u = std::clamp((localPos.x + terrain.Width * 0.5f) / terrain.Width, 0.0f, 1.0f);
			const f32 v = std::clamp((localPos.z + terrain.Length * 0.5f) / terrain.Length, 0.0f, 1.0f);
			const uint32 px = (std::min)(static_cast<uint32>(std::lround(u * static_cast<f32>(terrain.Resolution))), terrain.Resolution);
			const uint32 pz = (std::min)(static_cast<uint32>(std::lround(v * static_cast<f32>(terrain.Resolution))), terrain.Resolution);
			outSample.Attribute = static_cast<ETerrainAttribute>(terrain.AttributeData[static_cast<std::size_t>(pz) * axisCount + px]);
		}
		return true;
	}
	return false;
}

bool TerrainUtility::InitializeEditLayers(TerrainComponent& terrain)
{
	uint32 axisCount = 0;
	std::size_t sampleCount = 0;
	if (!TryGetHeightDataLayout(terrain, axisCount, sampleCount))
		return false;
	terrain.BaseHeightData = terrain.HeightData;
	terrain.EditLayers.clear();
	TerrainEditLayer sculptLayer{};
	sculptLayer.Name = "Sculpt";
	sculptLayer.Visible = true;
	sculptLayer.Weight = 1.0f;
	sculptLayer.HeightDelta.assign(sampleCount, 0.0f);
	terrain.EditLayers.push_back(std::move(sculptLayer));
	terrain.ActiveEditLayerIndex = 0;
	return true;
}

uint32 TerrainUtility::AddEditLayer(TerrainComponent& terrain, const std::string& name)
{
	uint32 axisCount = 0;
	std::size_t sampleCount = 0;
	if (!TryGetHeightDataLayout(terrain, axisCount, sampleCount))
		return 0u;
	if (terrain.BaseHeightData.size() != sampleCount)
		terrain.BaseHeightData = terrain.HeightData;
	TerrainEditLayer layer{};
	layer.Name = name.empty() ? ("Layer " + std::to_string(terrain.EditLayers.size() + 1)) : name;
	layer.Visible = true;
	layer.Weight = 1.0f;
	layer.HeightDelta.assign(sampleCount, 0.0f);
	terrain.EditLayers.push_back(std::move(layer));
	terrain.ActiveEditLayerIndex = static_cast<int32>(terrain.EditLayers.size() - 1);
	return static_cast<uint32>(terrain.ActiveEditLayerIndex);
}

bool TerrainUtility::RecompositeEditLayers(TerrainComponent& terrain)
{
	uint32 axisCount = 0;
	std::size_t sampleCount = 0;
	if (!TryGetHeightDataLayout(terrain, axisCount, sampleCount) || terrain.BaseHeightData.size() != sampleCount)
		return false;

	bool changed = false;
	for (std::size_t i = 0; i < sampleCount; ++i)
	{
		f32 h = terrain.BaseHeightData[i];
		for (const auto& layer : terrain.EditLayers)
		{
			if (!layer.Visible || layer.HeightDelta.size() != sampleCount) continue;
			h += layer.HeightDelta[i] * layer.Weight;
		}
		h = std::clamp(h, 0.0f, 1.0f);
		if (std::abs(terrain.HeightData[i] - h) > 1e-6f)
		{
			terrain.HeightData[i] = h;
			changed = true;
		}
	}
	if (changed)
	{
		terrain.MarkHeightDirty();
		terrain.IsDataDirty = true;
	}
	return changed;
}

bool TerrainUtility::RebaseEditLayers(TerrainComponent& terrain)
{
	uint32 axisCount = 0;
	std::size_t sampleCount = 0;
	if (!TryGetHeightDataLayout(terrain, axisCount, sampleCount) ||
		terrain.EditLayers.empty() ||
		terrain.BaseHeightData.size() != sampleCount)
		return false;

	bool rebased = false;
	for (std::size_t i = 0; i < sampleCount; ++i)
	{
		f32 deltaSum = 0.0f;
		for (const auto& layer : terrain.EditLayers)
		{
			if (!layer.Visible || layer.HeightDelta.size() != sampleCount) continue;
			deltaSum += layer.HeightDelta[i] * layer.Weight;
		}
		const f32 expectedComposed = std::clamp(terrain.BaseHeightData[i] + deltaSum, 0.0f, 1.0f);
		// 바뀐 샘플만 BaseHeightData를 재계산한다. 클램프 때문에 값이 같은 지점은 Base를 유지한다.
		if (std::abs(terrain.HeightData[i] - expectedComposed) > 1e-6f)
		{
			terrain.BaseHeightData[i] = terrain.HeightData[i] - deltaSum;
			rebased = true;
		}
	}
	return rebased;
}

bool TerrainUtility::BakeEditLayers(TerrainComponent& terrain)
{
	if (terrain.EditLayers.empty()) return false;
	RecompositeEditLayers(terrain);
	terrain.BaseHeightData.clear();
	terrain.EditLayers.clear();
	terrain.ActiveEditLayerIndex = -1;
	terrain.IsDataDirty = true;
	return true;
}

bool TerrainUtility::CopyTerrainRegion(const TerrainComponent& terrain, const vec3& centerWorldPos, const glm::mat4& worldMatrix, f32 radius, TerrainRegionStamp& outStamp, bool includeSplat)
{
	uint32 axisCount = 0;
	std::size_t sampleCount = 0;
	if (!TryGetHeightDataLayout(terrain, axisCount, sampleCount) || radius <= 0.001f || terrain.Width <= 0.0f || terrain.Length <= 0.0f)
		return false;

	const glm::mat4 invWorld = glm::inverse(worldMatrix);
	const vec3 localPos = vec3(invWorld * vec4(centerWorldPos, 1.0f));
	const f32 halfW = terrain.Width * 0.5f;
	const f32 halfL = terrain.Length * 0.5f;
	if (localPos.x < -halfW || localPos.x > halfW || localPos.z < -halfL || localPos.z > halfL)
		return false;

	const uint32 minX = static_cast<uint32>(glm::clamp((localPos.x - radius + halfW) / terrain.Width, 0.0f, 1.0f) * terrain.Resolution);
	const uint32 maxX = (std::min)(static_cast<uint32>(std::ceil(glm::clamp((localPos.x + radius + halfW) / terrain.Width, 0.0f, 1.0f) * terrain.Resolution)), terrain.Resolution);
	const uint32 minZ = static_cast<uint32>(glm::clamp((localPos.z - radius + halfL) / terrain.Length, 0.0f, 1.0f) * terrain.Resolution);
	const uint32 maxZ = (std::min)(static_cast<uint32>(std::ceil(glm::clamp((localPos.z + radius + halfL) / terrain.Length, 0.0f, 1.0f) * terrain.Resolution)), terrain.Resolution);
	if (maxX < minX || maxZ < minZ) return false;

	const uint32 cx = (std::min)(static_cast<uint32>(std::lround(glm::clamp((localPos.x + halfW) / terrain.Width, 0.0f, 1.0f) * terrain.Resolution)), terrain.Resolution);
	const uint32 cz = (std::min)(static_cast<uint32>(std::lround(glm::clamp((localPos.z + halfL) / terrain.Length, 0.0f, 1.0f) * terrain.Resolution)), terrain.Resolution);
	const f32 centerH = terrain.HeightData[static_cast<std::size_t>(cz) * axisCount + cx];

	outStamp.Width = maxX - minX + 1u;
	outStamp.Height = maxZ - minZ + 1u;
	outStamp.Radius = radius;
	const std::size_t count = static_cast<std::size_t>(outStamp.Width) * outStamp.Height;
	outStamp.HeightOffsets.assign(count, 0.0f);

	const bool hasSplat = includeSplat && terrain.SplatData.size() == sampleCount * 4 && terrain.SplatDataExtra.size() == sampleCount * 4;
	outStamp.HasSplat = hasSplat;
	if (hasSplat)
	{
		outStamp.Splat0.assign(count * 4, 0u);
		outStamp.Splat1.assign(count * 4, 0u);
	}
	else
	{
		outStamp.Splat0.clear();
		outStamp.Splat1.clear();
	}

	for (uint32 sz = 0; sz < outStamp.Height; ++sz)
	{
		for (uint32 sx = 0; sx < outStamp.Width; ++sx)
		{
			const std::size_t srcIdx = static_cast<std::size_t>(minZ + sz) * axisCount + (minX + sx);
			const std::size_t dstIdx = static_cast<std::size_t>(sz) * outStamp.Width + sx;
			outStamp.HeightOffsets[dstIdx] = terrain.HeightData[srcIdx] - centerH;
			if (hasSplat)
			{
				for (uint32 c = 0; c < 4; ++c)
				{
					outStamp.Splat0[dstIdx * 4 + c] = terrain.SplatData[srcIdx * 4 + c];
					outStamp.Splat1[dstIdx * 4 + c] = terrain.SplatDataExtra[srcIdx * 4 + c];
				}
			}
		}
	}
	return outStamp.IsValid();
}

namespace
{
	using namespace Engine;

	// 브러시 핵심이 읽고 쓰는 정점 격자(R2-2). 단일 지형은 지형 데이터 전체를, 랜드스케이프는 TerrainRegionBuffer를 가리킨다.
	// 로컬 공간에서 정점 (x, z)의 위치는 ((x / Resolution - 0.5)·Width, (z / Resolution - 0.5)·Length)다.
	// 단일 지형은 범위가 [0, Resolution]이고 모든 정점이 있으므로 기존 단일 지형 계산과 같은 값을 낸다.
	struct BrushGrid
	{
		f32 Width = 0.0f;
		f32 Length = 0.0f;
		f32 MaxHeight = 0.0f;
		uint32 Resolution = 0;
		int32 MinX = 0;
		int32 MinZ = 0;
		int32 MaxX = -1; // 포함
		int32 MaxZ = -1; // 포함
		f32* Heights = nullptr;
		uint8* Splat0 = nullptr;
		uint8* Splat1 = nullptr;
		uint8* Attributes = nullptr;
		f32* WaterHeights = nullptr;
		const uint8* Coverage = nullptr; // 없으면 모든 정점이 있다
		TerrainComponent* EditLayerTerrain = nullptr; // 활성 편집 레이어에 높이를 쓰는 단일 지형

		std::size_t SampleCount() const { return static_cast<std::size_t>(MaxX - MinX + 1) * static_cast<std::size_t>(MaxZ - MinZ + 1); }
		std::size_t Index(int32 x, int32 z) const { return static_cast<std::size_t>(z - MinZ) * static_cast<std::size_t>(MaxX - MinX + 1) + static_cast<std::size_t>(x - MinX); }
		bool Has(int32 x, int32 z) const { return x >= MinX && x <= MaxX && z >= MinZ && z <= MaxZ && (!Coverage || Coverage[Index(x, z)]); }
		f32 MinU() const { return static_cast<f32>(MinX) / static_cast<f32>(Resolution); }
		f32 MaxU() const { return static_cast<f32>(MaxX) / static_cast<f32>(Resolution); }
		f32 MinV() const { return static_cast<f32>(MinZ) / static_cast<f32>(Resolution); }
		f32 MaxV() const { return static_cast<f32>(MaxZ) / static_cast<f32>(Resolution); }
		// 정규화 좌표 u(0~1이 정점 0~Resolution)를 격자 범위 안의 정점 인덱스로 바꾼다.
		int32 FloorX(f32 u) const { return std::clamp(static_cast<int32>(std::floor(u * static_cast<f32>(Resolution))), MinX, MaxX); }
		int32 FloorZ(f32 v) const { return std::clamp(static_cast<int32>(std::floor(v * static_cast<f32>(Resolution))), MinZ, MaxZ); }
		int32 CeilX(f32 u) const { return std::clamp(static_cast<int32>(std::ceil(u * static_cast<f32>(Resolution))), MinX, MaxX); }
		int32 CeilZ(f32 v) const { return std::clamp(static_cast<int32>(std::ceil(v * static_cast<f32>(Resolution))), MinZ, MaxZ); }
	};

	// 끝 좌표를 포함하지 않는 수정 범위.
	struct GridRect
	{
		int32 MinX, MinZ, MaxX, MaxZ;
	};

	void IncludeRect(std::optional<GridRect>& rect, int32 minX, int32 minZ, int32 maxX, int32 maxZ)
	{
		if (!rect) { rect = GridRect{ minX, minZ, maxX, maxZ }; return; }
		rect->MinX = (std::min)(rect->MinX, minX);
		rect->MinZ = (std::min)(rect->MinZ, minZ);
		rect->MaxX = (std::max)(rect->MaxX, maxX);
		rect->MaxZ = (std::max)(rect->MaxZ, maxZ);
	}

	PixelRect ToPixelRect(const GridRect& rect)
	{
		return PixelRect{ static_cast<uint32>(rect.MinX), static_cast<uint32>(rect.MinZ), static_cast<uint32>(rect.MaxX), static_cast<uint32>(rect.MaxZ) };
	}

	BrushGrid MakeTerrainGrid(TerrainComponent& terrain)
	{
		BrushGrid grid;
		uint32 axisCount = 0;
		std::size_t sampleCount = 0;
		if (!TryGetHeightmapSize(terrain.Resolution, axisCount, sampleCount)) return grid;
		grid.Width = terrain.Width;
		grid.Length = terrain.Length;
		grid.MaxHeight = terrain.MaxHeight;
		grid.Resolution = terrain.Resolution;
		grid.MaxX = static_cast<int32>(terrain.Resolution);
		grid.MaxZ = static_cast<int32>(terrain.Resolution);
		if (terrain.HeightData.size() == sampleCount) grid.Heights = terrain.HeightData.data();
		if (terrain.SplatData.size() == sampleCount * 4) grid.Splat0 = terrain.SplatData.data();
		if (terrain.SplatDataExtra.size() == sampleCount * 4) grid.Splat1 = terrain.SplatDataExtra.data();
		if (terrain.AttributeData.size() == sampleCount) grid.Attributes = terrain.AttributeData.data();
		if (terrain.WaterHeightData.size() == sampleCount) grid.WaterHeights = terrain.WaterHeightData.data();
		return grid;
	}

	BrushGrid MakeRegionGrid(TerrainRegionBuffer& region)
	{
		BrushGrid grid;
		const std::size_t count = static_cast<std::size_t>(region.Width) * region.Height;
		if (count == 0 || region.Resolution == 0 || region.Coverage.size() != count) return grid;
		grid.Width = region.TileWidth;
		grid.Length = region.TileLength;
		grid.MaxHeight = region.MaxHeight;
		grid.Resolution = region.Resolution;
		grid.MinX = region.MinX;
		grid.MinZ = region.MinZ;
		grid.MaxX = region.MinX + static_cast<int32>(region.Width) - 1;
		grid.MaxZ = region.MinZ + static_cast<int32>(region.Height) - 1;
		grid.Coverage = region.Coverage.data();
		if (region.Heights.size() == count) grid.Heights = region.Heights.data();
		if (region.Splat0.size() == count * 4) grid.Splat0 = region.Splat0.data();
		if (region.Splat1.size() == count * 4) grid.Splat1 = region.Splat1.data();
		if (region.Attributes.size() == count) grid.Attributes = region.Attributes.data();
		if (region.WaterHeights.size() == count) grid.WaterHeights = region.WaterHeights.data();
		return grid;
	}

	// 정점의 경사(도). 격자 끝이나 빈 이웃은 자기 자신을 이웃으로 쓴다.
	float GridSlopeDeg(const BrushGrid& grid, int32 x, int32 z)
	{
		const int32 xL = x > grid.MinX && grid.Has(x - 1, z) ? x - 1 : x;
		const int32 xR = x < grid.MaxX && grid.Has(x + 1, z) ? x + 1 : x;
		const int32 zD = z > grid.MinZ && grid.Has(x, z - 1) ? z - 1 : z;
		const int32 zU = z < grid.MaxZ && grid.Has(x, z + 1) ? z + 1 : z;
		const float stepX = grid.Width / static_cast<float>(grid.Resolution);
		const float stepZ = grid.Length / static_cast<float>(grid.Resolution);
		const float hL = grid.Heights[grid.Index(xL, z)] * grid.MaxHeight;
		const float hR = grid.Heights[grid.Index(xR, z)] * grid.MaxHeight;
		const float hD = grid.Heights[grid.Index(x, zD)] * grid.MaxHeight;
		const float hU = grid.Heights[grid.Index(x, zU)] * grid.MaxHeight;
		const float dx = static_cast<float>((std::max)(1, xR - xL)) * stepX;
		const float dz = static_cast<float>((std::max)(1, zU - zD)) * stepZ;
		const float sx = (hR - hL) / dx;
		const float sz = (hU - hD) / dz;
		const float ny = 1.0f / std::sqrt(1.0f + sx * sx + sz * sz);
		return glm::degrees(std::acos(std::clamp(ny, 0.0f, 1.0f)));
	}

	// 브러시 반경 안의 정점을 돈다. visit(index, falloffFactor 0~1, x, z)가 값을 바꿨으면 true를 돌려준다.
	template <typename Visit>
	bool ForEachGridBrushVertex(const BrushGrid& grid, const glm::vec3& local, float radius, float falloff, Visit&& visit, std::optional<GridRect>& dirty)
	{
		if (!(radius > 0.0f) || grid.Resolution == 0 || !(grid.Width > 0.0f) || !(grid.Length > 0.0f)) return false;
		if (!std::isfinite(local.x) || !std::isfinite(local.z)) return false;
		const float halfW = grid.Width * 0.5f;
		const float halfL = grid.Length * 0.5f;
		const float stepX = grid.Width / static_cast<float>(grid.Resolution);
		const float stepZ = grid.Length / static_cast<float>(grid.Resolution);
		const int32 minX = std::clamp(static_cast<int32>(std::floor((local.x + halfW - radius) / stepX)), grid.MinX, grid.MaxX);
		const int32 maxX = std::clamp(static_cast<int32>(std::ceil((local.x + halfW + radius) / stepX)), grid.MinX, grid.MaxX);
		const int32 minZ = std::clamp(static_cast<int32>(std::floor((local.z + halfL - radius) / stepZ)), grid.MinZ, grid.MaxZ);
		const int32 maxZ = std::clamp(static_cast<int32>(std::ceil((local.z + halfL + radius) / stepZ)), grid.MinZ, grid.MaxZ);

		bool modified = false;
		for (int32 z = minZ; z <= maxZ; ++z)
		{
			for (int32 x = minX; x <= maxX; ++x)
			{
				if (!grid.Has(x, z)) continue;
				const float dx = static_cast<float>(x) * stepX - halfW - local.x;
				const float dz = static_cast<float>(z) * stepZ - halfL - local.z;
				const float dist = std::sqrt(dx * dx + dz * dz);
				if (dist > radius) continue;
				const float factor = std::pow(std::clamp(1.0f - dist / radius, 0.0f, 1.0f), std::max(0.01f, falloff));
				if (visit(grid.Index(x, z), factor, x, z))
				{
					modified = true;
					IncludeRect(dirty, x, z, x + 1, z + 1);
				}
			}
		}
		return modified;
	}

	// 높이 브러시 핵심. centers는 격자 로컬 위치다. 바뀐 중심마다 그 브러시 범위를 dirty에 더한다.
	bool BrushHeights(const BrushGrid& grid, const vec3* centers, uint32 centerCount, const TerrainBrushParams& params, float dt, std::optional<GridRect>& dirty)
	{
		if (!grid.Heights || grid.MaxHeight <= 0.0001f || params.Radius <= 0.0001f) return false;
		const float halfWidth = grid.Width * 0.5f;
		const float halfLength = grid.Length * 0.5f;

		// L7-1: 결정적 스탬프 지터(스케일·회전)
		const uint32 dabHash = (params.NoiseSeed * 2654435761u) ^ (params.DabIndex * 2246822519u + 374761393u);
		const f32 rand0 = static_cast<f32>(dabHash & 0xFFFFu) / 65535.0f;
		const f32 rand1 = static_cast<f32>((dabHash >> 16) & 0xFFFFu) / 65535.0f;
		const f32 scaleJitterFactor = 1.0f + (rand0 * 2.0f - 1.0f) * std::clamp(params.ScaleJitter, 0.0f, 0.75f);
		const f32 radius = (std::max)(0.05f, params.Radius * scaleJitterFactor);
		const f32 baseRotRad = glm::radians(params.StampRotationDeg) + (params.FollowStrokeDirection ? params.StrokeAngleRad : 0.0f)
			+ glm::radians((rand1 * 2.0f - 1.0f) * params.RotationJitterDeg);
		const f32 cosRot = std::cos(-baseRotRad);
		const f32 sinRot = std::sin(-baseRotRad);
		const bool hasAlphaStamp = params.AlphaStamp && params.AlphaStamp->IsValid();

		const std::size_t sampleCount = grid.SampleCount();
		bool modified = false;
		const float invMaxHeight = 1.0f / grid.MaxHeight;
		const float heightDelta = (params.Strength * dt) * invMaxHeight;
		const float resolution = static_cast<float>(grid.Resolution);

		for (uint32 ci = 0; ci < centerCount; ++ci)
		{
			const vec3& localPos = centers[ci];
			const float uMin = glm::clamp((localPos.x - radius + halfWidth) / grid.Width, grid.MinU(), grid.MaxU());
			const float uMax = glm::clamp((localPos.x + radius + halfWidth) / grid.Width, grid.MinU(), grid.MaxU());
			const float vMin = glm::clamp((localPos.z - radius + halfLength) / grid.Length, grid.MinV(), grid.MaxV());
			const float vMax = glm::clamp((localPos.z + radius + halfLength) / grid.Length, grid.MinV(), grid.MaxV());
			const int32 minX = grid.FloorX(uMin);
			const int32 maxX = grid.CeilX(uMax);
			const int32 minZ = grid.FloorZ(vMin);
			const int32 maxZ = grid.CeilZ(vMax);

			// Clay 브러시용 영역 평균 높이 사전 계산
			f32 clayAvgHeight = 0.0f;
			if (params.Mode == ETerrainBrushMode::Clay)
			{
				f32 sumH = 0.0f;
				uint32 cnt = 0;
				for (int32 z = minZ; z <= maxZ; ++z)
				{
					const float vz = (static_cast<float>(z) / resolution - 0.5f) * grid.Length;
					const float dz = vz - localPos.z;
					for (int32 x = minX; x <= maxX; ++x)
					{
						if (!grid.Has(x, z)) continue;
						const float vx = (static_cast<float>(x) / resolution - 0.5f) * grid.Width;
						const float dx = vx - localPos.x;
						if (dx * dx + dz * dz <= radius * radius)
						{
							sumH += grid.Heights[grid.Index(x, z)];
							++cnt;
						}
					}
				}
				clayAvgHeight = (cnt > 0) ? (sumH / static_cast<f32>(cnt)) : 0.0f;
			}

			// Pinch / Erode 안정성을 위해 영역 스냅샷 유지
			const bool needSnapshot = (params.Mode == ETerrainBrushMode::Pinch || params.Mode == ETerrainBrushMode::Erode);
			const std::size_t snapW = static_cast<std::size_t>(maxX - minX + 1);
			const std::size_t snapH = static_cast<std::size_t>(maxZ - minZ + 1);
			std::vector<f32> snapshot;
			if (needSnapshot)
			{
				snapshot.resize(snapW * snapH);
				for (int32 z = minZ; z <= maxZ; ++z)
					for (int32 x = minX; x <= maxX; ++x)
						snapshot[static_cast<std::size_t>(z - minZ) * snapW + static_cast<std::size_t>(x - minX)] = grid.Heights[grid.Index(x, z)];
			}
			const auto readSnap = [&](int32 nx, int32 nz) -> f32
				{
					if (nx >= minX && nx <= maxX && nz >= minZ && nz <= maxZ)
						return snapshot[static_cast<std::size_t>(nz - minZ) * snapW + static_cast<std::size_t>(nx - minX)];
					return grid.Heights[grid.Index(nx, nz)];
				};

			bool centerModified = false;
			for (int32 z = minZ; z <= maxZ; ++z)
			{
				const float vz = (static_cast<float>(z) / resolution - 0.5f) * grid.Length;
				const float dz = vz - localPos.z;
				for (int32 x = minX; x <= maxX; ++x)
				{
					if (!grid.Has(x, z)) continue;
					const float vx = (static_cast<float>(x) / resolution - 0.5f) * grid.Width;
					const float dx = vx - localPos.x;
					const float dist = std::sqrt(dx * dx + dz * dz);
					if (dist > radius) continue;

					float weight = TerrainUtility::EvaluateFalloff(dist / radius, params.Falloff, params.FalloffCurve);
					if (hasAlphaStamp)
					{
						const f32 rx = (dx * cosRot - dz * sinRot) / radius;
						const f32 rz = (dx * sinRot + dz * cosRot) / radius;
						weight *= TerrainUtility::SampleAlphaStamp(*params.AlphaStamp, rx * 0.5f + 0.5f, rz * 0.5f + 0.5f);
					}
					if (weight <= 1e-5f) continue;

					const std::size_t index = grid.Index(x, z);
					const float oldHeight = grid.Heights[index];
					float currentHeight = oldHeight;
					switch (params.Mode)
					{
					case ETerrainBrushMode::Raise:
						currentHeight += heightDelta * weight;
						break;
					case ETerrainBrushMode::Lower:
						currentHeight -= heightDelta * weight;
						break;
					case ETerrainBrushMode::Flatten:
					{
						const float targetNorm = glm::clamp(params.TargetHeight * invMaxHeight, 0.0f, 1.0f);
						currentHeight = glm::mix(currentHeight, targetNorm, glm::clamp(params.Strength * dt * weight, 0.0f, 1.0f));
						break;
					}
					case ETerrainBrushMode::Smooth:
					{
						float sum = 0.0f;
						int count = 0;
						if (x > grid.MinX && grid.Has(x - 1, z)) { sum += grid.Heights[grid.Index(x - 1, z)]; ++count; }
						if (x < grid.MaxX && grid.Has(x + 1, z)) { sum += grid.Heights[grid.Index(x + 1, z)]; ++count; }
						if (z > grid.MinZ && grid.Has(x, z - 1)) { sum += grid.Heights[grid.Index(x, z - 1)]; ++count; }
						if (z < grid.MaxZ && grid.Has(x, z + 1)) { sum += grid.Heights[grid.Index(x, z + 1)]; ++count; }
						const float avg = (count > 0) ? (sum / static_cast<float>(count)) : currentHeight;
						currentHeight = glm::mix(currentHeight, avg, glm::clamp(params.Strength * dt * weight, 0.0f, 1.0f));
						break;
					}
					case ETerrainBrushMode::Noise:
					{
						const float scale = std::clamp(params.NoiseScale, 0.001f, 4.0f);
						const float n = SampleValueNoise2D(vx * scale, vz * scale, params.NoiseSeed) * 2.0f - 1.0f;
						currentHeight += heightDelta * weight * n;
						break;
					}
					case ETerrainBrushMode::Terrace:
					{
						const float steps = (std::max)(1.0f, params.TerraceSteps);
						// 단 안의 위치 f(0~1)를 가운데 폭 riser만큼 smoothstep으로 넘긴다. 폭 0(날카로움 1)은 예전 반올림과 같다.
						// 목표는 스트로크 시작 높이로 정한다. 지금 높이로 정하면 반복할수록 단 바닥·꼭대기(smoothstep 고정점)로 갈라져 날카로워진다.
						float source = currentHeight;
						if (params.StrokeStartHeight && *params.StrokeStartHeight)
						{
							float start = 0.0f;
							if ((*params.StrokeStartHeight)(x, z, start)) source = start;
						}
						const float riser = 1.0f - std::clamp(params.TerraceSharpness, 0.0f, 1.0f);
						const float level = source * steps;
						const float base = std::floor(level);
						const float snapped = riser <= 1.0e-4f ? std::round(level) / steps
							: (base + glm::smoothstep(0.5f - riser * 0.5f, 0.5f + riser * 0.5f, level - base)) / steps;
						currentHeight = glm::mix(currentHeight, snapped, glm::clamp(params.Strength * dt * weight, 0.0f, 1.0f));
						break;
					}
					case ETerrainBrushMode::Erode:
					{
						// 국소 침식: 급경사·돌출부를 깎아 낮추고 완만한 저지대로 퇴적
						f32 minNbr = oldHeight;
						f32 sumNbr = 0.0f;
						int cnt = 0;
						if (x > grid.MinX && grid.Has(x - 1, z)) { const f32 nh = readSnap(x - 1, z); minNbr = (std::min)(minNbr, nh); sumNbr += nh; ++cnt; }
						if (x < grid.MaxX && grid.Has(x + 1, z)) { const f32 nh = readSnap(x + 1, z); minNbr = (std::min)(minNbr, nh); sumNbr += nh; ++cnt; }
						if (z > grid.MinZ && grid.Has(x, z - 1)) { const f32 nh = readSnap(x, z - 1); minNbr = (std::min)(minNbr, nh); sumNbr += nh; ++cnt; }
						if (z < grid.MaxZ && grid.Has(x, z + 1)) { const f32 nh = readSnap(x, z + 1); minNbr = (std::min)(minNbr, nh); sumNbr += nh; ++cnt; }
						const f32 avgNbr = cnt > 0 ? sumNbr / static_cast<f32>(cnt) : oldHeight;
						const f32 slopeDrop = (std::max)(0.0f, oldHeight - minNbr);
						const f32 blend = glm::clamp(params.Strength * dt * weight * 0.5f, 0.0f, 1.0f);
						currentHeight = glm::mix(oldHeight, avgNbr, blend * 0.6f) - slopeDrop * blend * 0.45f;
						break;
					}
					case ETerrainBrushMode::Pinch:
					{
						// 핀치: 브러시 중심 쪽으로 지형 윤곽을 모아 능선을 날카롭게 만든다. 빈 정점은 현재 높이로 대신한다.
						const f32 pull = glm::clamp(params.Strength * dt * weight * 0.12f, 0.0f, 0.45f);
						const f32 sampleX = vx + dx * pull;
						const f32 sampleZ = vz + dz * pull;
						const f32 su = glm::clamp((sampleX + halfWidth) / grid.Width, grid.MinU(), grid.MaxU()) * resolution;
						const f32 sv = glm::clamp((sampleZ + halfLength) / grid.Length, grid.MinV(), grid.MaxV()) * resolution;
						const int32 sx0 = std::clamp(static_cast<int32>(std::floor(su)), grid.MinX, grid.MaxX);
						const int32 sz0 = std::clamp(static_cast<int32>(std::floor(sv)), grid.MinZ, grid.MaxZ);
						const int32 sx1 = (std::min)(sx0 + 1, grid.MaxX);
						const int32 sz1 = (std::min)(sz0 + 1, grid.MaxZ);
						const f32 tx = su - static_cast<f32>(sx0);
						const f32 tz = sv - static_cast<f32>(sz0);
						const auto readPinch = [&](int32 nx, int32 nz) { return grid.Has(nx, nz) ? readSnap(nx, nz) : oldHeight; };
						const f32 h0 = readPinch(sx0, sz0) * (1.0f - tx) + readPinch(sx1, sz0) * tx;
						const f32 h1 = readPinch(sx0, sz1) * (1.0f - tx) + readPinch(sx1, sz1) * tx;
						currentHeight = h0 * (1.0f - tz) + h1 * tz;
						break;
					}
					case ETerrainBrushMode::Clay:
					{
						// 클레이: 영역 평균 높이 위로 평탄하게 살을 쌓아 올린다.
						const f32 targetH = glm::clamp(clayAvgHeight + heightDelta * 0.65f, 0.0f, 1.0f);
						currentHeight = glm::mix(oldHeight, targetH, glm::clamp(weight * 0.65f, 0.0f, 1.0f));
						break;
					}
					case ETerrainBrushMode::Ramp:
						break;
					}
					currentHeight = glm::clamp(currentHeight, 0.0f, 1.0f);
					const f32 appliedDelta = currentHeight - oldHeight;
					if (std::abs(appliedDelta) > 0.00001f)
					{
						if (grid.EditLayerTerrain)
						{
							auto& terrain = *grid.EditLayerTerrain;
							auto& activeLayer = terrain.EditLayers[static_cast<std::size_t>(terrain.ActiveEditLayerIndex)];
							const f32 invW = (std::abs(activeLayer.Weight) > 1e-4f) ? (1.0f / activeLayer.Weight) : 1.0f;
							activeLayer.HeightDelta[index] += appliedDelta * invW;
							f32 composed = terrain.BaseHeightData[index];
							for (const auto& layer : terrain.EditLayers)
							{
								if (layer.Visible && layer.HeightDelta.size() == sampleCount)
									composed += layer.HeightDelta[index] * layer.Weight;
							}
							grid.Heights[index] = std::clamp(composed, 0.0f, 1.0f);
						}
						else
						{
							grid.Heights[index] = currentHeight;
						}
						centerModified = true;
					}
				}
			}

			if (centerModified)
			{
				IncludeRect(dirty, minX, minZ, maxX + 1, maxZ + 1);
				modified = true;
			}
		}
		return modified;
	}

	// 두 로컬 점 사이를 경사로로 깎거나 채운다. 편집 레이어를 거치지 않는다.
	bool RampHeights(const BrushGrid& grid, const vec3& localA, const vec3& localB, f32 radius, f32 falloff, std::optional<GridRect>& dirty)
	{
		if (!grid.Heights || grid.MaxHeight <= 0.0001f || radius <= 0.0001f) return false;
		const vec2 segXZ(localB.x - localA.x, localB.z - localA.z);
		const f32 segLenSq = glm::dot(segXZ, segXZ);
		if (segLenSq < 1e-6f) return false;

		const f32 halfW = grid.Width * 0.5f;
		const f32 halfL = grid.Length * 0.5f;
		const f32 invMaxHeight = 1.0f / grid.MaxHeight;
		const f32 hA = std::clamp(localA.y * invMaxHeight, 0.0f, 1.0f);
		const f32 hB = std::clamp(localB.y * invMaxHeight, 0.0f, 1.0f);
		const f32 resolution = static_cast<f32>(grid.Resolution);

		const f32 minLocalX = (std::min)(localA.x, localB.x) - radius;
		const f32 maxLocalX = (std::max)(localA.x, localB.x) + radius;
		const f32 minLocalZ = (std::min)(localA.z, localB.z) - radius;
		const f32 maxLocalZ = (std::max)(localA.z, localB.z) + radius;

		const int32 minX = grid.FloorX(glm::clamp((minLocalX + halfW) / grid.Width, grid.MinU(), grid.MaxU()));
		const int32 maxX = grid.CeilX(glm::clamp((maxLocalX + halfW) / grid.Width, grid.MinU(), grid.MaxU()));
		const int32 minZ = grid.FloorZ(glm::clamp((minLocalZ + halfL) / grid.Length, grid.MinV(), grid.MaxV()));
		const int32 maxZ = grid.CeilZ(glm::clamp((maxLocalZ + halfL) / grid.Length, grid.MinV(), grid.MaxV()));

		bool modified = false;
		const f32 falloffExp = (std::max)(0.05f, falloff);
		for (int32 z = minZ; z <= maxZ; ++z)
		{
			const f32 vz = (static_cast<f32>(z) / resolution - 0.5f) * grid.Length;
			for (int32 x = minX; x <= maxX; ++x)
			{
				if (!grid.Has(x, z)) continue;
				const f32 vx = (static_cast<f32>(x) / resolution - 0.5f) * grid.Width;
				const vec2 ap(vx - localA.x, vz - localA.z);
				const f32 t = std::clamp(glm::dot(ap, segXZ) / segLenSq, 0.0f, 1.0f);
				const vec2 closest = vec2(localA.x, localA.z) + segXZ * t;
				const f32 dist = glm::length(vec2(vx, vz) - closest);
				if (dist > radius) continue;

				const f32 w = std::pow(std::clamp(1.0f - dist / radius, 0.0f, 1.0f), falloffExp);
				const f32 targetH = glm::mix(hA, hB, t);
				const std::size_t idx = grid.Index(x, z);
				const f32 nextH = std::clamp(glm::mix(grid.Heights[idx], targetH, w), 0.0f, 1.0f);
				if (std::abs(nextH - grid.Heights[idx]) > 1e-5f)
				{
					grid.Heights[idx] = nextH;
					modified = true;
				}
			}
		}

		if (modified) IncludeRect(dirty, minX, minZ, maxX + 1, maxZ + 1);
		return modified;
	}

	// 스플랫 페인트 핵심. locals는 격자 로컬 위치이며 위치마다 바뀐 정점 범위를 dirty에 더한다.
	bool PaintSplat(const BrushGrid& grid, const vec3* locals, uint32 localCount, uint32 targetLayer, f32 radius, f32 intensity, f32 falloff,
		const TerrainPaintMask& mask, std::optional<GridRect>& dirty)
	{
		if (!(intensity > 0.0f) || targetLayer >= TerrainComponent::MaxLayers || !grid.Splat0 || !grid.Splat1) return false;
		bool anyModified = false;
		for (uint32 hi = 0; hi < localCount; ++hi)
		{
			anyModified |= ForEachGridBrushVertex(grid, locals[hi], radius, falloff, [&](std::size_t index, float factor, int32 x, int32 z)
				{
					if (grid.Heights && (mask.UseHeightMask || mask.UseSlopeMask))
					{
						if (mask.UseHeightMask)
						{
							const f32 h = grid.Heights[index];
							if (h < mask.MinHeight || h > mask.MaxHeight) return false;
						}
						if (mask.UseSlopeMask)
						{
							const f32 slopeDeg = GridSlopeDeg(grid, x, z);
							if (slopeDeg < mask.MinSlopeDeg || slopeDeg > mask.MaxSlopeDeg) return false;
						}
					}

					uint8* planes[2] = { grid.Splat0 + index * 4, grid.Splat1 + index * 4 };
					float weights[TerrainComponent::MaxLayers];
					for (uint32 layer = 0; layer < TerrainComponent::MaxLayers; ++layer)
						weights[layer] = static_cast<float>(planes[layer / 4][layer % 4]);

					weights[targetLayer] = std::clamp(weights[targetLayer] + intensity * factor * 255.0f, 0.0f, 255.0f);
					float sum = 0.0f;
					for (const float weight : weights) sum += weight;
					if (!(sum > 0.0f)) return false;

					bool changed = false;
					for (uint32 layer = 0; layer < TerrainComponent::MaxLayers; ++layer)
					{
						const auto value = static_cast<uint8>(std::lround(std::clamp(weights[layer] / sum * 255.0f, 0.0f, 255.0f)));
						uint8& stored = planes[layer / 4][layer % 4];
						changed |= stored != value;
						stored = value;
					}
					return changed;
				}, dirty);
		}
		return anyModified;
	}

	bool PaintAttribute(const BrushGrid& grid, const vec3& local, uint8 attribute, f32 radius, std::optional<GridRect>& dirty)
	{
		if (!grid.Attributes) return false;
		return ForEachGridBrushVertex(grid, local, radius, 1.0f, [&](std::size_t index, float, int32, int32)
			{
				if (grid.Attributes[index] == attribute) return false;
				grid.Attributes[index] = attribute;
				return true;
			}, dirty);
	}

	bool PaintWater(const BrushGrid& grid, const vec3& local, ETerrainWaterBrushMode mode, f32 radius, f32 strength, f32 falloff, f32 dt, std::optional<GridRect>& attrDirty)
	{
		if (!grid.Heights || !grid.WaterHeights || grid.MaxHeight <= 0.0f) return false;
		const f32 halfW = grid.Width * 0.5f;
		const f32 halfL = grid.Length * 0.5f;
		const f32 res = static_cast<f32>(grid.Resolution);
		const int32 cx = std::clamp(static_cast<int32>(std::lround(glm::clamp((local.x + halfW) / grid.Width, grid.MinU(), grid.MaxU()) * res)), grid.MinX, grid.MaxX);
		const int32 cz = std::clamp(static_cast<int32>(std::lround(glm::clamp((local.z + halfL) / grid.Length, grid.MinV(), grid.MaxV()) * res)), grid.MinZ, grid.MaxZ);
		if (!grid.Has(cx, cz)) return false;
		const std::size_t cIdx = grid.Index(cx, cz);

		const f32 step = (std::max)(0.0f, strength) * (std::max)(0.0f, dt) / grid.MaxHeight;
		const f32 centerTerrain = grid.Heights[cIdx];
		const f32 centerWater = grid.WaterHeights[cIdx];
		const bool centerWet = centerWater > centerTerrain + 1e-4f;
		f32 level = 0.0f;
		if (mode == ETerrainWaterBrushMode::RaiseWater)
			level = std::clamp((centerWet ? centerWater : centerTerrain + 0.25f / grid.MaxHeight) + step, 0.0f, 1.0f);
		else if (mode == ETerrainWaterBrushMode::LowerWater)
		{
			if (!centerWet) return false;
			level = centerWater - step;
		}
		else if (mode == ETerrainWaterBrushMode::FlattenWater)
			level = centerWet ? centerWater : std::clamp(centerTerrain + 0.5f / grid.MaxHeight, 0.0f, 1.0f);

		bool anyWaterChanged = false;
		const uint8 waterAttr = static_cast<uint8>(ETerrainAttribute::Water);
		const uint8 noneAttr = static_cast<uint8>(ETerrainAttribute::None);
		const uint8 holeAttr = static_cast<uint8>(ETerrainAttribute::Hole);
		const uint8 blockedAttr = static_cast<uint8>(ETerrainAttribute::Blocked);

		// 정점 수위를 쓰고 물 속성을 맞춘다(Hole·Blocked 보존). 속성이 바뀌었으면 true.
		const auto setWater = [&](std::size_t index, f32 newWater)
			{
				const f32 terrainH = grid.Heights[index];
				bool attrChanged = false;
				if (grid.Attributes)
				{
					const uint8 curAttr = grid.Attributes[index];
					if (newWater > terrainH + 1e-4f)
					{
						if (curAttr != holeAttr && curAttr != blockedAttr && curAttr != waterAttr)
						{
							grid.Attributes[index] = waterAttr;
							attrChanged = true;
						}
					}
					else if (curAttr == waterAttr)
					{
						grid.Attributes[index] = noneAttr;
						attrChanged = true;
					}
				}
				if (std::memcmp(&grid.WaterHeights[index], &newWater, sizeof(f32)) != 0)
				{
					grid.WaterHeights[index] = newWater;
					anyWaterChanged = true;
				}
				return attrChanged;
			};

		if (mode == ETerrainWaterBrushMode::EraseWater)
		{
			ForEachGridBrushVertex(grid, local, radius, falloff, [&](std::size_t index, float, int32, int32) { return setWater(index, -1.0f); }, attrDirty);
			return anyWaterChanged || attrDirty.has_value();
		}

		// 분지 채우기(R6c-1b): 클릭한 정점과 이어진 물, 그리고 수위보다 낮은 지형을 모두 수위 하나로 맞춘다.
		// 이어진 물 하나에 수위 하나라 계단이 생기지 않고, 물가는 지형과 수면이 만나는 선이 된다.
		// 수위보다 높은 지형의 물은 말린다(낮추기로 드러난 물가). 말린 정점에서는 물이 있는 이웃으로만 넘어간다.
		// 반경 제한은 마른 땅으로 번질 때만 건다. 이미 이어진 물은 반경 밖이어도 끝까지 따라가 같은 수위로 맞춘다(원 경계 계단 방지).
		// shortcut: 수위가 분지 테두리를 넘으면 브러시 반경 × WaterFillRadiusScale 원에서 멈춰 그 경계가 각지게 남는다, 넘침이 잦으면 경고를 띄운다.
		// shortcut: 랜드스케이프는 에디터가 모은 영역(같은 반경) 밖의 물을 보지 못해 영역 경계에 계단이 남을 수 있다, 생기면 이어진 물 범위만큼 영역을 넓힌다.
		const f32 stepX = grid.Width / res;
		const f32 stepZ = grid.Length / res;
		const f32 fillRadius = radius * TerrainUtility::WaterFillRadiusScale;
		const auto isWet = [&](std::size_t index) { return grid.WaterHeights[index] > grid.Heights[index] + 1e-4f; };
		std::vector<uint8> visited(grid.SampleCount(), 0u);
		std::vector<std::pair<int32, int32>> pending{ { cx, cz } };
		visited[cIdx] = 1u;
		while (!pending.empty())
		{
			const auto [x, z] = pending.back();
			pending.pop_back();
			const std::size_t index = grid.Index(x, z);
			const bool filled = grid.Heights[index] < level;
			if (setWater(index, filled ? level : -1.0f))
				IncludeRect(attrDirty, x, z, x + 1, z + 1);
			const std::pair<int32, int32> neighbors[4] = { { x - 1, z }, { x + 1, z }, { x, z - 1 }, { x, z + 1 } };
			for (const auto& [nx, nz] : neighbors)
			{
				if (!grid.Has(nx, nz)) continue;
				const std::size_t next = grid.Index(nx, nz);
				if (visited[next]) continue;
				if (!isWet(next))
				{
					if (!filled || !(grid.Heights[next] < level)) continue;
					const f32 dx = static_cast<f32>(nx) * stepX - halfW - local.x;
					const f32 dz = static_cast<f32>(nz) * stepZ - halfL - local.z;
					if (dx * dx + dz * dz > fillRadius * fillRadius) continue;
				}
				visited[next] = 1u;
				pending.push_back({ nx, nz });
			}
		}
		return anyWaterChanged || attrDirty.has_value();
	}

	// 복사한 영역 스탬프를 로컬 중심에 붙인다. 높이는 중심 높이 기준 상대값으로 붙이며 편집 레이어를 거치지 않는다.
	bool PasteStamp(const BrushGrid& grid, const vec3& localPos, const TerrainRegionStamp& stamp, f32 strength, f32 falloff, bool pasteSplat,
		std::optional<GridRect>& heightDirty, std::optional<GridRect>& splatDirty)
	{
		if (!stamp.IsValid() || !grid.Heights || strength <= 0.0f) return false;
		const f32 halfW = grid.Width * 0.5f;
		const f32 halfL = grid.Length * 0.5f;
		const f32 resolution = static_cast<f32>(grid.Resolution);
		const f32 radius = (std::max)(0.01f, stamp.Radius);
		const int32 minX = grid.FloorX(glm::clamp((localPos.x - radius + halfW) / grid.Width, grid.MinU(), grid.MaxU()));
		const int32 maxX = grid.CeilX(glm::clamp((localPos.x + radius + halfW) / grid.Width, grid.MinU(), grid.MaxU()));
		const int32 minZ = grid.FloorZ(glm::clamp((localPos.z - radius + halfL) / grid.Length, grid.MinV(), grid.MaxV()));
		const int32 maxZ = grid.CeilZ(glm::clamp((localPos.z + radius + halfL) / grid.Length, grid.MinV(), grid.MaxV()));

		const int32 cx = std::clamp(static_cast<int32>(std::lround(glm::clamp((localPos.x + halfW) / grid.Width, grid.MinU(), grid.MaxU()) * resolution)), grid.MinX, grid.MaxX);
		const int32 cz = std::clamp(static_cast<int32>(std::lround(glm::clamp((localPos.z + halfL) / grid.Length, grid.MinV(), grid.MaxV()) * resolution)), grid.MinZ, grid.MaxZ);
		if (!grid.Has(cx, cz)) return false;
		const f32 dstCenterH = grid.Heights[grid.Index(cx, cz)];

		const bool doSplat = pasteSplat && stamp.HasSplat && grid.Splat0 && grid.Splat1;
		bool heightMod = false;
		bool splatMod = false;
		const f32 clampedStr = std::clamp(strength, 0.0f, 1.0f);

		for (int32 z = minZ; z <= maxZ; ++z)
		{
			const f32 vz = (static_cast<f32>(z) / resolution - 0.5f) * grid.Length;
			const f32 dz = vz - localPos.z;
			const f32 sv = (dz / (2.0f * radius)) + 0.5f;
			if (sv < 0.0f || sv > 1.0f) continue;
			const uint32 sz = (std::min)(static_cast<uint32>(sv * static_cast<f32>(stamp.Height - 1u)), stamp.Height - 1u);

			for (int32 x = minX; x <= maxX; ++x)
			{
				if (!grid.Has(x, z)) continue;
				const f32 vx = (static_cast<f32>(x) / resolution - 0.5f) * grid.Width;
				const f32 dx = vx - localPos.x;
				const f32 dist = std::sqrt(dx * dx + dz * dz);
				if (dist > radius) continue;
				const f32 su = (dx / (2.0f * radius)) + 0.5f;
				if (su < 0.0f || su > 1.0f) continue;
				const uint32 sx = (std::min)(static_cast<uint32>(su * static_cast<f32>(stamp.Width - 1u)), stamp.Width - 1u);

				const f32 w = TerrainUtility::EvaluateFalloff(dist / radius, falloff, ETerrainFalloffCurve::Smooth) * clampedStr;
				if (w <= 1e-5f) continue;

				const std::size_t srcIdx = static_cast<std::size_t>(sz) * stamp.Width + sx;
				const std::size_t dstIdx = grid.Index(x, z);
				const f32 targetH = std::clamp(dstCenterH + stamp.HeightOffsets[srcIdx], 0.0f, 1.0f);
				const f32 blendedH = std::clamp(glm::mix(grid.Heights[dstIdx], targetH, w), 0.0f, 1.0f);
				if (std::abs(blendedH - grid.Heights[dstIdx]) > 1e-5f)
				{
					grid.Heights[dstIdx] = blendedH;
					heightMod = true;
				}

				if (doSplat)
				{
					f32 weights[TerrainComponent::MaxLayers]{};
					f32 sum = 0.0f;
					for (uint32 c = 0; c < 4; ++c)
					{
						weights[c] = glm::mix(static_cast<f32>(grid.Splat0[dstIdx * 4 + c]), static_cast<f32>(stamp.Splat0[srcIdx * 4 + c]), w);
						weights[c + 4] = glm::mix(static_cast<f32>(grid.Splat1[dstIdx * 4 + c]), static_cast<f32>(stamp.Splat1[srcIdx * 4 + c]), w);
						sum += weights[c] + weights[c + 4];
					}
					if (sum > 0.0f)
					{
						for (uint32 c = 0; c < 4; ++c)
						{
							const uint8 v0 = static_cast<uint8>(std::lround(std::clamp(weights[c] / sum * 255.0f, 0.0f, 255.0f)));
							const uint8 v1 = static_cast<uint8>(std::lround(std::clamp(weights[c + 4] / sum * 255.0f, 0.0f, 255.0f)));
							splatMod |= (grid.Splat0[dstIdx * 4 + c] != v0) || (grid.Splat1[dstIdx * 4 + c] != v1);
							grid.Splat0[dstIdx * 4 + c] = v0;
							grid.Splat1[dstIdx * 4 + c] = v1;
						}
					}
				}
			}
		}

		if (heightMod) IncludeRect(heightDirty, minX, minZ, maxX + 1, maxZ + 1);
		if (splatMod) IncludeRect(splatDirty, minX, minZ, maxX + 1, maxZ + 1);
		return heightMod || splatMod;
	}
}

bool TerrainUtility::PasteTerrainRegion(TerrainComponent& terrain, const vec3& centerWorldPos, const glm::mat4& worldMatrix, const TerrainRegionStamp& stamp, f32 strength, f32 falloff, bool pasteSplat)
{
	uint32 axisCount = 0;
	std::size_t sampleCount = 0;
	if (!stamp.IsValid() || !TryGetHeightDataLayout(terrain, axisCount, sampleCount) || strength <= 0.0f)
		return false;

	const glm::mat4 invWorld = glm::inverse(worldMatrix);
	const vec3 localPos = vec3(invWorld * vec4(centerWorldPos, 1.0f));
	const f32 halfW = terrain.Width * 0.5f;
	const f32 halfL = terrain.Length * 0.5f;
	if (localPos.x < -halfW || localPos.x > halfW || localPos.z < -halfL || localPos.z > halfL)
		return false;

	if (pasteSplat && stamp.HasSplat) EnsureLayerData(terrain);
	std::optional<GridRect> heightDirty, splatDirty;
	const bool modified = PasteStamp(MakeTerrainGrid(terrain), localPos, stamp, strength, falloff, pasteSplat, heightDirty, splatDirty);
	if (heightDirty) { terrain.MarkHeightDirty(ToPixelRect(*heightDirty)); RebaseEditLayers(terrain); }
	if (splatDirty) terrain.MarkSplatDirty(ToPixelRect(*splatDirty));
	if (modified) terrain.IsDataDirty = true;
	return modified;
}

bool TerrainUtility::PasteTerrainRegion(TerrainRegionBuffer& region, const vec3& localPos, const TerrainRegionStamp& stamp, f32 strength, f32 falloff, bool pasteSplat)
{
	std::optional<GridRect> heightDirty, splatDirty;
	return PasteStamp(MakeRegionGrid(region), localPos, stamp, strength, falloff, pasteSplat, heightDirty, splatDirty);
}

bool TerrainUtility::ApplyBrush(TerrainComponent& terrain, const glm::vec3& hitWorldPos, const glm::mat4& worldMatrix, const TerrainBrushParams& params, float dt)
{
	uint32 vertexAxisCount = 0;
	std::size_t sampleCount = 0;
	if (!TryGetHeightDataLayout(terrain, vertexAxisCount, sampleCount) ||
		terrain.MaxHeight <= 0.0001f || params.Radius <= 0.0001f)
		return false;

	const glm::mat4 invWorld = glm::inverse(worldMatrix);
	const glm::vec3 baseLocalPos = glm::vec3(invWorld * glm::vec4(hitWorldPos, 1.0f));
	const float halfWidth = terrain.Width * 0.5f;
	const float halfLength = terrain.Length * 0.5f;
	if (baseLocalPos.x < -halfWidth || baseLocalPos.x > halfWidth || baseLocalPos.z < -halfLength || baseLocalPos.z > halfLength)
		return false;

	// L7-3: X/Z 대칭(Mirror) 중심점 목록 구성
	vec3 centers[4];
	uint32 centerCount = 0;
	centers[centerCount++] = baseLocalPos;
	if (params.MirrorX) centers[centerCount++] = vec3(-baseLocalPos.x, baseLocalPos.y, baseLocalPos.z);
	if (params.MirrorZ) centers[centerCount++] = vec3(baseLocalPos.x, baseLocalPos.y, -baseLocalPos.z);
	if (params.MirrorX && params.MirrorZ) centers[centerCount++] = vec3(-baseLocalPos.x, baseLocalPos.y, -baseLocalPos.z);

	const bool useEditLayer = terrain.ActiveEditLayerIndex >= 0
		&& static_cast<std::size_t>(terrain.ActiveEditLayerIndex) < terrain.EditLayers.size()
		&& terrain.BaseHeightData.size() == sampleCount
		&& terrain.EditLayers[static_cast<std::size_t>(terrain.ActiveEditLayerIndex)].HeightDelta.size() == sampleCount;

	BrushGrid grid = MakeTerrainGrid(terrain);
	if (useEditLayer) grid.EditLayerTerrain = &terrain;
	std::optional<GridRect> dirty;
	if (!BrushHeights(grid, centers, centerCount, params, dt, dirty)) return false;
	terrain.MarkHeightDirty(ToPixelRect(*dirty));
	terrain.IsDataDirty = true;
	return true;
}

bool TerrainUtility::ApplyBrush(TerrainRegionBuffer& region, const vec3& localPos, const TerrainBrushParams& params, float dt)
{
	std::optional<GridRect> dirty;
	return BrushHeights(MakeRegionGrid(region), &localPos, 1u, params, dt, dirty);
}

bool TerrainUtility::ApplyRamp(TerrainComponent& terrain, const vec3& startWorldPos, const vec3& endWorldPos, const glm::mat4& worldMatrix, f32 radius, f32 falloff)
{
	uint32 axisCount = 0;
	std::size_t sampleCount = 0;
	if (!TryGetHeightDataLayout(terrain, axisCount, sampleCount) ||
		terrain.MaxHeight <= 0.0001f || radius <= 0.0001f)
		return false;

	const glm::mat4 invWorld = glm::inverse(worldMatrix);
	const vec3 localA = vec3(invWorld * vec4(startWorldPos, 1.0f));
	const vec3 localB = vec3(invWorld * vec4(endWorldPos, 1.0f));
	std::optional<GridRect> dirty;
	if (!RampHeights(MakeTerrainGrid(terrain), localA, localB, radius, falloff, dirty)) return false;
	terrain.MarkHeightDirty(ToPixelRect(*dirty));
	terrain.IsDataDirty = true;
	RebaseEditLayers(terrain);
	return true;
}

bool TerrainUtility::ApplyRamp(TerrainRegionBuffer& region, const vec3& localStart, const vec3& localEnd, f32 radius, f32 falloff)
{
	std::optional<GridRect> dirty;
	return RampHeights(MakeRegionGrid(region), localStart, localEnd, radius, falloff, dirty);
}

bool TerrainUtility::GenerateProceduralHeightmap(TerrainComponent& terrain, const TerrainProceduralParams& params)
{
	uint32 axisCount = 0;
	std::size_t sampleCount = 0;
	if (!TryGetGridLayout(terrain.Resolution, axisCount, sampleCount))
		return false;

	const uint32 octaves = std::clamp(params.Octaves, 1u, 10u);
	const f32 baseFreq = std::clamp(params.Frequency, 0.1f, 64.0f);
	const f32 lacunarity = std::clamp(params.Lacunarity, 1.1f, 4.0f);
	const f32 persistence = std::clamp(params.Persistence, 0.1f, 0.95f);
	const f32 amplitudeScale = std::clamp(params.Amplitude, 0.0f, 1.0f);
	const f32 baseHeight = std::clamp(params.BaseHeight, 0.0f, 1.0f);

	std::vector<f32> heights(sampleCount);
	const f32 invRes = 1.0f / static_cast<f32>(terrain.Resolution);

	for (uint32 z = 0; z < axisCount; ++z)
	{
		const f32 v = static_cast<f32>(terrain.TileZ) + static_cast<f32>(z) * invRes;
		for (uint32 x = 0; x < axisCount; ++x)
		{
			const f32 u = static_cast<f32>(terrain.TileX) + static_cast<f32>(x) * invRes;
			f32 freq = baseFreq;
			f32 amp = 1.0f;
			f32 normSum = 0.0f;
			f32 accum = 0.0f;

			for (uint32 oct = 0; oct < octaves; ++oct)
			{
				const f32 n = SampleValueNoise2D(u * freq, v * freq, params.Seed + oct * 97u);
				f32 sample = n;
				if (params.Type == ETerrainNoiseType::Ridged)
					sample = 1.0f - std::abs(n * 2.0f - 1.0f);
				else if (params.Type == ETerrainNoiseType::Billow)
					sample = std::abs(n * 2.0f - 1.0f);
				accum += sample * amp;
				normSum += amp;
				freq *= lacunarity;
				amp *= persistence;
			}
			const f32 normalized = normSum > 0.0f ? (accum / normSum) : 0.0f;
			heights[static_cast<std::size_t>(z) * axisCount + x] = std::clamp(baseHeight + normalized * amplitudeScale, 0.0f, 1.0f);
		}
	}

	terrain.HeightData.swap(heights);
	terrain.MarkHeightDirty();
	terrain.IsDataDirty = true;
	RebaseEditLayers(terrain);
	return true;
}

bool TerrainUtility::ApplyThermalErosion(TerrainComponent& terrain, const TerrainErosionParams& params)
{
	uint32 axisCount = 0;
	std::size_t sampleCount = 0;
	if (!TryGetHeightDataLayout(terrain, axisCount, sampleCount) || terrain.MaxHeight <= 1e-4f)
		return false;

	const uint32 iterations = std::clamp(params.Iterations, 1u, 200u);
	const f32 cellSize = (std::min)(terrain.Width, terrain.Length) / static_cast<f32>(terrain.Resolution);
	const f32 talusNorm = (std::tan(glm::radians(std::clamp(params.TalusAngleDeg, 5.0f, 80.0f))) * cellSize) / terrain.MaxHeight;
	const f32 rate = std::clamp(params.ThermalRate, 0.05f, 0.5f);

	std::vector<f32> next = terrain.HeightData;
	static constexpr int32 ox[4] = { -1, 1, 0, 0 };
	static constexpr int32 oz[4] = { 0, 0, -1, 1 };

	bool modified = false;
	for (uint32 iter = 0; iter < iterations; ++iter)
	{
		for (uint32 z = 1; z + 1 < axisCount; ++z)
		{
			for (uint32 x = 1; x + 1 < axisCount; ++x)
			{
				const std::size_t idx = static_cast<std::size_t>(z) * axisCount + x;
				const f32 h = terrain.HeightData[idx];
				f32 maxDiff = 0.0f;
				f32 totalExcess = 0.0f;
				f32 diffs[4]{};
				for (int n = 0; n < 4; ++n)
				{
					const std::size_t nIdx = static_cast<std::size_t>(static_cast<int32>(z) + oz[n]) * axisCount + static_cast<std::size_t>(static_cast<int32>(x) + ox[n]);
					const f32 diff = h - terrain.HeightData[nIdx];
					if (diff > talusNorm)
					{
						diffs[n] = diff;
						totalExcess += diff;
						maxDiff = (std::max)(maxDiff, diff);
					}
				}
				if (totalExcess <= 0.0f) continue;

				const f32 moveTotal = rate * (maxDiff - talusNorm);
				next[idx] = std::clamp(next[idx] - moveTotal, 0.0f, 1.0f);
				for (int n = 0; n < 4; ++n)
				{
					if (diffs[n] <= 0.0f) continue;
					const std::size_t nIdx = static_cast<std::size_t>(static_cast<int32>(z) + oz[n]) * axisCount + static_cast<std::size_t>(static_cast<int32>(x) + ox[n]);
					next[nIdx] = std::clamp(next[nIdx] + moveTotal * (diffs[n] / totalExcess), 0.0f, 1.0f);
				}
				modified = true;
			}
		}
		terrain.HeightData = next;
	}

	if (modified)
	{
		terrain.MarkHeightDirty();
		terrain.IsDataDirty = true;
		RebaseEditLayers(terrain);
	}
	return modified;
}

bool TerrainUtility::ApplyHydraulicErosion(TerrainComponent& terrain, const TerrainErosionParams& params)
{
	uint32 axisCount = 0;
	std::size_t sampleCount = 0;
	if (!TryGetHeightDataLayout(terrain, axisCount, sampleCount) || axisCount < 3)
		return false;

	const uint32 droplets = std::clamp(params.Droplets, 100u, 100000u);
	const f32 erosionRate = std::clamp(params.ErosionRate, 0.01f, 1.0f);
	const f32 depositionRate = std::clamp(params.DepositionRate, 0.01f, 1.0f);
	const f32 evaporation = std::clamp(params.Evaporation, 0.001f, 0.5f);
	const uint32 maxSteps = 48u;

	uint32 rng = params.Seed ? params.Seed : 42u;
	const auto nextRand = [&rng]() -> f32
		{
			rng ^= rng << 13u;
			rng ^= rng >> 17u;
			rng ^= rng << 5u;
			return static_cast<f32>(rng & 0xFFFFFFu) / static_cast<f32>(0x1000000u);
		};

	bool modified = false;
	const f32 maxCoord = static_cast<f32>(axisCount - 2);
	for (uint32 d = 0; d < droplets; ++d)
	{
		f32 px = 1.0f + nextRand() * (maxCoord - 1.0f);
		f32 pz = 1.0f + nextRand() * (maxCoord - 1.0f);
		f32 dirX = 0.0f;
		f32 dirZ = 0.0f;
		f32 speed = 1.0f;
		f32 water = 1.0f;
		f32 sediment = 0.0f;

		for (uint32 step = 0; step < maxSteps; ++step)
		{
			const uint32 ix = static_cast<uint32>(px);
			const uint32 iz = static_cast<uint32>(pz);
			if (ix < 1u || ix >= axisCount - 1u || iz < 1u || iz >= axisCount - 1u) break;

			const f32 fx = px - static_cast<f32>(ix);
			const f32 fz = pz - static_cast<f32>(iz);
			const std::size_t i00 = static_cast<std::size_t>(iz) * axisCount + ix;
			const f32 h00 = terrain.HeightData[i00];
			const f32 h10 = terrain.HeightData[i00 + 1];
			const f32 h01 = terrain.HeightData[i00 + axisCount];
			const f32 h11 = terrain.HeightData[i00 + axisCount + 1];

			const f32 gradX = (h10 - h00) * (1.0f - fz) + (h11 - h01) * fz;
			const f32 gradZ = (h01 - h00) * (1.0f - fx) + (h11 - h10) * fx;
			const f32 hOld = (h00 * (1.0f - fx) + h10 * fx) * (1.0f - fz) + (h01 * (1.0f - fx) + h11 * fx) * fz;

			dirX = dirX * 0.25f - gradX * 0.75f;
			dirZ = dirZ * 0.25f - gradZ * 0.75f;
			const f32 len = std::sqrt(dirX * dirX + dirZ * dirZ);
			if (len < 1e-6f) break;
			dirX /= len;
			dirZ /= len;

			px += dirX;
			pz += dirZ;
			if (px < 1.0f || px >= maxCoord || pz < 1.0f || pz >= maxCoord) break;

			const uint32 nx = static_cast<uint32>(px);
			const uint32 nz = static_cast<uint32>(pz);
			const f32 nfx = px - static_cast<f32>(nx);
			const f32 nfz = pz - static_cast<f32>(nz);
			const std::size_t n00 = static_cast<std::size_t>(nz) * axisCount + nx;
			const f32 hNew = (terrain.HeightData[n00] * (1.0f - nfx) + terrain.HeightData[n00 + 1] * nfx) * (1.0f - nfz)
				+ (terrain.HeightData[n00 + axisCount] * (1.0f - nfx) + terrain.HeightData[n00 + axisCount + 1] * nfx) * nfz;

			const f32 deltaH = hNew - hOld;
			const f32 capacity = (std::max)(-deltaH * speed * water * 4.0f, 0.0005f);

			const auto addWeighted = [&](f32 delta)
				{
					const f32 w00 = (1.0f - fx) * (1.0f - fz);
					const f32 w10 = fx * (1.0f - fz);
					const f32 w01 = (1.0f - fx) * fz;
					const f32 w11 = fx * fz;
					terrain.HeightData[i00] = std::clamp(terrain.HeightData[i00] + delta * w00, 0.0f, 1.0f);
					terrain.HeightData[i00 + 1] = std::clamp(terrain.HeightData[i00 + 1] + delta * w10, 0.0f, 1.0f);
					terrain.HeightData[i00 + axisCount] = std::clamp(terrain.HeightData[i00 + axisCount] + delta * w01, 0.0f, 1.0f);
					terrain.HeightData[i00 + axisCount + 1] = std::clamp(terrain.HeightData[i00 + axisCount + 1] + delta * w11, 0.0f, 1.0f);
					modified = true;
				};

			if (sediment > capacity || deltaH > 0.0f)
			{
				const f32 amount = (deltaH > 0.0f) ? (std::min)(deltaH, sediment) : (sediment - capacity) * depositionRate;
				sediment -= amount;
				addWeighted(amount);
			}
			else
			{
				const f32 amount = (std::min)((capacity - sediment) * erosionRate, -deltaH);
				sediment += amount;
				addWeighted(-amount);
			}

			speed = std::sqrt((std::max)(0.01f, speed * speed - deltaH * 4.0f));
			water *= (1.0f - evaporation);
			if (water < 0.01f) break;
		}
	}

	if (modified)
	{
		terrain.MarkHeightDirty();
		terrain.IsDataDirty = true;
		RebaseEditLayers(terrain);
	}
	return modified;
}

namespace
{
	// SplineComponent 제어점을 지형 로컬 좌표 폴리라인으로 샘플링한다.
	bool SampleSplineToTerrainLocal(const Engine::SplineComponent& spline, const glm::mat4& splineWorldMatrix,
		const glm::mat4& terrainWorldMatrix, uint32 samplesPerSegment, std::vector<Engine::vec3>& outLocalPoints)
	{
		outLocalPoints.clear();
		if (!spline.IsValid() || spline.Points.size() < 2)
			return false;

		std::vector<Engine::vec3> controlPoints;
		controlPoints.reserve(spline.Points.size());
		for (const auto& pt : spline.Points)
			controlPoints.push_back(pt.Position);

		const std::size_t segmentCount = spline.Closed ? controlPoints.size() : (controlPoints.size() - 1);
		const uint32 stepsPerSeg = std::clamp(samplesPerSegment, 2u, 64u);
		const std::size_t totalSteps = (std::min)(segmentCount * stepsPerSeg, static_cast<std::size_t>(1024));
		if (totalSteps == 0) return false;

		const glm::mat4 splineToTerrain = glm::inverse(terrainWorldMatrix) * splineWorldMatrix;
		outLocalPoints.reserve(totalSteps + 1);
		for (std::size_t i = 0; i <= totalSteps; ++i)
		{
			const Engine::f64 u = static_cast<Engine::f64>(i) / static_cast<Engine::f64>(totalSteps);
			Engine::SplineSample sample{};
			if (!Engine::SplineCurve::Evaluate(controlPoints, spline.Closed, u, sample))
				return false;
			outLocalPoints.push_back(Engine::vec3(splineToTerrain * glm::vec4(sample.Position, 1.0f)));
		}
		return outLocalPoints.size() >= 2;
	}

	// 점 (vx, vz)에서 로컬 폴리라인까지의 최단 XZ 거리와 보간된 로컬 Y 높이를 구한다.
	void FindClosestPointOnPolylineXZ(const std::vector<Engine::vec3>& points, float vx, float vz, float& outDist, float& outY)
	{
		float bestDistSq = (std::numeric_limits<float>::max)();
		float bestY = 0.0f;
		const Engine::vec2 p(vx, vz);
		for (std::size_t i = 0; i + 1 < points.size(); ++i)
		{
			const Engine::vec3& a = points[i];
			const Engine::vec3& b = points[i + 1];
			const Engine::vec2 ab(b.x - a.x, b.z - a.z);
			const float lenSq = glm::dot(ab, ab);
			const float t = (lenSq > 1e-8f) ? std::clamp(glm::dot(p - Engine::vec2(a.x, a.z), ab) / lenSq, 0.0f, 1.0f) : 0.0f;
			const Engine::vec2 closest = Engine::vec2(a.x, a.z) + ab * t;
			const Engine::vec2 diff = p - closest;
			const float distSq = glm::dot(diff, diff);
			if (distSq < bestDistSq)
			{
				bestDistSq = distSq;
				bestY = glm::mix(a.y, b.y, t);
			}
		}
		outDist = std::sqrt(bestDistSq);
		outY = bestY;
	}

	bool ComputePolylineTerrainCellBounds(const Engine::TerrainComponent& terrain, const std::vector<Engine::vec3>& localPoints,
		float outerHalfWidth, uint32& outMinX, uint32& outMaxX, uint32& outMinZ, uint32& outMaxZ)
	{
		float minLX = (std::numeric_limits<float>::max)();
		float maxLX = (std::numeric_limits<float>::lowest)();
		float minLZ = (std::numeric_limits<float>::max)();
		float maxLZ = (std::numeric_limits<float>::lowest)();
		for (const auto& pt : localPoints)
		{
			minLX = (std::min)(minLX, pt.x);
			maxLX = (std::max)(maxLX, pt.x);
			minLZ = (std::min)(minLZ, pt.z);
			maxLZ = (std::max)(maxLZ, pt.z);
		}
		const float halfW = terrain.Width * 0.5f;
		const float halfL = terrain.Length * 0.5f;
		if (maxLX + outerHalfWidth < -halfW || minLX - outerHalfWidth > halfW ||
			maxLZ + outerHalfWidth < -halfL || minLZ - outerHalfWidth > halfL)
			return false;

		const float uMin = std::clamp((minLX - outerHalfWidth + halfW) / terrain.Width, 0.0f, 1.0f);
		const float uMax = std::clamp((maxLX + outerHalfWidth + halfW) / terrain.Width, 0.0f, 1.0f);
		const float vMin = std::clamp((minLZ - outerHalfWidth + halfL) / terrain.Length, 0.0f, 1.0f);
		const float vMax = std::clamp((maxLZ + outerHalfWidth + halfL) / terrain.Length, 0.0f, 1.0f);

		outMinX = static_cast<uint32>(uMin * static_cast<float>(terrain.Resolution));
		outMaxX = (std::min)(static_cast<uint32>(std::ceil(uMax * static_cast<float>(terrain.Resolution))), terrain.Resolution);
		outMinZ = static_cast<uint32>(vMin * static_cast<float>(terrain.Resolution));
		outMaxZ = (std::min)(static_cast<uint32>(std::ceil(vMax * static_cast<float>(terrain.Resolution))), terrain.Resolution);
		return outMinX <= outMaxX && outMinZ <= outMaxZ;
	}
}

bool TerrainUtility::ApplySplineDeform(TerrainComponent& terrain, const glm::mat4& terrainWorldMatrix,
	const SplineComponent& spline, const glm::mat4& splineWorldMatrix, const TerrainSplineDeformParams& params)
{
	uint32 axisCount = 0;
	std::size_t sampleCount = 0;
	if (!TryGetHeightDataLayout(terrain, axisCount, sampleCount) ||
		terrain.MaxHeight <= 1e-4f || terrain.Width <= 1e-4f || terrain.Length <= 1e-4f)
		return false;

	const f32 innerHalf = (std::max)(0.0f, params.Width * 0.5f);
	const f32 falloffW = (std::max)(0.0f, params.FalloffWidth);
	const f32 outerHalf = innerHalf + falloffW;
	const f32 strength = std::clamp(params.Strength, 0.0f, 1.0f);
	if (outerHalf <= 1e-4f || strength <= 1e-4f) return false;

	std::vector<vec3> localPoints;
	if (!SampleSplineToTerrainLocal(spline, splineWorldMatrix, terrainWorldMatrix, params.SamplesPerSegment, localPoints))
		return false;

	uint32 minX = 0, maxX = 0, minZ = 0, maxZ = 0;
	if (!ComputePolylineTerrainCellBounds(terrain, localPoints, outerHalf, minX, maxX, minZ, maxZ))
		return false;

	const f32 invMaxHeight = 1.0f / terrain.MaxHeight;
	bool modified = false;
	uint32 dirtyMinX = axisCount, dirtyMinZ = axisCount, dirtyMaxX = 0, dirtyMaxZ = 0;

	for (uint32 z = minZ; z <= maxZ; ++z)
	{
		const f32 vz = (static_cast<f32>(z) / static_cast<f32>(terrain.Resolution) - 0.5f) * terrain.Length;
		for (uint32 x = minX; x <= maxX; ++x)
		{
			const f32 vx = (static_cast<f32>(x) / static_cast<f32>(terrain.Resolution) - 0.5f) * terrain.Width;
			f32 dist = 0.0f, splineY = 0.0f;
			FindClosestPointOnPolylineXZ(localPoints, vx, vz, dist, splineY);
			if (dist >= outerHalf) continue;

			f32 w = 1.0f;
			if (dist > innerHalf && falloffW > 1e-4f)
			{
				const f32 t = std::clamp((dist - innerHalf) / falloffW, 0.0f, 1.0f);
				w = 1.0f - (t * t * (3.0f - 2.0f * t));
			}

			const std::size_t idx = static_cast<std::size_t>(z) * axisCount + x;
			const f32 curH = terrain.HeightData[idx];
			f32 targetH = std::clamp((splineY + params.HeightOffset) * invMaxHeight, 0.0f, 1.0f);
			if (params.Mode == ETerrainSplineDeformMode::RiverChannel)
			{
				const f32 channelDepth = std::abs(params.HeightOffset) > 1e-4f ? std::abs(params.HeightOffset) : 1.0f;
				const f32 u = innerHalf > 1e-4f ? std::clamp(dist / innerHalf, 0.0f, 1.0f) : 1.0f;
				const f32 bedOffset = -channelDepth * (1.0f - u * u);
				targetH = std::clamp((splineY + bedOffset) * invMaxHeight, 0.0f, 1.0f);
				// 하천 수로 모드는 기존 사면보다 높은 인위적 둑을 쌓지 않고 자연스럽게 강바닥과 제방만 깎아낸다.
				if (targetH >= curH) continue;
			}
			else
			{
				if (params.Mode == ETerrainSplineDeformMode::RaiseOnly && targetH <= curH) continue;
				if (params.Mode == ETerrainSplineDeformMode::LowerOnly && targetH >= curH) continue;
			}

			const f32 nextH = std::clamp(glm::mix(curH, targetH, w * strength), 0.0f, 1.0f);
			if (std::abs(nextH - curH) > 1e-5f)
			{
				terrain.HeightData[idx] = nextH;
				modified = true;
				dirtyMinX = (std::min)(dirtyMinX, x);
				dirtyMinZ = (std::min)(dirtyMinZ, z);
				dirtyMaxX = (std::max)(dirtyMaxX, x + 1u);
				dirtyMaxZ = (std::max)(dirtyMaxZ, z + 1u);
			}
		}
	}

	if (modified)
	{
		terrain.MarkHeightDirty(PixelRect{ dirtyMinX, dirtyMinZ, dirtyMaxX, dirtyMaxZ });
		terrain.IsDataDirty = true;
		RebaseEditLayers(terrain);
	}
	return modified;
}

bool TerrainUtility::ApplySplinePaint(TerrainComponent& terrain, const glm::mat4& terrainWorldMatrix,
	const SplineComponent& spline, const glm::mat4& splineWorldMatrix, const TerrainSplinePaintParams& params)
{
	if (!params.PaintLayer && !params.PaintAttribute) return false;
	if (params.PaintLayer && (params.TargetLayer >= TerrainComponent::MaxLayers || !(params.LayerIntensity > 0.0f)))
		return false;

	uint32 axisCount = 0;
	std::size_t sampleCount = 0;
	if (!TryGetGridLayout(terrain.Resolution, axisCount, sampleCount) ||
		terrain.Width <= 1e-4f || terrain.Length <= 1e-4f)
		return false;

	EnsureLayerData(terrain);

	const f32 innerHalf = (std::max)(0.0f, params.Width * 0.5f);
	const f32 falloffW = (std::max)(0.0f, params.FalloffWidth);
	const f32 outerHalf = innerHalf + falloffW;
	if (outerHalf <= 1e-4f) return false;

	std::vector<vec3> localPoints;
	if (!SampleSplineToTerrainLocal(spline, splineWorldMatrix, terrainWorldMatrix, params.SamplesPerSegment, localPoints))
		return false;

	uint32 minX = 0, maxX = 0, minZ = 0, maxZ = 0;
	if (!ComputePolylineTerrainCellBounds(terrain, localPoints, outerHalf, minX, maxX, minZ, maxZ))
		return false;

	bool splatModified = false;
	bool attrModified = false;
	uint32 splatMinX = axisCount, splatMinZ = axisCount, splatMaxX = 0, splatMaxZ = 0;
	uint32 attrMinX = axisCount, attrMinZ = axisCount, attrMaxX = 0, attrMaxZ = 0;
	const f32 intensity = std::clamp(params.LayerIntensity, 0.0f, 1.0f);

	for (uint32 z = minZ; z <= maxZ; ++z)
	{
		const f32 vz = (static_cast<f32>(z) / static_cast<f32>(terrain.Resolution) - 0.5f) * terrain.Length;
		for (uint32 x = minX; x <= maxX; ++x)
		{
			const f32 vx = (static_cast<f32>(x) / static_cast<f32>(terrain.Resolution) - 0.5f) * terrain.Width;
			f32 dist = 0.0f, splineY = 0.0f;
			FindClosestPointOnPolylineXZ(localPoints, vx, vz, dist, splineY);
			if (dist >= outerHalf) continue;

			const std::size_t idx = static_cast<std::size_t>(z) * axisCount + x;

			if (params.PaintLayer)
			{
				f32 w = 1.0f;
				if (dist > innerHalf && falloffW > 1e-4f)
				{
					const f32 t = std::clamp((dist - innerHalf) / falloffW, 0.0f, 1.0f);
					w = 1.0f - (t * t * (3.0f - 2.0f * t));
				}
				const f32 blend = std::clamp(w * intensity, 0.0f, 1.0f);
				if (blend > 1e-4f)
				{
					uint8* planes[2] = { terrain.SplatData.data() + idx * 4, terrain.SplatDataExtra.data() + idx * 4 };
					float weights[TerrainComponent::MaxLayers];
					for (uint32 layer = 0; layer < TerrainComponent::MaxLayers; ++layer)
						weights[layer] = static_cast<float>(planes[layer / 4][layer % 4]) * (1.0f - blend);
					weights[params.TargetLayer] += 255.0f * blend;

					float sum = 0.0f;
					for (const float v : weights) sum += v;
					if (sum > 0.0f)
					{
						bool changed = false;
						for (uint32 layer = 0; layer < TerrainComponent::MaxLayers; ++layer)
						{
							const auto val = static_cast<uint8>(std::lround(std::clamp(weights[layer] / sum * 255.0f, 0.0f, 255.0f)));
							uint8& stored = planes[layer / 4][layer % 4];
							changed |= (stored != val);
							stored = val;
						}
						if (changed)
						{
							splatModified = true;
							splatMinX = (std::min)(splatMinX, x);
							splatMinZ = (std::min)(splatMinZ, z);
							splatMaxX = (std::max)(splatMaxX, x + 1u);
							splatMaxZ = (std::max)(splatMaxZ, z + 1u);
						}
					}
				}
			}

			if (params.PaintAttribute && dist <= innerHalf)
			{
				if (terrain.AttributeData[idx] != params.Attribute)
				{
					terrain.AttributeData[idx] = params.Attribute;
					attrModified = true;
					attrMinX = (std::min)(attrMinX, x);
					attrMinZ = (std::min)(attrMinZ, z);
					attrMaxX = (std::max)(attrMaxX, x + 1u);
					attrMaxZ = (std::max)(attrMaxZ, z + 1u);
				}
			}
		}
	}

	if (splatModified)
	{
		terrain.MarkSplatDirty(PixelRect{ splatMinX, splatMinZ, splatMaxX, splatMaxZ });
		terrain.IsDataDirty = true;
	}
	if (attrModified)
	{
		terrain.MarkAttributeDirty(PixelRect{ attrMinX, attrMinZ, attrMaxX, attrMaxZ });
		terrain.IsDataDirty = true;
	}
	return splatModified || attrModified;
}

bool TerrainUtility::SnapSplineToTerrain(const entt::registry& registry, SplineComponent& spline,
	const glm::mat4& splineWorldMatrix, f32 heightOffset, bool enforceDownhill)
{
	if (spline.Points.empty()) return false;
	const f32 det = glm::determinant(splineWorldMatrix);
	if (!std::isfinite(det) || std::abs(det) <= 1e-6f) return false;
	const glm::mat4 invWorld = glm::inverse(splineWorldMatrix);

	bool modified = false;
	f32 runningMaxWorldY = FLT_MAX;
	for (std::size_t i = 0; i < spline.Points.size(); ++i)
	{
		vec3 worldPt = vec3(splineWorldMatrix * vec4(spline.Points[i].Position, 1.0f));
		TerrainSurfaceSample surf{};
		if (!SampleSceneHeightWorld(registry, worldPt.x, worldPt.z, surf))
			continue;

		f32 targetWorldY = surf.WorldY + heightOffset;
		if (enforceDownhill && i > 0u)
			targetWorldY = (std::min)(targetWorldY, runningMaxWorldY);
		runningMaxWorldY = targetWorldY;

		const vec3 nextLocal = vec3(invWorld * vec4(worldPt.x, targetWorldY, worldPt.z, 1.0f));
		if (glm::length(nextLocal - spline.Points[i].Position) > 1e-4f)
		{
			spline.Points[i].Position = nextLocal;
			modified = true;
		}
	}
	return modified;
}

bool TerrainUtility::TraceDownhillRiverPath(const entt::registry& registry, const vec3& startWorldPos,
	f32 minEndWorldY, f32 stepDistance, uint32 maxControlPoints, std::vector<vec3>& outWorldPoints)
{
	outWorldPoints.clear();
	TerrainSurfaceSample startSurf{};
	if (!SampleSceneHeightWorld(registry, startWorldPos.x, startWorldPos.z, startSurf))
		return false;

	const f32 step = std::clamp(stepDistance, 0.5f, 16.0f);
	const uint32 maxPts = std::clamp(maxControlPoints, 3u, static_cast<uint32>(SplineComponent::MaxControlPoints));
	const f32 eps = (std::max)(0.5f, step * 0.35f);

	std::vector<vec3> densePath;
	densePath.emplace_back(startWorldPos.x, startSurf.WorldY, startWorldPos.z);

	vec2 curXZ(startWorldPos.x, startWorldPos.z);
	f32 curY = startSurf.WorldY;
	vec2 momentumDir(0.0f, 0.0f);
	constexpr uint32 kMaxSimSteps = 256u;

	for (uint32 s = 0; s < kMaxSimSteps; ++s)
	{
		if (curY <= minEndWorldY + 0.05f)
			break;

		TerrainSurfaceSample sxP{}, sxN{}, szP{}, szN{};
		const bool hasXP = SampleSceneHeightWorld(registry, curXZ.x + eps, curXZ.y, sxP);
		const bool hasXN = SampleSceneHeightWorld(registry, curXZ.x - eps, curXZ.y, sxN);
		const bool hasZP = SampleSceneHeightWorld(registry, curXZ.x, curXZ.y + eps, szP);
		const bool hasZN = SampleSceneHeightWorld(registry, curXZ.x, curXZ.y - eps, szN);
		if (!hasXP && !hasXN && !hasZP && !hasZN) break;

		const f32 dhdx = ((hasXP ? sxP.WorldY : curY) - (hasXN ? sxN.WorldY : curY)) / ((hasXP && hasXN) ? (2.0f * eps) : eps);
		const f32 dhdz = ((hasZP ? szP.WorldY : curY) - (hasZN ? szN.WorldY : curY)) / ((hasZP && hasZN) ? (2.0f * eps) : eps);
		vec2 grad(-dhdx, -dhdz);
		const f32 gradLen = glm::length(grad);

		vec2 moveDir(0.0f);
		if (gradLen > 1e-3f)
		{
			grad /= gradLen;
			moveDir = (glm::length(momentumDir) > 1e-3f) ? glm::normalize(momentumDir * 0.45f + grad * 0.55f) : grad;
		}
		else if (glm::length(momentumDir) > 1e-3f)
		{
			moveDir = glm::normalize(momentumDir);
		}
		else
		{
			break;
		}

		const vec2 nextXZ = curXZ + moveDir * step;
		TerrainSurfaceSample nextSurf{};
		if (!SampleSceneHeightWorld(registry, nextXZ.x, nextXZ.y, nextSurf))
			break;

		// 평지/소규모 웅덩이를 지날 때 관성으로 통과하되 급격한 역류 오르막은 중단한다.
		if (nextSurf.WorldY > curY + 0.75f)
			break;

		momentumDir = moveDir;
		curXZ = nextXZ;
		curY = (std::min)(curY, nextSurf.WorldY);
		densePath.emplace_back(curXZ.x, nextSurf.WorldY, curXZ.y);
	}

	if (densePath.size() < 2u)
		return false;

	if (densePath.size() <= maxPts)
	{
		outWorldPoints = std::move(densePath);
	}
	else
	{
		outWorldPoints.reserve(maxPts);
		for (uint32 i = 0; i < maxPts; ++i)
		{
			const f32 t = static_cast<f32>(i) / static_cast<f32>(maxPts - 1u);
			const std::size_t srcIdx = std::min<std::size_t>(densePath.size() - 1u, static_cast<std::size_t>(std::lround(t * static_cast<f32>(densePath.size() - 1u))));
			outWorldPoints.push_back(densePath[srcIdx]);
		}
	}
	return outWorldPoints.size() >= 2u;
}

bool TerrainUtility::DetectSplineWaterfallDrop(const entt::registry& registry, const SplineComponent& spline,
	const glm::mat4& splineWorldMatrix, f32 riverWidth, f32 minSlopeDeg, f32 minDropHeight, TerrainWaterfallPlacement& outPlacement)
{
	if (!spline.IsValid() || spline.Points.size() < 2u) return false;

	std::vector<vec3> controlPoints;
	controlPoints.reserve(spline.Points.size());
	for (const auto& pt : spline.Points) controlPoints.push_back(pt.Position);

	constexpr uint32 kSamples = 96u;
	std::vector<vec3> worldSamples(kSamples + 1u);
	for (uint32 i = 0; i <= kSamples; ++i)
	{
		SplineSample sample{};
		if (!SplineCurve::Evaluate(controlPoints, spline.Closed, static_cast<f64>(i) / static_cast<f64>(kSamples), sample))
			return false;
		vec3 wp = vec3(splineWorldMatrix * vec4(sample.Position, 1.0f));
		TerrainSurfaceSample surf{};
		if (SampleSceneHeightWorld(registry, wp.x, wp.z, surf))
			wp.y = surf.WorldY;
		worldSamples[i] = wp;
	}

	const f32 minTan = std::tan(glm::radians(std::clamp(minSlopeDeg, 15.0f, 85.0f)));
	int32 bestStart = -1, bestEnd = -1;
	f32 bestDrop = 0.0f;
	f32 bestMaxSlopeDeg = 0.0f;

	int32 curStart = -1;
	f32 curMaxSlope = 0.0f;
	for (uint32 i = 0; i < kSamples; ++i)
	{
		const vec3 d = worldSamples[i + 1u] - worldSamples[i];
		const f32 horiz = glm::length(vec2(d.x, d.z));
		const f32 drop = -d.y;
		const f32 slopeRatio = (horiz > 1e-4f) ? (drop / horiz) : (drop > 0.0f ? 100.0f : 0.0f);
		if (drop > 0.0f && slopeRatio >= minTan)
		{
			if (curStart < 0) { curStart = static_cast<int32>(i); curMaxSlope = 0.0f; }
			curMaxSlope = (std::max)(curMaxSlope, glm::degrees(std::atan(slopeRatio)));
		}
		else if (curStart >= 0)
		{
			const f32 totalDrop = worldSamples[static_cast<std::size_t>(curStart)].y - worldSamples[i].y;
			if (totalDrop >= minDropHeight && totalDrop > bestDrop)
			{
				bestDrop = totalDrop;
				bestStart = curStart;
				bestEnd = static_cast<int32>(i);
				bestMaxSlopeDeg = curMaxSlope;
			}
			curStart = -1;
		}
	}
	if (curStart >= 0)
	{
		const f32 totalDrop = worldSamples[static_cast<std::size_t>(curStart)].y - worldSamples[kSamples].y;
		if (totalDrop >= minDropHeight && totalDrop > bestDrop)
		{
			bestDrop = totalDrop;
			bestStart = curStart;
			bestEnd = static_cast<int32>(kSamples);
			bestMaxSlopeDeg = curMaxSlope;
		}
	}

	if (bestStart < 0 || bestEnd <= bestStart)
		return false;

	const vec3 lipPos = worldSamples[static_cast<std::size_t>(bestStart)];
	const vec3 poolPos = worldSamples[static_cast<std::size_t>(bestEnd)];
	vec2 flowDirXZ(poolPos.x - lipPos.x, poolPos.z - lipPos.z);
	const f32 horizSpan = glm::length(flowDirXZ);
	if (horizSpan > 1e-4f) flowDirXZ /= horizSpan;
	else flowDirXZ = vec2(0.0f, -1.0f);

	const vec3 midWorld(0.5f * (lipPos.x + poolPos.x), 0.5f * (lipPos.y + poolPos.y), 0.5f * (lipPos.z + poolPos.z));
	const f32 halfWidth = std::clamp(riverWidth * 0.5f, 0.75f, 12.0f);
	const f32 halfY = (std::max)(4.0f, bestDrop * 0.5f + 2.5f);
	const f32 halfXZ = (std::max)(halfWidth + 4.0f, horizSpan * 0.5f + 4.5f);

	outPlacement.WorldCenter = midWorld;
	outPlacement.BoundsHalfExtents = vec3(halfXZ, halfY, halfXZ);
	outPlacement.EmitterOffset = lipPos - midWorld + vec3(flowDirXZ.x * 0.35f, 0.45f, flowDirXZ.y * 0.35f);
	// 흐름 방향에 맞춰 에미터 가로/세로 폭 정렬
	const f32 absX = std::abs(flowDirXZ.x);
	const f32 absZ = std::abs(flowDirXZ.y);
	outPlacement.EmitterHalfExtents = vec3(
		glm::mix(halfWidth, 0.55f, absX),
		0.35f,
		glm::mix(halfWidth, 0.55f, absZ));
	const f32 launchSpeed = std::clamp(1.8f + horizSpan * 0.22f, 1.8f, 6.5f);
	outPlacement.InitialVelocity = vec3(flowDirXZ.x * launchSpeed, -1.6f, flowDirXZ.y * launchSpeed);
	outPlacement.DropHeight = bestDrop;
	outPlacement.MaxSlopeDeg = bestMaxSlopeDeg;
	return true;
}

namespace
{
	bool SampleTerrainSurfaceAtUV(const Engine::TerrainComponent& terrain, uint32 axisCount, float u, float v,
		float& outNormHeight, Engine::vec3& outLocalNormal, float& outSlopeDeg)
	{
		const float cu = std::clamp(u, 0.0f, 1.0f);
		const float cv = std::clamp(v, 0.0f, 1.0f);
		const float gx = cu * static_cast<float>(terrain.Resolution);
		const float gz = cv * static_cast<float>(terrain.Resolution);
		const uint32 x0 = (std::min)(static_cast<uint32>(gx), terrain.Resolution);
		const uint32 z0 = (std::min)(static_cast<uint32>(gz), terrain.Resolution);
		const uint32 x1 = (std::min)(x0 + 1u, terrain.Resolution);
		const uint32 z1 = (std::min)(z0 + 1u, terrain.Resolution);
		const float tx = gx - static_cast<float>(x0);
		const float tz = gz - static_cast<float>(z0);

		const float h00 = terrain.HeightData[static_cast<std::size_t>(z0) * axisCount + x0];
		const float h10 = terrain.HeightData[static_cast<std::size_t>(z0) * axisCount + x1];
		const float h01 = terrain.HeightData[static_cast<std::size_t>(z1) * axisCount + x0];
		const float h11 = terrain.HeightData[static_cast<std::size_t>(z1) * axisCount + x1];
		outNormHeight = glm::mix(glm::mix(h00, h10, tx), glm::mix(h01, h11, tx), tz);

		const uint32 last = terrain.Resolution;
		const uint32 xL = x0 > 0 ? x0 - 1 : 0;
		const uint32 xR = x0 < last ? x0 + 1 : last;
		const uint32 zD = z0 > 0 ? z0 - 1 : 0;
		const uint32 zU = z0 < last ? z0 + 1 : last;
		const float stepX = terrain.Width / static_cast<float>(last);
		const float stepZ = terrain.Length / static_cast<float>(last);
		const float hL = terrain.HeightData[static_cast<std::size_t>(z0) * axisCount + xL] * terrain.MaxHeight;
		const float hR = terrain.HeightData[static_cast<std::size_t>(z0) * axisCount + xR] * terrain.MaxHeight;
		const float hD = terrain.HeightData[static_cast<std::size_t>(zD) * axisCount + x0] * terrain.MaxHeight;
		const float hU = terrain.HeightData[static_cast<std::size_t>(zU) * axisCount + x0] * terrain.MaxHeight;
		const float sx = (hR - hL) / (static_cast<float>((std::max)(1u, xR - xL)) * stepX);
		const float sz = (hU - hD) / (static_cast<float>((std::max)(1u, zU - zD)) * stepZ);
		outLocalNormal = glm::normalize(Engine::vec3(-sx, 1.0f, -sz));
		outSlopeDeg = glm::degrees(std::acos(std::clamp(outLocalNormal.y, 0.0f, 1.0f)));
		return std::isfinite(outNormHeight);
	}

	std::size_t FoliageSampleIndex(const Engine::TerrainComponent& terrain, uint32 axisCount, float u, float v)
	{
		const uint32 vx = (std::min)(static_cast<uint32>(std::lround(std::clamp(u, 0.0f, 1.0f) * terrain.Resolution)), terrain.Resolution);
		const uint32 vz = (std::min)(static_cast<uint32>(std::lround(std::clamp(v, 0.0f, 1.0f) * terrain.Resolution)), terrain.Resolution);
		return static_cast<std::size_t>(vz) * axisCount + vx;
	}

	bool IsFoliageBlockedByAttribute(const Engine::TerrainComponent& terrain, uint32 axisCount, std::size_t index)
	{
		if (terrain.AttributeData.size() != static_cast<std::size_t>(axisCount) * axisCount)
			return false;
		const uint8 attr = terrain.AttributeData[index];
		return attr == static_cast<uint8>(Engine::ETerrainAttribute::Hole) ||
			attr == static_cast<uint8>(Engine::ETerrainAttribute::Water);
	}

	float SampleFoliageLayerWeight(const Engine::TerrainComponent& terrain, uint32 axisCount,
		std::size_t index, uint32 targetLayer)
	{
		if (targetLayer >= Engine::TerrainComponent::MaxLayers) return 0.0f;
		const std::size_t sampleCount = static_cast<std::size_t>(axisCount) * axisCount;
		const auto& plane = targetLayer < 4u ? terrain.SplatData : terrain.SplatDataExtra;
		if (plane.size() != sampleCount * 4u)
			return targetLayer == 0u ? 1.0f : 0.0f;
		return static_cast<float>(plane[index * 4u + (targetLayer % 4u)]) / 255.0f;
	}

	float SampleInterpolatedFoliageLayerWeight(const Engine::TerrainComponent& terrain, uint32 axisCount, float u, float v,
		uint32 targetLayer)
	{
		const float x = std::clamp(u, 0.0f, 1.0f) * terrain.Resolution;
		const float z = std::clamp(v, 0.0f, 1.0f) * terrain.Resolution;
		const auto x0 = static_cast<uint32>(x);
		const auto z0 = static_cast<uint32>(z);
		const uint32 x1 = (std::min)(x0 + 1u, terrain.Resolution);
		const uint32 z1 = (std::min)(z0 + 1u, terrain.Resolution);
		const std::size_t row0 = static_cast<std::size_t>(z0) * axisCount;
		const std::size_t row1 = static_cast<std::size_t>(z1) * axisCount;
		const float tx = x - static_cast<float>(x0);
		const float nearWeight = glm::mix(SampleFoliageLayerWeight(terrain, axisCount, row0 + x0, targetLayer),
			SampleFoliageLayerWeight(terrain, axisCount, row0 + x1, targetLayer), tx);
		const float farWeight = glm::mix(SampleFoliageLayerWeight(terrain, axisCount, row1 + x0, targetLayer),
			SampleFoliageLayerWeight(terrain, axisCount, row1 + x1, targetLayer), tx);
		return glm::mix(nearWeight, farWeight, z - static_cast<float>(z0));
	}
}

bool TerrainUtility::ComputeFoliageModelBounds(std::span<const FoliagePartBounds> parts, BoundingBox& outBounds, f32& outRadius)
{
	if (parts.empty())
		return false;

	BoundingBox combined;
	bool first = true;
	for (const auto& part : parts)
	{
		BoundingBox transformed;
		if (!part.LocalBounds.TryTransformToAABB(part.ModelLocalTransform, transformed))
			return false;

		if (first)
		{
			combined = transformed;
			first = false;
		}
		else
		{
			combined.min = glm::min(combined.min, transformed.min);
			combined.max = glm::max(combined.max, transformed.max);
		}
	}

	const glm::dvec3 maxExtent = glm::max(glm::abs(glm::dvec3(combined.min)), glm::abs(glm::dvec3(combined.max)));
	const double radius = std::hypot(maxExtent.x, maxExtent.y, maxExtent.z);
	if (!std::isfinite(radius) || radius > (std::numeric_limits<f32>::max)())
		return false;

	f32 roundedRadius = static_cast<f32>(radius);
	if (static_cast<double>(roundedRadius) < radius)
		roundedRadius = std::nextafter(roundedRadius, std::numeric_limits<f32>::infinity());
	if (!std::isfinite(roundedRadius))
		return false;

	outBounds = combined;
	outRadius = roundedRadius;
	return true;
}

EResult TerrainUtility::PrepareFoliageModelParts(const Model& model, const ResourceHandle<MaterialInterface>& materialOverride,
	std::vector<ModelRenderPart>& outParts, BoundingBox& outBounds, f32& outRadius, bool& outHasWpo, std::wstring_view root)
{
	std::vector<ModelRenderPart> parts;
	const EResult result = model.BuildRenderParts(parts, root);
	if (!IsSuccess(result))
		return result;
	if (parts.empty())
	{
		ENGINE_LOG_WARN("Foliage model has no mesh attachments.");
		return EResult::InvalidArgument;
	}

	TransformComponent placement;
	if (!placement.SetEulerRotation(model.GetPlacementEulerDegrees()))
	{
		ENGINE_LOG_WARN("Foliage model has an invalid placement rotation.");
		return EResult::InvalidArgument;
	}
	const mat4 placementMatrix = placement.GetLocalMatrix();
	const bool hasOverride = materialOverride.GetRawHandle().IsValid();
	std::vector<FoliagePartBounds> bounds;
	bounds.reserve(parts.size());
	bool hasWpo = false;
	for (auto& part : parts)
	{
		if (hasOverride)
			part.MaterialHandle = materialOverride;
		const auto* material = part.MaterialHandle.Get();
		if (!material || !material->IsResident())
		{
			ENGINE_LOG_WARN("Foliage model part has no resident material: node={}, mesh={}", part.NodeIndex, part.MeshIndex);
			return EResult::Fail;
		}
		hasWpo |= !material->GetShaderGraphPath().empty();
		part.ModelLocalTransform = placementMatrix * part.ModelLocalTransform;

		const auto appendBounds = [&](const ResourceHandle<Mesh>& handle) -> EResult
			{
				const auto* mesh = handle.Get();
				if (!mesh || !mesh->IsResident())
					return EResult::Fail;
				if (mesh->GetStreamCount(EMeshStream::SkinData) != 0u || mesh->IsSkinned())
					return EResult::NotImplemented;
				if (mesh->GetVertexCount() == 0u)
					return EResult::InvalidArgument;
				bounds.push_back({ BoundingBox(mesh->GetMin(), mesh->GetMax()), part.ModelLocalTransform });
				return EResult::Success;
			};
		EResult meshResult = appendBounds(part.MeshHandle);
		if (IsSuccess(meshResult) && part.LOD1Mesh.GetRawHandle().IsValid())
			meshResult = appendBounds(part.LOD1Mesh);
		if (!IsSuccess(meshResult))
		{
			ENGINE_LOG_WARN("Foliage model part mesh or LOD1 is unavailable, empty, or skinned: node={}, mesh={}, result={}",
				part.NodeIndex, part.MeshIndex, static_cast<int>(meshResult));
			return meshResult;
		}
	}

	BoundingBox combined;
	f32 radius = 0.0f;
	if (!ComputeFoliageModelBounds(bounds, combined, radius))
	{
		ENGINE_LOG_WARN("Foliage model bounds or part transforms are invalid.");
		return EResult::InvalidArgument;
	}
	outParts.swap(parts);
	outBounds = combined;
	outRadius = radius;
	outHasWpo = hasWpo;
	return EResult::Success;
}

EResult TerrainUtility::BuildFoliageModelDrawSources(const Model& model, const TerrainFoliageLayer& rule,
	const ResourceHandle<Mesh>& billboardMesh, const mat4& world, uint32 instanceCount,
	std::vector<FoliagePartInstanceTarget>& outTargets, f32& outRadius, const TerrainFoliageVariant* variant)
{
	const auto layer = GetFoliageAppearance(rule);
	if (rule.UseFoliageType && layer.ModelHandle.Get() != &model) return EResult::InvalidArgument;
	if (variant && variant->ModelRoot.empty())
		return EResult::InvalidArgument;

	std::vector<ModelRenderPart> parts;
	BoundingBox bounds;
	f32 radius = 0.0f;
	bool hasWpo = false;
	const EResult prepared = PrepareFoliageModelParts(model, layer.MaterialHandle, parts, bounds, radius, hasWpo,
		variant ? std::wstring_view(variant->ModelRoot) : std::wstring_view{});
	if (!IsSuccess(prepared))
		return prepared;

	const bool authoredLod2 = variant && variant->UseAuthoredLod2;
	if (authoredLod2)
	{
		if (parts.size() != 1u)
		{
			ENGINE_LOG_WARN("An authored LOD2 card requires a single base mesh in the selected variant.");
			return EResult::InvalidArgument;
		}
		const auto& part = parts.front();
		const auto* card = part.LOD2Mesh.Get();
		const auto* material = part.LOD2MaterialHandle.Get();
		if (!card || !card->IsResident() || !material || !material->IsResident() ||
			card->GetVertexCount() == 0u || card->IsSkinned() || card->GetStreamCount(EMeshStream::SkinData) != 0u ||
			card->GetStreamCount(EMeshStream::Material) != card->GetVertexCount() ||
			card->GetStreamStride(EMeshStream::Material) != sizeof(VertexMaterial) ||
			material->GetDomain() != EMaterialDomain::Surface || material->GetBlendMode() != EBlendMode::Masked)
		{
			ENGINE_LOG_WARN("Authored LOD2 requires a linked static mesh with a unique matching masked material.");
			return EResult::InvalidArgument;
		}
		const FoliagePartBounds cardBounds{ BoundingBox(card->GetMin(), card->GetMax()), part.ModelLocalTransform };
		BoundingBox cardBox;
		f32 cardRadius = 0.f;
		if (!ComputeFoliageModelBounds(std::span(&cardBounds, 1), cardBox, cardRadius))
			return EResult::InvalidArgument;
		radius = (std::max)(radius, cardRadius);
		hasWpo |= !material->GetShaderGraphPath().empty();
	}

	// Built-in wind is bounded in world space by TerrainSystem. Only unknown displacement disables culling.
	const uint32 treeModes = (layer.EnableTreeWind ? 1u : 0u) | (layer.UseSphericalCanopyNormals ? 2u : 0u);
	vec4 modelShape(0.0f);
	if (treeModes != 0u)
	{
		const double height = static_cast<double>(bounds.max.y) - bounds.min.y;
		if (!std::isfinite(height) || height <= 1e-4 || height > (std::numeric_limits<f32>::max)())
		{
			ENGINE_LOG_WARN("Foliage model bounds cannot define a shared tree height.");
			return EResult::InvalidArgument;
		}
		const f32 inverseHeight = static_cast<f32>(1.0 / height);
		if (!std::isfinite(inverseHeight) || inverseHeight <= 0.0f)
		{
			ENGINE_LOG_WARN("Foliage model inverse height is not representable.");
			return EResult::InvalidArgument;
		}
		modelShape = vec4(bounds.min.y, inverseHeight,
			static_cast<f32>((static_cast<double>(bounds.min.x) + bounds.max.x) * 0.5),
			static_cast<f32>((static_cast<double>(bounds.min.z) + bounds.max.z) * 0.5));
	}

	const auto tryMirrored = [](const mat4& matrix, bool& mirrored)
		{
			for (int column = 0; column < 4; ++column)
				for (int row = 0; row < 4; ++row)
					if (!std::isfinite(matrix[column][row])) return false;
			if (matrix[0][3] != 0.0f || matrix[1][3] != 0.0f || matrix[2][3] != 0.0f || matrix[3][3] != 1.0f)
				return false;
			const double determinant = glm::determinant(glm::dmat3(matrix));
			if (!std::isfinite(determinant)) return false;
			mirrored = determinant < 0.0;
			return true;
		};
	bool worldMirrored = false;
	if (!tryMirrored(world, worldMirrored))
	{
		ENGINE_LOG_WARN("Foliage model world transform is not finite and affine.");
		return EResult::InvalidArgument;
	}

	const f32 maxDistance = std::isfinite(layer.CullDistance) ? (std::max)(0.0f, layer.CullDistance) : 0.0f;
	const f32 fadeDistance = std::isfinite(layer.FadeDistance) ? (std::max)(0.0f, layer.FadeDistance) : 0.0f;
	const f32 crossFade = std::isfinite(layer.LodCrossFadeDistance) ? (std::max)(0.0f, layer.LodCrossFadeDistance) : 0.0f;
	const vec2 finalRange(maxDistance, maxDistance > 0.0f ? (std::max)(0.0f, maxDistance - fadeDistance) : 0.0f);
	const auto& billboardMaterial = variant ? variant->BillboardMaterialHandle : layer.BillboardMaterialHandle;
	const bool useBillboard = !authoredLod2 && billboardMaterial.GetRawHandle().IsValid();
	const auto isDeferredSurface = [](const MaterialInterface& material)
		{
			return material.GetDomain() == EMaterialDomain::Surface &&
				(material.GetBlendMode() == EBlendMode::Opaque || material.GetBlendMode() == EBlendMode::Masked);
		};

	f32 billboardStart = 0.0f;
	f32 billboardEnd = 0.0f;
	vec4 billboardShape(0.0f);
	if (useBillboard || authoredLod2)
	{
		billboardStart = layer.BillboardDistance;
		const f32 limit = maxDistance > 0.0f ? finalRange.y : (std::numeric_limits<f32>::max)();
		if (!std::isfinite(billboardStart) || billboardStart <= 0.0f || billboardStart >= limit)
		{
			ENGINE_LOG_WARN("Foliage billboard distance must precede the final distance fade.");
			return EResult::InvalidArgument;
		}
		billboardEnd = static_cast<f32>((std::min)(static_cast<double>(limit),
			static_cast<double>(billboardStart) + static_cast<double>(crossFade)));
	}
	if (useBillboard)
	{
		MaterialInterface* material = billboardMaterial.Get();
		Mesh* quad = billboardMesh.Get();
		if (!material || !material->IsResident() || !quad || !quad->IsResident() || quad->GetVertexCount() == 0u || quad->IsSkinned() ||
			quad->GetStreamCount(EMeshStream::SkinData) != 0u)
		{
			ENGINE_LOG_WARN("Foliage billboard material or quad is unavailable, empty, or skinned.");
			return EResult::InvalidArgument;
		}
		if (!isDeferredSurface(*material) || material->GetBlendMode() != EBlendMode::Masked)
		{
			ENGINE_LOG_WARN("Foliage billboards require a masked surface material.");
			return EResult::NotImplemented;
		}
		hasWpo |= !material->GetShaderGraphPath().empty();

		const double height = static_cast<double>(bounds.max.y) - bounds.min.y;
		const double halfWidth = std::hypot((std::max)(std::abs(static_cast<double>(bounds.min.x)), std::abs(static_cast<double>(bounds.max.x))),
			(std::max)(std::abs(static_cast<double>(bounds.min.z)), std::abs(static_cast<double>(bounds.max.z))));
		const double maxFloat = (std::numeric_limits<f32>::max)();
		if (height <= 0.0 || height > maxFloat || halfWidth <= 0.0 || halfWidth > maxFloat)
		{
			ENGINE_LOG_WARN("Foliage billboard shape is invalid or too large.");
			return EResult::InvalidArgument;
		}
		billboardShape = vec4(bounds.min.y, static_cast<f32>(height), static_cast<f32>(halfWidth), 0.0f);
		const double billboardRadius = std::abs(static_cast<double>(bounds.min.y)) + height + halfWidth;
		if (billboardRadius > maxFloat)
		{
			hasWpo = true;
			ENGINE_LOG_WARN("Foliage billboard bounds exceed the representable radius; culling is disabled.");
		}
		else
		{
			f32 rounded = static_cast<f32>(billboardRadius);
			if (static_cast<double>(rounded) < billboardRadius)
				rounded = std::nextafter(rounded, (std::numeric_limits<f32>::infinity)());
			radius = (std::max)(radius, rounded);
		}
	}

	for (const ModelRenderPart& part : parts)
	{
		const MaterialInterface* material = part.MaterialHandle.Get();
		if (material->GetDomain() != EMaterialDomain::Surface ||
			(!isDeferredSurface(*material) && (useBillboard || layer.EnableTreeWind || layer.UseSphericalCanopyNormals ||
				(maxDistance > 0.0f && fadeDistance > 0.0f))))
		{
			ENGINE_LOG_WARN("Foliage model materials do not support the requested fade or billboard configuration.");
			return EResult::NotImplemented;
		}
	}

	const std::size_t sourceCount = parts.size() + (useBillboard ? 1u : 0u);
	if (sourceCount > (std::numeric_limits<uint32>::max)())
	{
		ENGINE_LOG_WARN("Foliage model has too many draw sources.");
		return EResult::InvalidArgument;
	}
	uint32 lastMotionBase = 0u;
	const bool trackMotion = instanceCount > 0u &&
		TryGetFoliageMotionBase(static_cast<uint32>(sourceCount - 1u), instanceCount, lastMotionBase);
	if (instanceCount > 0u && !trackMotion)
		ENGINE_LOG_WARN("Foliage model motion ID range is exhausted; motion tracking is disabled.");

	std::vector<FoliagePartInstanceTarget> targets;
	targets.reserve(sourceCount);
	for (std::size_t index = 0; index < parts.size(); ++index)
	{
		const ModelRenderPart& part = parts[index];
		bool partMirrored = false;
		if (!tryMirrored(part.ModelLocalTransform, partMirrored))
		{
			ENGINE_LOG_WARN("Foliage model part transform is not finite and affine.");
			return EResult::InvalidArgument;
		}
		auto source = std::make_shared<FoliageDrawSource>();
		source->meshOwners[0] = part.MeshHandle;
		source->materialOwners[0] = part.MaterialHandle;
		source->meshes[0] = part.MeshHandle.Get();
		source->materials[0] = part.MaterialHandle.Get();
		source->mirrored = worldMirrored != partMirrored;
		source->individualPicking = true;
		source->motionInstanceCount = trackMotion ? instanceCount : 0u;
		if (trackMotion)
			TryGetFoliageMotionBase(static_cast<uint32>(index), instanceCount, source->motionIdBase);

		const bool deferred = isDeferredSurface(*source->materials[0]);
		source->range = useBillboard ? vec2(billboardEnd, billboardStart) : finalRange;
		if (useBillboard)
		{
			source->shadowRange = finalRange;
			source->modelOnlyRange = finalRange;
		}
		const f32 lodLimit = (useBillboard || authoredLod2) ? billboardStart :
			(maxDistance > 0.0f ? finalRange.y : (std::numeric_limits<f32>::max)());
		if (deferred && part.LOD1Mesh.GetRawHandle().IsValid() && std::isfinite(layer.Lod1Distance) &&
			layer.Lod1Distance > 0.0f && layer.Lod1Distance < lodLimit)
		{
			source->meshOwners[1] = part.LOD1Mesh;
			source->materialOwners[1] = part.MaterialHandle;
			source->meshes[1] = part.LOD1Mesh.Get();
			source->materials[1] = part.MaterialHandle.Get();
			source->lodCount = 2u;
			source->transition.x = layer.Lod1Distance;
			source->transition.y = static_cast<f32>((std::min)(static_cast<double>(lodLimit),
				static_cast<double>(layer.Lod1Distance) + static_cast<double>(crossFade)));
		}
		if (authoredLod2)
		{
			if (source->lodCount != 2u)
			{
				ENGINE_LOG_WARN("Authored LOD2 requires a deferred base mesh and an earlier LOD1 transition.");
				return EResult::InvalidArgument;
			}
			source->meshOwners[2] = part.LOD2Mesh;
			source->materialOwners[2] = part.LOD2MaterialHandle;
			source->meshes[2] = part.LOD2Mesh.Get();
			source->materials[2] = part.LOD2MaterialHandle.Get();
			source->lodCount = 3u;
			source->authoredLod2 = true;
			source->transition.z = billboardStart;
			source->transition.w = billboardEnd;
		}
		if (deferred && treeModes != 0u)
		{
			FoliageTreeSpace treeSpace;
			treeSpace.partToModel = part.ModelLocalTransform;
			treeSpace.shape = modelShape;
			if (layer.UseSphericalCanopyNormals)
			{
				const glm::dmat3 linear(part.ModelLocalTransform);
				const double scale = glm::length(linear[0]) * glm::length(linear[1]) * glm::length(linear[2]);
				const double determinant = glm::determinant(linear);
				if (!std::isfinite(scale) || scale <= 0.0 || !std::isfinite(determinant) ||
					std::abs(determinant) <= scale * 1e-8)
				{
					ENGINE_LOG_WARN("Foliage model part transform cannot define canopy normals.");
					return EResult::InvalidArgument;
				}
				const glm::dmat3 normalMatrix = glm::transpose(glm::inverse(linear));
				double maxElement = 0.0;
				for (int column = 0; column < 3; ++column)
					for (int row = 0; row < 3; ++row)
						maxElement = (std::max)(maxElement, std::abs(normalMatrix[column][row]));
				if (!std::isfinite(maxElement) || maxElement <= 0.0)
				{
					ENGINE_LOG_WARN("Foliage model normal transform is not representable.");
					return EResult::InvalidArgument;
				}
				for (int column = 0; column < 3; ++column)
					for (int row = 0; row < 3; ++row)
						treeSpace.normalToModel[column][row] = static_cast<f32>(normalMatrix[column][row] / maxElement);
			}
			source->treeSpace = treeSpace;
			for (uint32 lod = 0; lod < source->lodCount; ++lod)
				source->mode[lod] = -static_cast<f32>(treeModes | 8u);
		}
		if (IsFoliageModelGrass(layer))
		{
			// 모델 잔디는 아틀라스 UV를 높이로 쓸 수 없어 부품 메시의 로컬 Y로 정규화한다(셰이더가 CustomData.xy로 받는다).
			// shape가 인스턴스 CustomData를 대체하므로 zw에 덤불 변화를 함께 싣는다(카드는 TerrainSystem이 인스턴스에 싣는다).
			const vec2 variation = GetGrassClumpVariation(layer);
			for (uint32 lod = 0; lod < source->lodCount; ++lod)
			{
				const f32 low = source->meshes[lod]->GetMin().y;
				const f32 height = source->meshes[lod]->GetMax().y - low;
				if (std::isfinite(height) && height > 1e-4f)
					source->shape[lod] = vec4(low, 1.0f / height, variation);
			}
		}
		if (!IsFoliageFadeConfigurationValid(*source))
		{
			ENGINE_LOG_WARN("Foliage model part has an invalid fade configuration.");
			return EResult::InvalidArgument;
		}
		targets.push_back({ std::move(source), part.ModelLocalTransform });
	}

	if (useBillboard)
	{
		auto source = std::make_shared<FoliageDrawSource>();
		source->meshOwners[0] = billboardMesh;
		source->materialOwners[0] = billboardMaterial;
		source->meshes[0] = billboardMesh.Get();
		source->materials[0] = billboardMaterial.Get();
		source->shape[0] = billboardShape;
		source->mode[0] = -4.0f;
		source->range = finalRange;
		source->minDistance = billboardStart;
		source->billboardFadeInEnd = billboardEnd;
		source->mirrored = worldMirrored;
		source->individualPicking = true;
		source->motionInstanceCount = trackMotion ? instanceCount : 0u;
		if (trackMotion)
			TryGetFoliageMotionBase(static_cast<uint32>(parts.size()), instanceCount, source->motionIdBase);
		if (!IsFoliageFadeConfigurationValid(*source))
		{
			ENGINE_LOG_WARN("Foliage billboard has an invalid fade configuration.");
			return EResult::InvalidArgument;
		}
		targets.push_back({ std::move(source), mat4(1.0f) });
	}
	outTargets = std::move(targets);
	outRadius = hasWpo ? -1.0f : radius;
	return EResult::Success;
}

Mesh* TerrainUtility::CreateFoliageCardMesh(ETerrainFoliageCardPreset preset)
{
	const bool blade = preset == ETerrainFoliageCardPreset::BladeClump;
	const bool bent = preset == ETerrainFoliageCardPreset::BentCluster;
	const bool cross = preset == ETerrainFoliageCardPreset::CrossQuad;
	if (!blade && !bent && !cross && preset != ETerrainFoliageCardPreset::Star3Plane) return nullptr;

	std::vector<VertexPosition> positions;
	std::vector<VertexMaterial> materials;
	std::vector<uint32> indices;

	if (blade)
	{
		// Opaque 절차적 잔디 가닥 클럼프(11가닥 × 7삼각형 = 77삼각형). 3계층(중앙 장초·중간 아치·외곽 하단 새순) 구조와
		// 4단 곡률·비틀림·세장형 테이퍼로 각진 리본 인상을 없애면서 알파테스트 없이 Early-Z를 그대로 활용한다.
		constexpr uint32 bladeCount = 11u;
		constexpr uint32 segmentCount = 4u; // 하단 3개 곡면 쿼드 + 상단 세장형 끝단 삼각형 1개
		constexpr f32 goldenAngle = 2.39996323f; // 약 137.5도
		constexpr f32 pi = 3.14159265f;
		const vec3 up(0.0f, 1.0f, 0.0f);

		for (uint32 b = 0u; b < bladeCount; ++b)
		{
			const f32 fi = static_cast<f32>(b);
			const bool innerTier = (b < 3u);
			const bool outerSkirt = (b >= 7u);
			const f32 normIdx = fi / static_cast<f32>(bladeCount - 1u);
			const f32 radius = (b == 0u) ? 0.02f : (0.06f + 0.17f * std::sqrt(normIdx));
			const f32 orbitAngle = fi * goldenAngle + 0.18f * std::sin(fi * 3.7f);
			const vec3 rootOffset(std::cos(orbitAngle) * radius, 0.0f, std::sin(orbitAngle) * radius);

			const f32 faceAngle = orbitAngle + 0.52f * std::sin(fi * 2.1f + 0.4f);
			const vec3 facing(std::cos(faceAngle), 0.0f, std::sin(faceAngle));
			const vec3 baseRight = glm::cross(up, facing);

			const f32 tierHeightBase = innerTier ? 0.88f : (outerSkirt ? 0.44f : 0.66f);
			const f32 tierHeightSpan = innerTier ? 0.20f : (outerSkirt ? 0.18f : 0.22f);
			const f32 bladeHeight = tierHeightBase + tierHeightSpan * (0.5f + 0.5f * std::sin(fi * 1.7f + 0.5f));
			const f32 baseWidth = (outerSkirt ? 0.033f : 0.038f) + 0.013f * (0.5f + 0.5f * std::cos(fi * 2.3f));
			const f32 tierBendBase = innerTier ? 0.15f : (outerSkirt ? 0.29f : 0.23f);
			const f32 bendAmount = tierBendBase + 0.15f * (0.5f + 0.5f * std::sin(fi * 3.1f));
			const f32 totalTwist = 0.34f * std::sin(fi * 2.9f + 0.7f);

			// 한 클럼프 내에서도 가닥별 엽록소 명도·온도 미세 변주 부여
			const f32 bladeWarmth = 0.5f + 0.5f * std::sin(fi * 4.3f + 1.1f);
			const vec3 rootTint = glm::mix(vec3(0.40f, 0.54f, 0.30f), vec3(0.48f, 0.58f, 0.33f), bladeWarmth);
			const vec3 tipTint = glm::mix(vec3(0.88f, 0.98f, 0.70f), vec3(0.98f, 1.00f, 0.76f), bladeWarmth);

			const uint32 firstVertex = static_cast<uint32>(positions.size());
			for (uint32 row = 0u; row < segmentCount; ++row)
			{
				const f32 t = static_cast<f32>(row) / static_cast<f32>(segmentCount);
				const f32 sheathBelly = 0.86f + 0.14f * std::sin(t * pi);
				const f32 width = baseWidth * sheathBelly * (1.0f - 0.74f * std::pow(t, 1.25f));
				const f32 arch = bendAmount * (0.65f * t * t + 0.35f * t * t * t);
				const f32 dArchDt = bendAmount * (1.30f * t + 1.05f * t * t);
				const vec3 center = rootOffset + vec3(0.0f, bladeHeight * t, 0.0f) + facing * arch;
				const vec3 tangentAlong = glm::normalize(vec3(0.0f, bladeHeight, 0.0f) + facing * dArchDt);

				const f32 twist = totalTwist * t;
				const vec3 planeNormal = glm::normalize(glm::cross(baseRight, tangentAlong));
				const vec3 right = glm::normalize(baseRight * std::cos(twist) + planeNormal * std::sin(twist));
				const vec3 flatNormal = glm::normalize(glm::cross(right, tangentAlong) + 0.65f * up);
				const vec3 rgb = glm::mix(rootTint, tipTint, std::pow(t, 0.85f));

				for (uint32 side = 0u; side < 2u; ++side)
				{
					const f32 u = static_cast<f32>(side);
					const f32 sideSign = (side == 0u) ? -1.0f : 1.0f;
					// 또렷한 V자 주맥 단면 법선과 미세한 오목 오프셋으로 입체 하이라이트 형성
					const vec3 normal = glm::normalize(flatNormal + sideSign * 0.48f * right);
					const vec3 vFoldOffset = flatNormal * (-0.10f * width);
					positions.emplace_back(center + (u - 0.5f) * width * right + vFoldOffset);
					materials.emplace_back(normal, vec2(u, t), right, tangentAlong, vec4(rgb, t));
				}

				if (row > 0u)
				{
					const uint32 base = firstVertex + (row - 1u) * 2u;
					indices.insert(indices.end(), { base, base + 1u, base + 2u, base + 1u, base + 3u, base + 2u });
				}
			}

			// 상단 세장형 끝점(t = 1.0)
			const vec3 tipCenter = rootOffset + vec3(0.0f, bladeHeight, 0.0f) + facing * bendAmount;
			const vec3 tipAlong = glm::normalize(vec3(0.0f, bladeHeight, 0.0f) + facing * (2.35f * bendAmount));
			const vec3 tipPlaneNormal = glm::normalize(glm::cross(baseRight, tipAlong));
			const vec3 tipRight = glm::normalize(baseRight * std::cos(totalTwist) + tipPlaneNormal * std::sin(totalTwist));
			const vec3 tipNormal = glm::normalize(glm::cross(tipRight, tipAlong) + 0.75f * up);
			const uint32 tipIndex = static_cast<uint32>(positions.size());
			positions.emplace_back(tipCenter);
			materials.emplace_back(tipNormal, vec2(0.5f, 1.0f), tipRight, tipAlong, vec4(tipTint, 1.0f));

			const uint32 lastRowBase = firstVertex + (segmentCount - 1u) * 2u;
			indices.insert(indices.end(), { lastRowBase, lastRowBase + 1u, tipIndex });
		}
	}
	else
	{
		const uint32 planeCount = cross ? 2u : 3u;
		const uint32 rowCount = bent ? 3u : 2u;
		for (uint32 plane = 0; plane < planeCount; ++plane)
		{
			const f32 angle = glm::radians(static_cast<f32>(plane) * (bent ? 120.0f : 180.0f / planeCount));
			const vec3 right(std::cos(angle), 0.0f, std::sin(angle));
			const vec3 up(0.0f, 1.0f, 0.0f);
			const vec3 facing = glm::cross(right, up);
			const uint32 firstVertex = static_cast<uint32>(positions.size());
			for (uint32 row = 0; row < rowCount; ++row)
			{
				const f32 height = static_cast<f32>(row) / static_cast<f32>(rowCount - 1u);
				const f32 width = bent ? 0.52f - 0.24f * height : 0.64f;
				const vec3 center = height * up + (bent ? 0.38f * height * height * facing : vec3(0.0f));
				const vec3 along = glm::normalize(up + (bent ? 0.76f * height * facing : vec3(0.0f)));
				const vec3 normal = glm::normalize(glm::cross(right, along) + 1.1f * up);
				for (uint32 side = 0; side < 2; ++side)
				{
					const f32 u = static_cast<f32>(side);
					positions.emplace_back(center + (u - 0.5f) * width * right);
					materials.emplace_back(normal, vec2(u, height), right, along, vec4(1.0f, 1.0f, 1.0f, height));
				}
				if (row == 0) continue;
				const uint32 base = firstVertex + (row - 1u) * 2u;
				indices.insert(indices.end(), { base, base + 1u, base + 2u, base + 1u, base + 3u, base + 2u });
			}
		}
	}

	MeshCreateDesc desc{};
	const uint32 vertexCount = static_cast<uint32>(positions.size());
	desc.Streams[static_cast<uint32>(EMeshStream::Position)] = { positions.data(), vertexCount, sizeof(VertexPosition) };
	desc.Streams[static_cast<uint32>(EMeshStream::Material)] = { materials.data(), vertexCount, sizeof(VertexMaterial) };
	desc.IndexData = indices.data();
	desc.IndexCount = static_cast<uint32>(indices.size());
	desc.IndexStride = sizeof(uint32);
	desc.Flags = EMeshFlag::HasPosition | EMeshFlag::HasNormal | EMeshFlag::HasTexCoord |
		EMeshFlag::HasTangent | EMeshFlag::HasBinormal | EMeshFlag::HasColor;
	return Mesh::Create(&desc);
}

vec3 TerrainUtility::SampleFoliageRootColor(const TerrainComponent& terrain, const vec3& localPosition,
	std::span<const vec3> layerColors)
{
	if (layerColors.empty()) return vec3(1.0f);
	const f32 u = localPosition.x / terrain.Width + 0.5f;
	const f32 v = localPosition.z / terrain.Length + 0.5f;
	uint32 axisCount = 0;
	std::size_t sampleCount = 0;
	if (!std::isfinite(u) || !std::isfinite(v) || !TryGetHeightmapSize(terrain.Resolution, axisCount, sampleCount))
		return layerColors.front();

	// ColorBake 결과가 현재 해상도와 맞으면 그 색을 쌍선형으로 읽는다(WorldEnvironmentQualityPlan.md 3.4절). 매크로·높이 블렌드·절벽이 반영된다.
	if (const auto* bake = terrain.ColorBake.get(); bake && bake->axisCount == axisCount && bake->pixels.size() == sampleCount)
	{
		const auto decode = [&](uint32 x, uint32 z)
			{
				const uint32 pixel = bake->pixels[static_cast<std::size_t>(z) * axisCount + x];
				vec3 c(static_cast<f32>(pixel & 0xFFu), static_cast<f32>((pixel >> 8) & 0xFFu), static_cast<f32>((pixel >> 16) & 0xFFu));
				c /= 255.0f;
				// sRGB → 선형(정확한 구간식). 섞기는 선형 공간에서 한다.
				for (int i = 0; i < 3; ++i) c[i] = c[i] <= 0.04045f ? c[i] / 12.92f : std::pow((c[i] + 0.055f) / 1.055f, 2.4f);
				return c;
			};
		const f32 x = std::clamp(u, 0.0f, 1.0f) * terrain.Resolution;
		const f32 z = std::clamp(v, 0.0f, 1.0f) * terrain.Resolution;
		const auto x0 = (std::min)(static_cast<uint32>(x), terrain.Resolution);
		const auto z0 = (std::min)(static_cast<uint32>(z), terrain.Resolution);
		const uint32 x1 = (std::min)(x0 + 1u, terrain.Resolution);
		const uint32 z1 = (std::min)(z0 + 1u, terrain.Resolution);
		const f32 tx = x - static_cast<f32>(x0);
		const f32 tz = z - static_cast<f32>(z0);
		return glm::mix(glm::mix(decode(x0, z0), decode(x1, z0), tx), glm::mix(decode(x0, z1), decode(x1, z1), tx), tz);
	}

	const std::size_t index = FoliageSampleIndex(terrain, axisCount, u, v);

	vec3 color(0.0f);
	f32 weightSum = 0.0f;
	const uint32 layerCount = static_cast<uint32>((std::min)(layerColors.size(), static_cast<size_t>(TerrainComponent::MaxLayers)));
	for (uint32 layer = 0; layer < layerCount; ++layer)
	{
		const f32 weight = SampleFoliageLayerWeight(terrain, axisCount, index, layer);
		color += weight * layerColors[layer];
		weightSum += weight;
	}
	return weightSum > 0.0f ? color / weightSum : layerColors.front();
}

namespace
{
	vec3 ResolveFoliageAlignedNormal(const vec3& surfaceNormal, bool alignToNormal, f32 alignStrength)
	{
		if (!alignToNormal) return vec3(0.0f, 1.0f, 0.0f);
		const f32 t = std::clamp(std::isfinite(alignStrength) ? alignStrength : 1.0f, 0.0f, 1.0f);
		if (t >= 1.0f) return surfaceNormal;
		if (t <= 0.0f) return vec3(0.0f, 1.0f, 0.0f);
		const vec3 blended = glm::mix(vec3(0.0f, 1.0f, 0.0f), surfaceNormal, t);
		const f32 lenSq = glm::dot(blended, blended);
		return lenSq > 1e-8f ? blended / std::sqrt(lenSq) : vec3(0.0f, 1.0f, 0.0f);
	}
}

uint64 TerrainUtility::ComputeFoliageConfigHash(const TerrainComponent& terrain)
{
	uint64 h = 14695981039346656037ULL;
	const auto mix = [&h](const void* data, std::size_t size)
		{
			const auto* bytes = static_cast<const uint8*>(data);
			for (std::size_t i = 0; i < size; ++i)
			{
				h ^= bytes[i];
				h *= 1099511628211ULL;
			}
		};
	mix(&terrain.Width, sizeof(terrain.Width));
	mix(&terrain.Length, sizeof(terrain.Length));
	mix(&terrain.MaxHeight, sizeof(terrain.MaxHeight));
	mix(&terrain.Resolution, sizeof(terrain.Resolution));
	// GenerateFoliageInstances의 변형 시드가 타일 좌표를 쓴다.
	mix(&terrain.TileX, sizeof(terrain.TileX));
	mix(&terrain.TileZ, sizeof(terrain.TileZ));
	const std::size_t count = terrain.FoliageLayers.size();
	mix(&count, sizeof(count));
	// 배치 입력만 넣는다. 외형·재질·거리·지형 알베도는 ComputeFoliageModelStateHash가 드로우 소스만 다시 만들게 한다.
	// 여기에 렌더 전용 값을 넣으면 배치와 피킹 세대가 불필요하게 바뀐다.
	for (const auto& rule : terrain.FoliageLayers)
	{
		const auto layer = GetFoliageAppearance(rule);
		if (rule.UseFoliageType)
		{
			const bool available = GetFoliageType(rule) != nullptr;
			mix(&rule.UseFoliageType, sizeof(rule.UseFoliageType));
			mix(&available, sizeof(available));
		}
		const std::size_t variantCount = layer.ModelVariants.size();
		mix(&variantCount, sizeof(variantCount));
		for (const auto& variant : layer.ModelVariants)
		{
			const auto rootLength = variant.ModelRoot.size();
			mix(&rootLength, sizeof(rootLength));
			mix(variant.ModelRoot.data(), rootLength * sizeof(wchar_t));
		}
		mix(&rule.Enabled, sizeof(rule.Enabled));
		mix(&rule.TargetTerrainLayer, sizeof(rule.TargetTerrainLayer));
		mix(&rule.MinLayerWeight, sizeof(rule.MinLayerWeight));
		mix(&rule.ScaleDensityByLayerWeight, sizeof(rule.ScaleDensityByLayerWeight));
		mix(&rule.Density, sizeof(rule.Density));
		mix(&rule.MinHeight, sizeof(rule.MinHeight));
		mix(&rule.MaxHeight, sizeof(rule.MaxHeight));
		mix(&rule.MinSlopeDeg, sizeof(rule.MinSlopeDeg));
		mix(&rule.MaxSlopeDeg, sizeof(rule.MaxSlopeDeg));
		mix(&rule.MinScale, sizeof(rule.MinScale));
		mix(&rule.MaxScale, sizeof(rule.MaxScale));
		mix(&rule.AlignToNormal, sizeof(rule.AlignToNormal));
		const f32 rawStrength = std::isfinite(rule.NormalAlignStrength) ? rule.NormalAlignStrength : 1.0f;
		const f32 alignStrength = std::clamp(rawStrength, 0.0f, 1.0f);
		if (rule.AlignToNormal && alignStrength != 1.0f) mix(&alignStrength, sizeof(alignStrength));
		mix(&rule.Seed, sizeof(rule.Seed));
	}
	return h;
}

uint64 TerrainUtility::ComputeFoliageModelStateHash(const TerrainComponent& terrain, const ResourceHandle<Mesh>& billboardMesh)
{
	uint64 h = 14695981039346656037ULL;
	const auto mix = [&h](const auto& value)
		{
			const auto* bytes = reinterpret_cast<const uint8*>(&value);
			for (std::size_t i = 0; i < sizeof(value); ++i)
			{
				h ^= bytes[i];
				h *= 1099511628211ULL;
			}
		};
	const auto mixMesh = [&](const ResourceHandle<Mesh>& handle)
		{
			const auto id = handle.GetRawHandle().GetID();
			const auto* mesh = handle.Get();
			mix(id);
			mix(mesh);
			if (!mesh) return;
			const bool resident = mesh->IsResident();
			mix(resident);
			mix(mesh->IsPending());
			mix(mesh->GetVersion());
			mix(mesh->GetGeometryVersion());
			if (resident)
			{
				mix(mesh->GetPositionBuffer());
				mix(mesh->GetIndexBuffer());
				mix(mesh->GetIndexCount());
			}
		};
	const auto mixMaterial = [&](const ResourceHandle<MaterialInterface>& handle)
		{
			const auto id = handle.GetRawHandle().GetID();
			const auto* material = handle.Get();
			mix(id);
			mix(material);
			if (!material) return;
			const bool resident = material->IsResident();
			mix(resident);
			mix(material->IsPending());
			mix(material->GetVersion());
			if (resident)
			{
				if (const auto* instance = dynamic_cast<const MaterialInstance*>(material))
				{
					const auto baseId = instance->GetBaseMaterialHandle().GetRawHandle().GetID();
					const auto* base = instance->GetBaseMaterial();
					mix(baseId);
					mix(base);
					if (base)
					{
						mix(base->IsResident());
						mix(base->IsPending());
						mix(base->GetVersion());
					}
				}
				mix(material->GetBlendMode());
				mix(material->GetDomain());
				const bool hasGraph = !material->GetShaderGraphPath().empty();
				mix(hasGraph);
			}
		};
	for (const auto& rule : terrain.FoliageLayers)
	{
		if (rule.UseFoliageType)
		{
			const auto* type = GetFoliageType(rule);
			mix(rule.TypeHandle.GetRawHandle().GetID());
			mix(type);
			if (!type) continue;
			mix(type->GetVersion());
		}
		const auto layer = GetFoliageAppearance(rule);
		// 배치 해시에서 옮긴 렌더 전용 설정. 메시 레이어는 아래 모델 검사 전에 처리해야 한다.
		mix(rule.Enabled);
		mix(layer.CardPreset);
		mix(layer.EnableTreeWind);
		mix(layer.UseSphericalCanopyNormals);
		mix(layer.UseGrassShading);
		mix(layer.ClumpDryness);
		mix(layer.ClumpBrightnessVariation);
		mix(layer.StartDistance);
		mix(layer.FadeDistance);
		mix(layer.Lod1Distance);
		mix(layer.BillboardDistance);
		mix(layer.LodCrossFadeDistance);
		mix(layer.CullDistance);
		mix(layer.CastShadows);
		mix(layer.ShadowDistance);
		mix(layer.DensityFalloffDistance);
		mixMesh(layer.MeshHandle);
		mixMesh(layer.Lod1MeshHandle);
		if (!layer.ModelHandle.GetRawHandle().IsValid())
		{
			mixMaterial(layer.MaterialHandle);
			mixMaterial(layer.BillboardMaterialHandle);
			continue;
		}
		const auto id = layer.ModelHandle.GetRawHandle().GetID();
		const auto* model = layer.ModelHandle.Get();
		mix(id);
		mix(model);
		if (!model) continue;
		const bool resident = model->IsResident();
		mix(resident);
		mix(model->IsPending());
		mix(model->GetVersion());
		mixMaterial(layer.MaterialHandle);
		if (layer.ModelVariants.empty())
			mixMaterial(layer.BillboardMaterialHandle);
		else
			for (const auto& variant : layer.ModelVariants)
			{
				mix(variant.UseAuthoredLod2);
				if (!variant.UseAuthoredLod2) mixMaterial(variant.BillboardMaterialHandle);
			}
		mixMesh(billboardMesh);
		if (!resident) continue;
		// Authored LOD2 cards must be node attachments and are already in the mesh and material tables.
		for (const auto& mesh : model->GetMeshHandles())
			mixMesh(mesh);
		for (const auto& lod : model->GetMeshLODs())
			mixMesh(lod.LOD1Mesh);
		for (const auto& material : model->GetMaterialHandles())
			mixMaterial(material);
	}
	// 잔디 뿌리 색이 지형 레이어 알베도에서 온다(RebuildFoliageDrawSources).
	for (const auto& slot : terrain.Layers)
	{
		const auto* asset = slot.Layer.Get();
		const auto* texture = asset ? asset->GetSettings().Albedo.Get() : nullptr;
		mix(texture);
		mix(texture ? texture->GetVersion() : 0u);
	}
	// ColorBake 결과가 들어오면 배치는 그대로 두고 뿌리 색만 다시 채운다.
	mix(terrain.ColorBake ? terrain.ColorBake->generation.load(std::memory_order_acquire) : uint64{ 0 });
	return h;
}

bool TerrainUtility::GenerateFoliageInstances(const TerrainComponent& terrain, std::vector<TerrainFoliageInstance>& outInstances,
	const vec4* localRect)
{
	outInstances.clear();
	uint32 axisCount = 0;
	std::size_t sampleCount = 0;
	if (!TryGetHeightDataLayout(terrain, axisCount, sampleCount) ||
		terrain.Width <= 1e-4f || terrain.Length <= 1e-4f)
		return false;

	const f32 halfW = terrain.Width * 0.5f;
	const f32 halfL = terrain.Length * 0.5f;

	for (uint32 layerIdx = 0; layerIdx < static_cast<uint32>(terrain.FoliageLayers.size()); ++layerIdx)
	{
		const auto& rule = terrain.FoliageLayers[layerIdx];
		if (!rule.Enabled || !(rule.Density > 0.0f)) continue;
		if (rule.UseFoliageType && !GetFoliageType(rule)) continue;
		const auto& variants = GetFoliageAppearance(rule).ModelVariants;
		// Asset variants use the model node key as identity. Keep legacy array order unchanged.
		std::vector<uint32> variantOrder;
		if (rule.UseFoliageType && variants.size() > 1)
		{
			variantOrder.reserve(variants.size());
			for (uint32 i = 0; i < variants.size(); ++i)
				variantOrder.push_back(i);
			std::sort(variantOrder.begin(), variantOrder.end(),
				[&](uint32 a, uint32 b) { return variants[a].ModelRoot < variants[b].ModelRoot; });
		}

		const uint32 seed = rule.Seed + layerIdx * 131u;
		const uint32 variantSeed = Hash2D(terrain.TileX, terrain.TileZ, seed + 97u);
		const f32 density = std::clamp(rule.Density, 0.005f, 4.0f);
		const f32 spacing = 1.0f / std::sqrt(density);
		const uint32 cellsX = (std::max)(1u, static_cast<uint32>(std::ceil(terrain.Width / spacing)));
		const uint32 cellsZ = (std::max)(1u, static_cast<uint32>(std::ceil(terrain.Length / spacing)));
		const f32 stepX = terrain.Width / static_cast<f32>(cellsX);
		const f32 stepZ = terrain.Length / static_cast<f32>(cellsZ);
		const f32 minS = (std::max)(0.05f, rule.MinScale);
		const f32 maxS = (std::max)(minS, rule.MaxScale);
		const f32 minH = std::clamp(rule.MinHeight, 0.0f, 1.0f);
		const f32 maxH = std::clamp(rule.MaxHeight, minH, 1.0f);
		const f32 minSlope = std::clamp(rule.MinSlopeDeg, 0.0f, 90.0f);
		const f32 maxSlope = std::clamp(rule.MaxSlopeDeg, minSlope, 90.0f);
		const f32 minWeight = std::clamp(rule.MinLayerWeight, 0.0f, 1.0f);

		// 격자점 cx는 기준 위치 cx*stepX가 영역 [min, max) 안일 때 그 영역에 속한다. 같은 경계식이라 인접 영역과 겹치지 않는다.
		const auto firstIndex = [](f32 edge, f32 step, uint32 count)
			{ return static_cast<uint32>(std::clamp(std::ceil(edge / step), 0.0f, static_cast<f32>(count))); };
		const uint32 cx0 = localRect ? firstIndex(localRect->x, stepX, cellsX) : 0u;
		const uint32 cx1 = localRect ? firstIndex(localRect->z, stepX, cellsX) : cellsX;
		const uint32 cz0 = localRect ? firstIndex(localRect->y, stepZ, cellsZ) : 0u;
		const uint32 cz1 = localRect ? firstIndex(localRect->w, stepZ, cellsZ) : cellsZ;
		const uint32 limit = localRect ? (std::numeric_limits<uint32>::max)() : TerrainComponent::MaxFoliageInstancesPerLayer;

		uint32 emitted = 0;
		for (uint32 cz = cz0; cz < cz1 && emitted < limit; ++cz)
		{
			for (uint32 cx = cx0; cx < cx1 && emitted < limit; ++cx)
			{
				const uint32 h0 = Hash2D(static_cast<int32>(cx), static_cast<int32>(cz), seed);
				const uint32 h1 = Hash2D(static_cast<int32>(cx), static_cast<int32>(cz), seed + 17u);
				const uint32 h2 = Hash2D(static_cast<int32>(cx), static_cast<int32>(cz), seed + 53u);

				const f32 jx = static_cast<f32>(h0 & 0xFFFFu) / 65535.0f;
				const f32 jz = static_cast<f32>((h0 >> 16u) & 0xFFFFu) / 65535.0f;
				const f32 localX = -halfW + (static_cast<f32>(cx) + jx) * stepX;
				const f32 localZ = -halfL + (static_cast<f32>(cz) + jz) * stepZ;
				const f32 u = (localX + halfW) / terrain.Width;
				const f32 v = (localZ + halfL) / terrain.Length;

				const std::size_t index = FoliageSampleIndex(terrain, axisCount, u, v);
				if (IsFoliageBlockedByAttribute(terrain, axisCount, index))
					continue;
				const f32 weight = rule.ScaleDensityByLayerWeight
					? SampleInterpolatedFoliageLayerWeight(terrain, axisCount, u, v, rule.TargetTerrainLayer)
					: SampleFoliageLayerWeight(terrain, axisCount, index, rule.TargetTerrainLayer);
				if (weight < minWeight)
					continue;
				if (rule.ScaleDensityByLayerWeight && minWeight < 1.0f)
				{
					const f32 keepProbability = (weight - minWeight) / (1.0f - minWeight);
					// Yaw consumes the low half of this hash. Using the other half keeps position and yaw stable when toggled.
					const f32 densitySample = static_cast<f32>(h1 >> 16u) / 65536.0f;
					if (densitySample >= keepProbability)
						continue;
				}

				f32 normH = 0.0f, slopeDeg = 0.0f;
				vec3 localNormal(0.0f, 1.0f, 0.0f);
				if (!SampleTerrainSurfaceAtUV(terrain, axisCount, u, v, normH, localNormal, slopeDeg))
					continue;
				if (normH < minH || normH > maxH || slopeDeg < minSlope || slopeDeg > maxSlope)
					continue;

				TerrainFoliageInstance inst{};
				inst.LocalPosition = vec3(localX, normH * terrain.MaxHeight, localZ);
				inst.LocalNormal = ResolveFoliageAlignedNormal(localNormal, rule.AlignToNormal, rule.NormalAlignStrength);
				inst.Yaw = (static_cast<f32>(h1 & 0xFFFFu) / 65535.0f) * 6.2831853f;
				inst.Scale = glm::mix(minS, maxS, static_cast<f32>(h2 & 0xFFFFu) / 65535.0f);
				inst.LayerIndex = layerIdx;
				if (!variants.empty())
				{
					const auto hash = Hash2D(static_cast<int32>(cx), static_cast<int32>(cz), variantSeed);
					const auto index = static_cast<uint32>(hash % variants.size());
					inst.VariantIndex = variantOrder.empty() ? index : variantOrder[index];
				}
				outInstances.push_back(inst);
				++emitted;
			}
		}
	}
	return true;
}

uint32 TerrainUtility::ResnapFoliageInstances(const TerrainComponent& terrain, std::vector<TerrainFoliageInstance>& instances)
{
	uint32 axisCount = 0;
	std::size_t sampleCount = 0;
	if (!TryGetHeightDataLayout(terrain, axisCount, sampleCount) ||
		terrain.Width <= 1e-4f || terrain.Length <= 1e-4f)
		return 0u;

	const f32 halfW = terrain.Width * 0.5f;
	const f32 halfL = terrain.Length * 0.5f;
	uint32 removedCount = 0u;

	std::size_t writeIdx = 0;
	for (std::size_t readIdx = 0; readIdx < instances.size(); ++readIdx)
	{
		TerrainFoliageInstance inst = instances[readIdx];
		const f32 u = (inst.LocalPosition.x + halfW) / terrain.Width;
		const f32 v = (inst.LocalPosition.z + halfL) / terrain.Length;
		if (u < 0.0f || u > 1.0f || v < 0.0f || v > 1.0f ||
			IsFoliageBlockedByAttribute(terrain, axisCount, FoliageSampleIndex(terrain, axisCount, u, v)))
		{
			++removedCount;
			continue;
		}
		f32 normH = 0.0f, slopeDeg = 0.0f;
		vec3 localNormal(0.0f, 1.0f, 0.0f);
		if (!SampleTerrainSurfaceAtUV(terrain, axisCount, u, v, normH, localNormal, slopeDeg))
		{
			++removedCount;
			continue;
		}
		inst.LocalPosition.y = normH * terrain.MaxHeight;
		const bool hasLayer = inst.LayerIndex < terrain.FoliageLayers.size();
		const bool alignNormal = hasLayer ? terrain.FoliageLayers[inst.LayerIndex].AlignToNormal : true;
		const f32 alignStrength = hasLayer ? terrain.FoliageLayers[inst.LayerIndex].NormalAlignStrength : 1.0f;
		inst.LocalNormal = ResolveFoliageAlignedNormal(localNormal, alignNormal, alignStrength);
		instances[writeIdx++] = inst;
	}
	instances.resize(writeIdx);
	return removedCount;
}

namespace
{
	// 결정적 2D Voronoi(Worley F1) 노이즈 (0..1)
	float SampleVoronoi2D(float x, float z, uint32 seed)
	{
		const int32 ix = static_cast<int32>(std::floor(x));
		const int32 iz = static_cast<int32>(std::floor(z));
		float minDistSq = 10.0f;
		for (int32 dz = -1; dz <= 1; ++dz)
		{
			for (int32 dx = -1; dx <= 1; ++dx)
			{
				const int32 cx = ix + dx;
				const int32 cz = iz + dz;
				const uint32 h = Hash2D(cx, cz, seed);
				const float px = static_cast<float>(cx) + static_cast<float>(h & 0xFFFFu) / 65535.0f;
				const float pz = static_cast<float>(cz) + static_cast<float>((h >> 16u) & 0xFFFFu) / 65535.0f;
				const float rx = px - x;
				const float rz = pz - z;
				minDistSq = (std::min)(minDistSq, rx * rx + rz * rz);
			}
		}
		return std::clamp(std::sqrt(minDistSq), 0.0f, 1.0f);
	}

	float SampleWorldOpNoise(Engine::ETerrainProceduralOpType type, float wx, float wz, const Engine::TerrainProceduralOp& op)
	{
		const uint32 octaves = std::clamp(op.Octaves, 1u, 10u);
		const float lacunarity = std::clamp(op.Lacunarity, 1.1f, 4.0f);
		const float persistence = std::clamp(op.Persistence, 0.1f, 0.95f);
		float freq = std::clamp(op.Frequency, 0.0001f, 4.0f);
		float amp = 1.0f;
		float normSum = 0.0f;
		float accum = 0.0f;

		for (uint32 oct = 0; oct < octaves; ++oct)
		{
			const uint32 octSeed = op.Seed + oct * 97u;
			float s = 0.0f;
			if (type == Engine::ETerrainProceduralOpType::Voronoi)
			{
				s = 1.0f - SampleVoronoi2D(wx * freq, wz * freq, octSeed);
			}
			else
			{
				const float n = SampleValueNoise2D(wx * freq, wz * freq, octSeed);
				if (type == Engine::ETerrainProceduralOpType::Ridged)
					s = 1.0f - std::abs(n * 2.0f - 1.0f);
				else if (type == Engine::ETerrainProceduralOpType::Billow)
					s = std::abs(n * 2.0f - 1.0f);
				else
					s = n;
			}
			accum += s * amp;
			normSum += amp;
			freq *= lacunarity;
			amp *= persistence;
		}
		return normSum > 0.0f ? (accum / normSum) : 0.0f;
	}

	float ApplyOpBlend(float current, float sample, Engine::ETerrainOpBlendMode mode)
	{
		switch (mode)
		{
		case Engine::ETerrainOpBlendMode::Replace: return sample;
		case Engine::ETerrainOpBlendMode::Add: return current + sample;
		case Engine::ETerrainOpBlendMode::Subtract: return current - sample;
		case Engine::ETerrainOpBlendMode::Multiply: return current * sample;
		case Engine::ETerrainOpBlendMode::Min: return (std::min)(current, sample);
		case Engine::ETerrainOpBlendMode::Max: return (std::max)(current, sample);
		}
		return current;
	}

	float EvalRangeFactor(float value, float minVal, float maxVal, float falloff)
	{
		const float f = (std::max)(1e-4f, falloff);
		const float low = (value >= minVal) ? 1.0f : std::clamp(1.0f - (minVal - value) / f, 0.0f, 1.0f);
		const float high = (value <= maxVal) ? 1.0f : std::clamp(1.0f - (value - maxVal) / f, 0.0f, 1.0f);
		return low * high;
	}
}

TerrainProceduralRecipe TerrainUtility::MakeProceduralRecipePreset(uint32 presetIndex, uint32 seed)
{
	TerrainProceduralRecipe recipe{};
	if (presetIndex == 1u) // Canyon (도메인 워핑 + 테라스 협곡)
	{
		recipe.BaseHeight = 0.2f;
		TerrainProceduralOp warp{};
		warp.Type = ETerrainProceduralOpType::DomainWarp;
		warp.Seed = seed;
		warp.Frequency = 0.015f;
		warp.ParamA = 18.0f;
		recipe.Ops.push_back(warp);

		TerrainProceduralOp fbm{};
		fbm.Type = ETerrainProceduralOpType::Fbm;
		fbm.Blend = ETerrainOpBlendMode::Add;
		fbm.Seed = seed + 17u;
		fbm.Frequency = 0.02f;
		fbm.Octaves = 5;
		fbm.Amplitude = 0.65f;
		recipe.Ops.push_back(fbm);

		TerrainProceduralOp terrace{};
		terrace.Type = ETerrainProceduralOpType::Terrace;
		terrace.ParamA = 7.0f;
		terrace.Amplitude = 0.65f;
		recipe.Ops.push_back(terrace);
		return recipe;
	}
	if (presetIndex == 2u) // Archipelago (군도·해안)
	{
		recipe.BaseHeight = 0.04f;
		TerrainProceduralOp vor{};
		vor.Type = ETerrainProceduralOpType::Voronoi;
		vor.Blend = ETerrainOpBlendMode::Add;
		vor.Seed = seed;
		vor.Frequency = 0.012f;
		vor.Octaves = 2;
		vor.Amplitude = 0.55f;
		recipe.Ops.push_back(vor);

		TerrainProceduralOp detail{};
		detail.Type = ETerrainProceduralOpType::Billow;
		detail.Blend = ETerrainOpBlendMode::Add;
		detail.Seed = seed + 31u;
		detail.Frequency = 0.03f;
		detail.Octaves = 4;
		detail.Amplitude = 0.28f;
		recipe.Ops.push_back(detail);
		return recipe;
	}

	// 기본 0: Mountain (도메인 워핑 + Ridged 산맥 + 세밀 fBM + 열 침식)
	recipe.BaseHeight = 0.08f;
	TerrainProceduralOp warp{};
	warp.Type = ETerrainProceduralOpType::DomainWarp;
	warp.Seed = seed;
	warp.Frequency = 0.012f;
	warp.ParamA = 14.0f;
	recipe.Ops.push_back(warp);

	TerrainProceduralOp ridged{};
	ridged.Type = ETerrainProceduralOpType::Ridged;
	ridged.Blend = ETerrainOpBlendMode::Add;
	ridged.Seed = seed + 11u;
	ridged.Frequency = 0.016f;
	ridged.Octaves = 5;
	ridged.Amplitude = 0.68f;
	recipe.Ops.push_back(ridged);

	TerrainProceduralOp detail{};
	detail.Type = ETerrainProceduralOpType::Fbm;
	detail.Blend = ETerrainOpBlendMode::Add;
	detail.Seed = seed + 53u;
	detail.Frequency = 0.045f;
	detail.Octaves = 3;
	detail.Amplitude = 0.16f;
	recipe.Ops.push_back(detail);

	TerrainProceduralOp thermal{};
	thermal.Type = ETerrainProceduralOpType::ThermalErosion;
	thermal.ParamA = 36.0f; // TalusAngleDeg
	thermal.ParamB = 12.0f; // Iterations
	recipe.Ops.push_back(thermal);
	return recipe;
}

std::vector<TerrainBiomeRule> TerrainUtility::MakeDefaultBiomeRules()
{
	return MakeDefaultBiomeRules(TerrainComponent{});
}

std::vector<TerrainBiomeRule> TerrainUtility::MakeDefaultBiomeRules(const TerrainComponent& terrain)
{
	const uint32 cliffLayer = (std::min)(terrain.CliffLayerIndex, TerrainComponent::MaxLayers - 1u);
	const f32 startDeg = std::clamp(terrain.CliffStartSlopeDeg, 0.0f, 89.0f);
	const f32 endDeg = std::clamp((std::max)(startDeg + 0.1f, terrain.CliffEndSlopeDeg), 0.1f, 89.5f);
	const f32 walkableDeg = std::clamp(terrain.WalkableMaxSlopeDeg, 0.0f, 89.9f);

	std::vector<TerrainBiomeRule> rules;

	// 레이어 2(흙/모래): 저지대 해안·물가
	TerrainBiomeRule shore{};
	shore.TargetLayer = 2;
	shore.MinHeight = 0.0f; shore.MaxHeight = 0.22f; shore.HeightFalloff = 0.08f;
	shore.MinSlopeDeg = 0.0f; shore.MaxSlopeDeg = 35.0f; shore.SlopeFalloffDeg = 8.0f;
	shore.Weight = 1.0f;
	shore.MarkWaterBelowHeight = true; shore.WaterLevel = 0.14f;
	rules.push_back(shore);

	// 레이어 0(잔디): 평지·중지대
	TerrainBiomeRule grass{};
	grass.TargetLayer = 0;
	grass.MinHeight = 0.18f; grass.MaxHeight = 0.72f; grass.HeightFalloff = 0.10f;
	grass.MinSlopeDeg = 0.0f; grass.MaxSlopeDeg = 32.0f; grass.SlopeFalloffDeg = 8.0f;
	grass.Weight = 1.0f;
	rules.push_back(grass);

	// 절벽: 랜드스케이프/지형 절벽 설정과 이동 차단 경사를 공유한다(R4-1).
	TerrainBiomeRule cliff{};
	cliff.TargetLayer = cliffLayer;
	cliff.MinHeight = 0.0f; cliff.MaxHeight = 1.0f; cliff.HeightFalloff = 0.05f;
	cliff.MinSlopeDeg = startDeg; cliff.MaxSlopeDeg = 90.0f; cliff.SlopeFalloffDeg = (std::max)(1.0f, endDeg - startDeg);
	cliff.Weight = terrain.ApplyCliffLayer ? 1.35f : 0.0f;
	cliff.MarkBlockedAboveSlope = true; cliff.BlockedSlopeDeg = walkableDeg;
	rules.push_back(cliff);

	// 레이어 3(자갈/설원): 고지대 정상
	TerrainBiomeRule peak{};
	peak.TargetLayer = 3;
	peak.MinHeight = 0.68f; peak.MaxHeight = 1.0f; peak.HeightFalloff = 0.10f;
	peak.MinSlopeDeg = 0.0f; peak.MaxSlopeDeg = 42.0f; peak.SlopeFalloffDeg = 8.0f;
	peak.Weight = 1.15f;
	rules.push_back(peak);

	return rules;
}

std::vector<TerrainBiomeRule> TerrainUtility::MakeDefaultBiomeRules(const LandscapeComponent& landscape)
{
	TerrainComponent proxy;
	proxy.ApplyCliffLayer = landscape.ApplyCliffLayer;
	proxy.CliffLayerIndex = landscape.CliffLayerIndex;
	proxy.CliffStartSlopeDeg = landscape.CliffStartSlopeDeg;
	proxy.CliffEndSlopeDeg = landscape.CliffEndSlopeDeg;
	proxy.WalkableMaxSlopeDeg = landscape.WalkableMaxSlopeDeg;
	return MakeDefaultBiomeRules(proxy);
}

bool TerrainUtility::EvaluateProceduralRecipe(TerrainComponent& terrain, const TerrainProceduralRecipe& recipe, const vec2& worldOriginXZ)
{
	uint32 axisCount = 0;
	std::size_t sampleCount = 0;
	if (!TryGetGridLayout(terrain.Resolution, axisCount, sampleCount) ||
		terrain.Width <= 1e-4f || terrain.Length <= 1e-4f)
		return false;

	std::vector<f32> heights(sampleCount, std::clamp(recipe.BaseHeight, 0.0f, 1.0f));
	std::vector<vec2> sampleCoords(sampleCount);
	const f32 invRes = 1.0f / static_cast<f32>(terrain.Resolution);
	const f32 halfW = terrain.Width * 0.5f;
	const f32 halfL = terrain.Length * 0.5f;

	for (uint32 z = 0; z < axisCount; ++z)
	{
		const f32 wz = worldOriginXZ.y + (static_cast<f32>(z) * invRes * terrain.Length - halfL);
		for (uint32 x = 0; x < axisCount; ++x)
		{
			const f32 wx = worldOriginXZ.x + (static_cast<f32>(x) * invRes * terrain.Width - halfW);
			sampleCoords[static_cast<std::size_t>(z) * axisCount + x] = vec2(wx, wz);
		}
	}

	for (const auto& op : recipe.Ops)
	{
		if (!op.Enabled) continue;

		if (op.Type == ETerrainProceduralOpType::DomainWarp)
		{
			const f32 warpFreq = std::clamp(op.Frequency, 0.0001f, 2.0f);
			const f32 warpStrength = std::clamp(op.ParamA, 0.0f, 200.0f);
			for (std::size_t i = 0; i < sampleCount; ++i)
			{
				const vec2 p = sampleCoords[i];
				const f32 ox = (SampleValueNoise2D(p.x * warpFreq, p.y * warpFreq, op.Seed) * 2.0f - 1.0f) * warpStrength;
				const f32 oz = (SampleValueNoise2D(p.x * warpFreq + 31.7f, p.y * warpFreq + 17.3f, op.Seed + 101u) * 2.0f - 1.0f) * warpStrength;
				sampleCoords[i] = vec2(p.x + ox, p.y + oz);
			}
			continue;
		}

		if (op.Type == ETerrainProceduralOpType::Terrace)
		{
			const f32 steps = (std::max)(1.0f, op.ParamA > 0.0f ? op.ParamA : 8.0f);
			const f32 strength = std::clamp(op.Amplitude, 0.0f, 1.0f);
			for (f32& h : heights)
			{
				const f32 snapped = std::round(h * steps) / steps;
				h = std::clamp(glm::mix(h, snapped, strength), 0.0f, 1.0f);
			}
			continue;
		}

		if (op.Type == ETerrainProceduralOpType::Clamp)
		{
			const f32 lo = std::clamp(op.ParamA, 0.0f, 1.0f);
			const f32 hi = std::clamp(op.ParamB, lo, 1.0f);
			for (f32& h : heights) h = std::clamp(h, lo, hi);
			continue;
		}

		if (op.Type == ETerrainProceduralOpType::ThermalErosion || op.Type == ETerrainProceduralOpType::HydraulicErosion)
		{
			terrain.HeightData = heights;
			TerrainErosionParams ep{};
			ep.Seed = op.Seed;
			if (op.Type == ETerrainProceduralOpType::ThermalErosion)
			{
				ep.TalusAngleDeg = op.ParamA > 0.0f ? op.ParamA : 35.0f;
				ep.Iterations = op.ParamB > 0.0f ? static_cast<uint32>(op.ParamB) : 20u;
				ApplyThermalErosion(terrain, ep);
			}
			else
			{
				ep.Droplets = op.ParamA > 0.0f ? static_cast<uint32>(op.ParamA) : 4000u;
				ep.ErosionRate = op.ParamB > 0.0f ? op.ParamB : 0.3f;
				ApplyHydraulicErosion(terrain, ep);
			}
			heights = terrain.HeightData;
			continue;
		}

		const f32 amp = std::clamp(op.Amplitude, 0.0f, 2.0f);
		for (std::size_t i = 0; i < sampleCount; ++i)
		{
			const vec2 p = sampleCoords[i];
			const f32 sample = SampleWorldOpNoise(op.Type, p.x, p.y, op) * amp;
			heights[i] = std::clamp(ApplyOpBlend(heights[i], sample, op.Blend), 0.0f, 1.0f);
		}
	}

	terrain.HeightData.swap(heights);
	terrain.MarkHeightDirty();
	terrain.IsDataDirty = true;
	RebaseEditLayers(terrain);
	return true;
}

namespace
{
	struct RecipeEdge
	{
		double Height = 0.0;
		glm::dvec2 Gradient{ 0.0 };
		uint32 Count = 0;
	};
	using RecipeEdges = std::map<std::pair<int64, int64>, RecipeEdge>;

	auto RecipeVertex(const TerrainComponent& tile, uint32 x, uint32 z)
	{
		return std::pair{ static_cast<int64>(tile.TileX) * tile.Resolution + x,
			static_cast<int64>(tile.TileZ) * tile.Resolution + z };
	}

	template<typename Visit>
	void VisitRecipeBorder(const TerrainComponent& tile, Visit visit)
	{
		const uint32 last = tile.Resolution;
		for (uint32 i = 0; i <= last; ++i)
		{
			visit(i, 0u);
			visit(i, last);
			if (i == 0u || i == last) continue;
			visit(0u, i);
			visit(last, i);
		}
	}
}

static bool BakeTerrainBiomes(TerrainComponent& terrain, const std::vector<TerrainBiomeRule>& rules,
	bool preserveHoles, const RecipeEdges* edges)
{
	uint32 axisCount = 0;
	std::size_t sampleCount = 0;
	if (!TryGetHeightDataLayout(terrain, axisCount, sampleCount) || rules.empty())
		return false;

	TerrainUtility::EnsureLayerData(terrain);
	const uint8 holeAttr = static_cast<uint8>(ETerrainAttribute::Hole);
	const uint8 waterAttr = static_cast<uint8>(ETerrainAttribute::Water);
	const uint8 blockedAttr = static_cast<uint8>(ETerrainAttribute::Blocked);
	const uint8 noneAttr = static_cast<uint8>(ETerrainAttribute::None);

	for (uint32 z = 0; z < axisCount; ++z)
	{
		for (uint32 x = 0; x < axisCount; ++x)
		{
			const std::size_t idx = static_cast<std::size_t>(z) * axisCount + x;
			const f32 h = terrain.HeightData[idx];
			vec2 gradient;
			if (edges && (x == 0 || z == 0 || x == terrain.Resolution || z == terrain.Resolution))
			{
				const auto& edge = edges->at(RecipeVertex(terrain, x, z));
				gradient = vec2(edge.Gradient / static_cast<double>(edge.Count));
			}
			else
				gradient = ComputeVertexGradient(terrain, x, z, axisCount);
			const f32 ny = 1.0f / std::sqrt(1.0f + glm::dot(gradient, gradient));
			const f32 slopeDeg = glm::degrees(std::acos(std::clamp(ny, 0.0f, 1.0f)));

			float layerWeights[TerrainComponent::MaxLayers]{};
			bool markWater = false;
			bool markBlocked = false;

			for (const auto& rule : rules)
			{
				if (rule.TargetLayer >= TerrainComponent::MaxLayers) continue;
				const f32 hf = EvalRangeFactor(h, rule.MinHeight, rule.MaxHeight, rule.HeightFalloff);
				const f32 sf = EvalRangeFactor(slopeDeg, rule.MinSlopeDeg, rule.MaxSlopeDeg, rule.SlopeFalloffDeg);
				layerWeights[rule.TargetLayer] += hf * sf * (std::max)(0.0f, rule.Weight);

				if (rule.MarkWaterBelowHeight && h <= rule.WaterLevel) markWater = true;
				if (rule.MarkBlockedAboveSlope && slopeDeg >= rule.BlockedSlopeDeg) markBlocked = true;
			}

			float sum = 0.0f;
			for (float w : layerWeights) sum += w;
			if (sum <= 1e-5f) { layerWeights[0] = 1.0f; sum = 1.0f; }

			uint8* planes[2] = { terrain.SplatData.data() + idx * 4, terrain.SplatDataExtra.data() + idx * 4 };
			for (uint32 l = 0; l < TerrainComponent::MaxLayers; ++l)
				planes[l / 4][l % 4] = static_cast<uint8>(std::lround(std::clamp(layerWeights[l] / sum * 255.0f, 0.0f, 255.0f)));

			// World recipes cannot distinguish manually painted non-empty attributes from older bakes.
			const bool preserve = edges ? terrain.AttributeData[idx] != noneAttr :
				preserveHoles && terrain.AttributeData[idx] == holeAttr;
			if (!preserve)
			{
				if (markBlocked) terrain.AttributeData[idx] = blockedAttr;
				else if (markWater) terrain.AttributeData[idx] = waterAttr;
				else terrain.AttributeData[idx] = noneAttr;
			}
		}
	}

	terrain.MarkSplatDirty();
	terrain.MarkAttributeDirty();
	terrain.IsDataDirty = true;
	return true;
}

bool TerrainUtility::ApplyBiomeAutoSplat(TerrainComponent& terrain, const std::vector<TerrainBiomeRule>& rules, bool preserveHoles)
{
	return BakeTerrainBiomes(terrain, rules, preserveHoles, nullptr);
}

namespace
{
	// Only used across the preview/confirm interval, never written to a scene or terrain file.
	template<typename Settings>
	uint64 RecipeSettingsHash(uint64 hash, const Settings& settings)
	{
		hash = (hash ^ (settings.ApplyCliffLayer ? 1ULL : 0ULL)) * 1099511628211ULL;
		hash = (hash ^ settings.CliffLayerIndex) * 1099511628211ULL;
		for (f32 value : { settings.CliffStartSlopeDeg, settings.CliffEndSlopeDeg, settings.WalkableMaxSlopeDeg })
			hash = (hash ^ std::hash<f32>{}(value)) * 1099511628211ULL;
		return hash;
	}

	uint64 RecipeInputHash(const TerrainComponent& terrain)
	{
		uint64 hash = RecipeSettingsHash(TerrainUtility::ComputeFoliageConfigHash(terrain), terrain);
		const auto add = [&](const auto& values)
			{
				using Element = typename std::decay_t<decltype(values)>::value_type;
				const auto size = values.size() * sizeof(Element);
				const auto bytes = size ? std::string_view(reinterpret_cast<const char*>(values.data()), size) : std::string_view{};
				hash = (hash ^ std::hash<std::string_view>{}(bytes)) * 1099511628211ULL;
			};
		add(terrain.HeightData);
		add(terrain.BaseHeightData);
		add(terrain.SplatData);
		add(terrain.SplatDataExtra);
		add(terrain.AttributeData);
		for (const auto& layer : terrain.EditLayers)
		{
			add(layer.HeightDelta);
			hash = (hash ^ std::hash<f32>{}(layer.Weight)) * 1099511628211ULL;
			hash = (hash ^ (layer.Visible ? 1ULL : 0ULL)) * 1099511628211ULL;
		}
		return hash;
	}

	uint64 RecipeLandscapeHash(const LandscapeComponent& landscape)
	{
		TerrainComponent grid;
		grid.Width = landscape.TileWidth;
		grid.Length = landscape.TileLength;
		grid.MaxHeight = landscape.MaxHeight;
		grid.Resolution = landscape.TileResolution;
		grid.FoliageLayers = landscape.FoliageLayers;
		return RecipeSettingsHash(TerrainUtility::ComputeFoliageConfigHash(grid), landscape);
	}

	void CopyRecipeGrid(TerrainComponent& draft, const TerrainComponent& tile)
	{
		draft.TileX = tile.TileX;
		draft.TileZ = tile.TileZ;
		draft.Width = tile.Width;
		draft.Length = tile.Length;
		draft.MaxHeight = tile.MaxHeight;
		draft.Resolution = tile.Resolution;
	}

	bool CanGenerateRecipe(const TerrainComponent& tile)
	{
		return tile.TileStreamState == ETerrainTileStreamState::Loaded && !tile.IsTileManuallyUnloaded &&
			tile.Resolution > 0 && tile.Resolution <= TerrainComponent::MaxResolution &&
			std::isfinite(tile.Width) && tile.Width > 1e-4f && std::isfinite(tile.Length) && tile.Length > 1e-4f &&
			std::isfinite(tile.MaxHeight) && tile.MaxHeight > 0.f;
	}
}

bool TerrainUtility::PreviewWorldProceduralTiles(entt::registry& registry, entt::entity landscape,
	const TerrainProceduralRecipe& recipe, const std::vector<TerrainBiomeRule>& biomeRules,
	bool applyAutoSplat, TerrainWorldPreview& out)
{
	if (!std::isfinite(recipe.BaseHeight) || (landscape != entt::null && !registry.valid(landscape))) return false;
	const auto* owner = landscape == entt::null ? nullptr : registry.try_get<LandscapeComponent>(landscape);
	if (landscape != entt::null && !owner) return false;

	TerrainWorldPreview preview;
	preview.Owner = &registry;
	preview.Landscape = landscape;
	if (owner) preview.LandscapeHash = RecipeLandscapeHash(*owner);
	preview.ApplyAutoSplat = applyAutoSplat && !biomeRules.empty();
	for (auto [entity, tile] : registry.view<const TerrainComponent>().each())
	{
		if (FindOwningLandscape(registry, entity) != landscape) continue;
		if (!CanGenerateRecipe(tile)) return false;
		auto& result = preview.Tiles.emplace_back();
		result.Entity = entity;
		result.TileX = tile.TileX;
		result.TileZ = tile.TileZ;
		result.Resolution = tile.Resolution;
		result.InputHash = RecipeInputHash(tile);
	}
	if (preview.Tiles.empty()) return false;
	std::sort(preview.Tiles.begin(), preview.Tiles.end(), [](const auto& a, const auto& b)
		{
			return std::tie(a.TileZ, a.TileX) < std::tie(b.TileZ, b.TileX);
		});

	const auto& first = registry.get<TerrainComponent>(preview.Tiles.front().Entity);
	const uint32 axis = first.Resolution + 1u;
	const std::size_t count = static_cast<std::size_t>(axis) * axis;
	RecipeEdges edges;
	for (std::size_t i = 0; i < preview.Tiles.size(); ++i)
	{
		auto& result = preview.Tiles[i];
		const auto& tile = registry.get<TerrainComponent>(result.Entity);
		if (!tile.AttributeData.empty() && tile.AttributeData.size() != count) return false;
		if (tile.Resolution != first.Resolution || tile.Width != first.Width || tile.Length != first.Length ||
			tile.MaxHeight != first.MaxHeight || (i && result.TileX == preview.Tiles[i - 1].TileX &&
			result.TileZ == preview.Tiles[i - 1].TileZ))
			return false;

		TerrainComponent draft;
		CopyRecipeGrid(draft, tile);
		const vec2 origin(tile.TileX * tile.Width, tile.TileZ * tile.Length);
		if (!EvaluateProceduralRecipe(draft, recipe, origin)) return false;
		if (!tile.EditLayers.empty())
		{
			for (const auto& layer : tile.EditLayers)
				if (layer.HeightDelta.size() != count || !std::isfinite(layer.Weight)) return false;
			draft.BaseHeightData = draft.HeightData;
			draft.EditLayers = tile.EditLayers;
			RecompositeEditLayers(draft);
		}
		if (!std::all_of(draft.HeightData.begin(), draft.HeightData.end(), [](f32 h) { return std::isfinite(h); }))
			return false;
		result.HeightData.swap(draft.HeightData);
		result.BaseHeightData.swap(draft.BaseHeightData);
		VisitRecipeBorder(tile, [&](uint32 x, uint32 z)
			{
				auto& edge = edges[RecipeVertex(tile, x, z)];
				edge.Height += result.HeightData[z * axis + x];
				++edge.Count;
			});
	}

	// Resolve all contributors at once, including four-way corners. Only then sample the inward slopes.
	for (auto& result : preview.Tiles)
	{
		TerrainComponent draft;
		CopyRecipeGrid(draft, registry.get<TerrainComponent>(result.Entity));
		draft.HeightData.swap(result.HeightData);
		VisitRecipeBorder(draft, [&](uint32 x, uint32 z)
			{
				const auto& edge = edges.at(RecipeVertex(draft, x, z));
				draft.HeightData[z * axis + x] = static_cast<f32>(edge.Height / edge.Count);
			});
		if (preview.ApplyAutoSplat)
			VisitRecipeBorder(draft, [&](uint32 x, uint32 z)
				{
					auto& edge = edges.at(RecipeVertex(draft, x, z));
					edge.Gradient += glm::dvec2(ComputeVertexGradient(draft, x, z, axis));
				});
		result.HeightData.swap(draft.HeightData);
	}

	std::vector<TerrainFoliageInstance> candidates;
	for (auto& result : preview.Tiles)
	{
		const auto& tile = registry.get<TerrainComponent>(result.Entity);
		TerrainComponent draft;
		CopyRecipeGrid(draft, tile);
		draft.HeightData.swap(result.HeightData);
		draft.BaseHeightData.swap(result.BaseHeightData);
		draft.EditLayers = tile.EditLayers;
		if (tile.EditLayers.empty() && !tile.BaseHeightData.empty())
			draft.BaseHeightData = draft.HeightData;
		else
			RebaseEditLayers(draft);
		draft.AttributeData = tile.AttributeData;
		draft.FoliageLayers = owner ? owner->FoliageLayers : tile.FoliageLayers;
		if (preview.ApplyAutoSplat)
		{
			if (!BakeTerrainBiomes(draft, biomeRules, true, &edges)) return false;
		}
		else
		{
			draft.SplatData = tile.SplatData;
			draft.SplatDataExtra = tile.SplatDataExtra;
		}
		if (!GenerateFoliageInstances(draft, candidates)) return false;
		result.FoliageCounts.resize(draft.FoliageLayers.size());
		for (const auto& instance : candidates)
			++result.FoliageCounts[instance.LayerIndex];
		result.HeightData.swap(draft.HeightData);
		result.BaseHeightData.swap(draft.BaseHeightData);
		if (preview.ApplyAutoSplat)
		{
			result.SplatData.swap(draft.SplatData);
			result.SplatDataExtra.swap(draft.SplatDataExtra);
			result.AttributeData.swap(draft.AttributeData);
		}
	}
	out = std::move(preview);
	return true;
}

bool TerrainUtility::ApplyWorldProceduralPreview(entt::registry& registry, TerrainWorldPreview& preview)
{
	if (preview.Owner != &registry || preview.Tiles.empty()) return false;
	if (preview.Landscape != entt::null)
	{
		if (!registry.valid(preview.Landscape)) return false;
		const auto* owner = registry.try_get<LandscapeComponent>(preview.Landscape);
		if (!owner || RecipeLandscapeHash(*owner) != preview.LandscapeHash) return false;
	}
	std::size_t currentCount = 0;
	for (auto entity : registry.view<const TerrainComponent>())
		if (FindOwningLandscape(registry, entity) == preview.Landscape) ++currentCount;
	if (currentCount != preview.Tiles.size()) return false;

	const TerrainTilePreview* previous = nullptr;
	for (const auto& result : preview.Tiles)
	{
		if (previous && std::tie(previous->TileZ, previous->TileX) >= std::tie(result.TileZ, result.TileX))
			return false;
		previous = &result;
		if (!registry.valid(result.Entity) || FindOwningLandscape(registry, result.Entity) != preview.Landscape)
			return false;
		const auto* tile = registry.try_get<TerrainComponent>(result.Entity);
		if (!tile || !CanGenerateRecipe(*tile) || tile->TileX != result.TileX || tile->TileZ != result.TileZ ||
			tile->Resolution != result.Resolution || RecipeInputHash(*tile) != result.InputHash)
			return false;
		const std::size_t axis = result.Resolution + 1u;
		const std::size_t count = axis * axis;
		const bool hasBase = !tile->EditLayers.empty() || !tile->BaseHeightData.empty();
		const auto finiteHeight = [](f32 h) { return std::isfinite(h); };
		if (result.HeightData.size() != count || result.BaseHeightData.size() != (hasBase ? count : 0u) ||
			!std::all_of(result.HeightData.begin(), result.HeightData.end(), finiteHeight) ||
			!std::all_of(result.BaseHeightData.begin(), result.BaseHeightData.end(), finiteHeight))
			return false;
		if (preview.ApplyAutoSplat && (result.SplatData.size() != count * 4u ||
			result.SplatDataExtra.size() != count * 4u || result.AttributeData.size() != count))
			return false;
	}

	for (auto& result : preview.Tiles)
	{
		auto& tile = registry.get<TerrainComponent>(result.Entity);
		tile.HeightData.swap(result.HeightData);
		tile.BaseHeightData.swap(result.BaseHeightData);
		tile.MarkHeightDirty();
		if (preview.ApplyAutoSplat)
		{
			tile.SplatData.swap(result.SplatData);
			tile.SplatDataExtra.swap(result.SplatDataExtra);
			tile.AttributeData.swap(result.AttributeData);
			tile.MarkSplatDirty();
			tile.MarkAttributeDirty();
		}
		tile.IsDataDirty = true;
	}
	preview = {};
	return true;
}

uint32 TerrainUtility::GenerateWorldProceduralTiles(entt::registry& registry, entt::entity landscape, const TerrainProceduralRecipe& recipe,
	const std::vector<TerrainBiomeRule>& biomeRules, bool applyAutoSplat)
{
	TerrainWorldPreview preview;
	if (!PreviewWorldProceduralTiles(registry, landscape, recipe, biomeRules, applyAutoSplat, preview)) return 0u;
	const uint32 count = static_cast<uint32>(preview.Tiles.size());
	return ApplyWorldProceduralPreview(registry, preview) ? count : 0u;
}

bool TerrainUtility::LoadHeightmapFromFile(TerrainComponent& terrain, const std::wstring& filePath)
{
	uint32 vertexAxisCount = 0;
	std::size_t sampleCount = 0;
	if (!TryGetHeightmapSize(terrain.Resolution, vertexAxisCount, sampleCount)) return false;

	HeightImage image;
	if (!DecodeHeightImage(std::filesystem::path(filePath), image)) return false;

	// 이미지 해상도와 정점 그리드가 달라도 바이리니어 샘플링으로 맞춘다. 실패하면 기존 높이를 바꾸지 않는다.
	std::vector<f32> heights(sampleCount);
	const int imgW = image.Width;
	const int imgH = image.Height;
	const auto at = [&](int px, int py) { return image.Values[static_cast<std::size_t>(py) * imgW + px]; };
	for (uint32 z = 0; z < vertexAxisCount; ++z)
	{
		const float v = static_cast<float>(z) / static_cast<float>(vertexAxisCount - 1);
		const float srcY = v * static_cast<float>(imgH - 1);
		const int y0 = glm::clamp(static_cast<int>(srcY), 0, imgH - 1);
		const int y1 = glm::clamp(y0 + 1, 0, imgH - 1);
		const float ty = srcY - static_cast<float>(y0);

		for (uint32 x = 0; x < vertexAxisCount; ++x)
		{
			const float u = static_cast<float>(x) / static_cast<float>(vertexAxisCount - 1);
			const float srcX = u * static_cast<float>(imgW - 1);
			const int x0 = glm::clamp(static_cast<int>(srcX), 0, imgW - 1);
			const int x1 = glm::clamp(x0 + 1, 0, imgW - 1);
			const float tx = srcX - static_cast<float>(x0);
			heights[static_cast<std::size_t>(z) * vertexAxisCount + x] =
				glm::mix(glm::mix(at(x0, y0), at(x1, y0), tx), glm::mix(at(x0, y1), at(x1, y1), tx), ty);
		}
	}

	terrain.HeightData.swap(heights);
	terrain.MarkHeightDirty();
	terrain.IsDataDirty = true;
	RebaseEditLayers(terrain);
	return true;
}

bool TerrainUtility::SaveHeightmapToFile(const TerrainComponent& terrain, const std::wstring& filePath)
{
	uint32 vertexAxisCount = 0;
	std::size_t sampleCount = 0;
	if (!TryGetHeightDataLayout(terrain, vertexAxisCount, sampleCount)) return false;

	std::vector<uint16> samples(sampleCount);
	for (std::size_t i = 0; i < sampleCount; ++i)
	{
		const f32 height = terrain.HeightData[i];
		if (!std::isfinite(height)) return false;
		samples[i] = static_cast<uint16>(std::lround(glm::clamp(height, 0.0f, 1.0f) * 65535.0f));
	}

	// 확장자가 .raw·.r16이면 RAW(리틀 엔디언 uint16), 그 외에는 16비트 PNG로 쓴다.
	const std::filesystem::path path(filePath);
	std::vector<unsigned char> bytes;
	if (IsRawHeightmap(path))
	{
		bytes.resize(sampleCount * 2);
		for (std::size_t i = 0; i < sampleCount; ++i)
		{
			bytes[i * 2] = static_cast<unsigned char>(samples[i] & 0xFF);
			bytes[i * 2 + 1] = static_cast<unsigned char>(samples[i] >> 8);
		}
	}
	else if (!EncodeGray16Png(samples, static_cast<int>(vertexAxisCount), bytes))
	{
		return false;
	}

	std::ofstream file(path, std::ios::binary | std::ios::trunc);
	if (!file) return false;
	file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
	return static_cast<bool>(file.flush());
}

namespace
{
	// 정점당 channels바이트 배열을 최근접 샘플로 다른 해상도에 맞춘다.
	bool ResampleNearest(const std::vector<uint8>& source, uint32 channels, uint32 targetResolution, std::vector<uint8>& result)
	{
		uint32 targetAxis = 0;
		std::size_t targetCount = 0;
		if (channels == 0 || source.size() % channels != 0 || !TryGetHeightmapSize(targetResolution, targetAxis, targetCount))
			return false;
		const std::size_t sourceCount = source.size() / channels;
		const auto sourceAxis = static_cast<std::size_t>(std::llround(std::sqrt(static_cast<double>(sourceCount))));
		if (sourceAxis < 2 || sourceAxis * sourceAxis != sourceCount) return false;
		const std::size_t sourceResolution = sourceAxis - 1;

		std::vector<uint8> candidate(targetCount * channels);
		for (std::size_t z = 0; z < targetAxis; ++z)
		{
			const std::size_t sourceZ = (z * sourceResolution + targetResolution / 2) / targetResolution;
			for (std::size_t x = 0; x < targetAxis; ++x)
			{
				const std::size_t sourceX = (x * sourceResolution + targetResolution / 2) / targetResolution;
				std::copy_n(source.data() + (sourceZ * sourceAxis + sourceX) * channels, channels, candidate.data() + (z * targetAxis + x) * channels);
			}
		}
		result.swap(candidate);
		return true;
	}

	// 하나의 배열을 정해진 크기로 맞춘다. 비었거나 리샘플링할 수 없으면 기본값으로 채운다.
	bool FitLayerPlane(std::vector<uint8>& data, uint32 channels, uint32 resolution, std::size_t sampleCount, uint8 firstChannelDefault)
	{
		if (data.size() == sampleCount * channels) return false;
		if (data.empty() || !ResampleNearest(data, channels, resolution, data))
		{
			data.assign(sampleCount * channels, 0);
			if (firstChannelDefault != 0)
				for (std::size_t i = 0; i < sampleCount; ++i) data[i * channels] = firstChannelDefault;
		}
		return true;
	}
}

bool TerrainUtility::EnsureLayerData(TerrainComponent& terrain)
{
	uint32 axisCount = 0;
	std::size_t sampleCount = 0;
	if (!TryGetHeightmapSize(terrain.Resolution, axisCount, sampleCount)) return false;
	const bool splatChanged = FitLayerPlane(terrain.SplatData, TerrainComponent::LayersPerPlane, terrain.Resolution, sampleCount, 255);
	const bool extraChanged = FitLayerPlane(terrain.SplatDataExtra, TerrainComponent::LayersPerPlane, terrain.Resolution, sampleCount, 0);
	const bool attributeChanged = FitLayerPlane(terrain.AttributeData, 1, terrain.Resolution, sampleCount, 0);
	if (splatChanged || extraChanged) terrain.MarkSplatDirty();
	if (attributeChanged) terrain.MarkAttributeDirty();
	return splatChanged || extraChanged || attributeChanged;
}

bool TerrainUtility::ApplyPaint(TerrainComponent& terrain, const vec3& hitWorldPos, const glm::mat4& worldMatrix, uint32 targetLayer, f32 radius, f32 intensity, f32 falloff, const TerrainPaintMask& mask, bool mirrorX, bool mirrorZ)
{
	if (!(intensity > 0.0f) || targetLayer >= TerrainComponent::MaxLayers) return false;
	EnsureLayerData(terrain);

	const glm::mat4 invWorld = glm::inverse(worldMatrix);
	const vec3 baseLocal = vec3(invWorld * vec4(hitWorldPos, 1.0f));
	vec3 worldHits[4];
	uint32 hitCount = 0;
	worldHits[hitCount++] = hitWorldPos;
	if (mirrorX) worldHits[hitCount++] = vec3(worldMatrix * vec4(-baseLocal.x, baseLocal.y, baseLocal.z, 1.0f));
	if (mirrorZ) worldHits[hitCount++] = vec3(worldMatrix * vec4(baseLocal.x, baseLocal.y, -baseLocal.z, 1.0f));
	if (mirrorX && mirrorZ) worldHits[hitCount++] = vec3(worldMatrix * vec4(-baseLocal.x, baseLocal.y, -baseLocal.z, 1.0f));
	// 대칭 위치는 월드로 보냈다가 다시 로컬로 가져온다(기존 계산과 같은 값).
	vec3 locals[4];
	for (uint32 hi = 0; hi < hitCount; ++hi)
		locals[hi] = glm::vec3(glm::inverse(worldMatrix) * glm::vec4(worldHits[hi], 1.0f));

	std::optional<GridRect> dirty;
	if (!PaintSplat(MakeTerrainGrid(terrain), locals, hitCount, targetLayer, radius, intensity, falloff, mask, dirty)) return false;
	terrain.MarkSplatDirty(ToPixelRect(*dirty));
	terrain.IsDataDirty = true;
	return true;
}

bool TerrainUtility::ApplyPaint(TerrainRegionBuffer& region, const vec3& localPos, uint32 targetLayer, f32 radius, f32 intensity, f32 falloff, const TerrainPaintMask& mask)
{
	std::optional<GridRect> dirty;
	return PaintSplat(MakeRegionGrid(region), &localPos, 1u, targetLayer, radius, intensity, falloff, mask, dirty);
}

bool TerrainUtility::ApplyAttributePaint(TerrainComponent& terrain, const vec3& hitWorldPos, const glm::mat4& worldMatrix, uint8 attribute, f32 radius)
{
	EnsureLayerData(terrain);
	const vec3 local = glm::vec3(glm::inverse(worldMatrix) * glm::vec4(hitWorldPos, 1.0f));
	std::optional<GridRect> dirty;
	if (!PaintAttribute(MakeTerrainGrid(terrain), local, attribute, radius, dirty)) return false;
	terrain.MarkAttributeDirty(ToPixelRect(*dirty));
	terrain.IsDataDirty = true;
	return true;
}

bool TerrainUtility::ApplyAttributePaint(TerrainRegionBuffer& region, const vec3& localPos, uint8 attribute, f32 radius)
{
	std::optional<GridRect> dirty;
	return PaintAttribute(MakeRegionGrid(region), localPos, attribute, radius, dirty);
}

bool TerrainUtility::ApplyWaterBrush(TerrainComponent& terrain, const vec3& hitWorldPos, const glm::mat4& worldMatrix, ETerrainWaterBrushMode mode, f32 radius, f32 strength, f32 falloff, f32 dt)
{
	EnsureLayerData(terrain);
	uint32 axisCount = 0;
	std::size_t sampleCount = 0;
	if (!TryGetHeightDataLayout(terrain, axisCount, sampleCount)) return false;
	if (terrain.WaterHeightData.size() != sampleCount)
	{
		if (mode == ETerrainWaterBrushMode::EraseWater || mode == ETerrainWaterBrushMode::LowerWater) return false;
		terrain.WaterHeightData.assign(sampleCount, -1.0f);
	}
	const vec3 local = glm::vec3(glm::inverse(worldMatrix) * glm::vec4(hitWorldPos, 1.0f));
	std::optional<GridRect> attrDirty;
	if (!PaintWater(MakeTerrainGrid(terrain), local, mode, radius, strength, falloff, dt, attrDirty)) return false;
	if (attrDirty) terrain.MarkAttributeDirty(ToPixelRect(*attrDirty));
	terrain.MarkWaterDirty();
	terrain.IsDataDirty = true;
	return true;
}

bool TerrainUtility::ApplyWaterBrush(TerrainRegionBuffer& region, const vec3& localPos, ETerrainWaterBrushMode mode, f32 radius, f32 strength, f32 falloff, f32 dt)
{
	std::optional<GridRect> attrDirty;
	return PaintWater(MakeRegionGrid(region), localPos, mode, radius, strength, falloff, dt, attrDirty);
}

bool TerrainUtility::ResampleHeightData(const std::vector<f32>& source, uint32 sourceResolution,
	uint32 targetResolution, std::vector<f32>& result)
{
	uint32 sourceAxis = 0;
	uint32 targetAxis = 0;
	std::size_t sourceCount = 0;
	std::size_t targetCount = 0;

	if (!TryGetHeightmapSize(sourceResolution, sourceAxis, sourceCount) ||
		!TryGetHeightmapSize(targetResolution, targetAxis, targetCount) ||
		source.size() != sourceCount)
		return false;

	if (std::any_of(source.begin(), source.end(), [](f32 value) { return !std::isfinite(value); }))
		return false;

	std::vector<f32> candidate(targetCount);
	for (uint32 z = 0; z < targetAxis; ++z)
	{
		const f64 sourceZ = static_cast<f64>(z) * sourceResolution / targetResolution;
		const uint32 z0 = static_cast<uint32>(sourceZ);
		const uint32 z1 = std::min(z0 + 1, sourceResolution);
		const f64 tz = sourceZ - z0;
		const std::size_t row0 = static_cast<std::size_t>(z0) * sourceAxis;
		const std::size_t row1 = static_cast<std::size_t>(z1) * sourceAxis;

		for (uint32 x = 0; x < targetAxis; ++x)
		{
			const f64 sourceX = static_cast<f64>(x) * sourceResolution / targetResolution;
			const uint32 x0 = static_cast<uint32>(sourceX);
			const uint32 x1 = std::min(x0 + 1, sourceResolution);
			const f64 tx = sourceX - x0;

			const f64 top = source[row0 + x0] * (1.0 - tx) + source[row0 + x1] * tx;
			const f64 bottom = source[row1 + x0] * (1.0 - tx) + source[row1 + x1] * tx;
			const f32 height = static_cast<f32>(top * (1.0 - tz) + bottom * tz);
			if (!std::isfinite(height)) return false;

			candidate[static_cast<std::size_t>(z) * targetAxis + x] = height;
		}
	}

	result.swap(candidate);
	return true;
}

bool TerrainUtility::TryGetGridLayout(uint32 resolution, uint32& axisCount, std::size_t& sampleCount)
{
	// 지형 데이터 상한: 분할 1024(정점 1025). 파일 읽기·쓰기와 리소스 생성이 모두 이 검사를 거친다.
	if (resolution > TerrainComponent::MaxResolution) return false;
	TerrainGridMeshLayout layout;
	if (!TryGetTerrainGridMeshLayout(resolution, resolution, layout))
		return false;

	axisCount = layout.Columns;
	sampleCount = layout.VertexCount;
	return true;
}
