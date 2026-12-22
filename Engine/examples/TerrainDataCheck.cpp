#include "TerrainUtility.h"
#include "FoliageRenderData.h"
#include "RenderCommands.h"
#include "Collision.h"
#include "SplineComponent.h"
#include <algorithm>
#include <tuple>
#include <array>
#include <cmath>
#include <cstring>
#include <iostream>
#include <limits>
#include <vector>
#include "TerrainComponent.h"
#include "TerrainDataFile.h"
#include "IDComponent.h"
#include "TerrainLayerAsset.h"
#include "FoliageTypeAsset.h"
#include "ReflectionRegistry.h"
#include "ResourceManager.h"
#include "Functions.h"
#include <filesystem>
#include <fstream>
#include <memory>
#include <glm/gtc/matrix_transform.hpp>
#include "LandscapeComponent.h"
#include "LandscapeConversion.h"
#include "Scene.h"
#include "WorldComponents.h"
#include "TransformSystem.h"
#include "TerrainBrushLegacy.inl"

namespace
{
	int Fail(const char* message) { std::cerr << message << '\n'; return 1; }
	bool Near(float left, float right, float eps = 0.00001f) { return std::abs(left - right) < eps; }
	Engine::TerrainComponent MakeBrushTerrain()
	{
		Engine::TerrainComponent terrain;
		terrain.Width = 16.f;
		terrain.Length = 16.f;
		terrain.MaxHeight = 10.f;
		terrain.Resolution = 16;
		terrain.HeightData.assign(17 * 17, 0.25f);
		return terrain;
	}

	bool ChangedHeightsCovered(const std::vector<Engine::f32>& before, const Engine::TerrainComponent& terrain)
	{
		if (!terrain.IsDirty || before.size() != terrain.HeightData.size())
			return false;

		const auto axis = terrain.Resolution + 1;
		const auto& region = terrain.HeightDirtyRegion;

		if (region && (region->IsEmpty() || region->maxX > axis || region->maxY > axis))
			return false;

		bool changed = false;
		for (std::size_t index = 0; index < before.size(); ++index)
		{
			if (before[index] == terrain.HeightData[index]) continue;
			changed = true;

			const auto x = index % axis;
			const auto y = index / axis;

			if (region && (x < region->minX || x >= region->maxX ||
				y < region->minY || y >= region->maxY))
				return false;
		}

		return changed;
	}

	int CheckHeightDirtyRegions()
	{
		using namespace Engine;

		TerrainBrushParams brush;
		brush.Mode = ETerrainBrushMode::Raise;
		brush.Radius = 1.5f;
		brush.Strength = 2.f;
		const glm::mat4 world(1.f);

		// 한 번의 업로드 전에 떨어진 두 위치를 편집해도 변경이 모두 포함되어야 합니다.
		auto terrain = MakeBrushTerrain();
		const auto before = terrain.HeightData;

		if (!TerrainUtility::ApplyBrush(terrain, vec3(-5.f, 0.f, -5.f), world, brush, 0.25f) ||
			!TerrainUtility::ApplyBrush(terrain, vec3(3.f, 0.f, 4.f), world, brush, 0.25f) ||
			!terrain.HeightDirtyRegion || !ChangedHeightsCovered(before, terrain))
			return Fail("Merged brush region omitted changed heights.");

		// 전체 갱신 요청은 뒤이은 부분 편집으로 축소되면 안 됩니다.
		const auto beforeFull = terrain.HeightData;
		terrain.MarkHeightDirty();

		if (!TerrainUtility::ApplyBrush(terrain, vec3(0.f), world, brush, 0.25f) ||
			terrain.HeightDirtyRegion || !ChangedHeightsCovered(beforeFull, terrain))
			return Fail("Partial edit replaced a pending full upload.");

		// 마지막 행과 열을 포함한 네 모서리에서 최대 좌표 처리 오류를 검사합니다.
		const vec3 corners[] = {
			vec3(-8.f, 0.f, -8.f), vec3(8.f, 0.f, -8.f),
			vec3(-8.f, 0.f, 8.f), vec3(8.f, 0.f, 8.f)
		};

		for (const auto& corner : corners)
		{
			auto edgeTerrain = MakeBrushTerrain();
			const auto edgeBefore = edgeTerrain.HeightData;

			if (!TerrainUtility::ApplyBrush(edgeTerrain, corner, world, brush, 0.25f) ||
				!edgeTerrain.HeightDirtyRegion || !ChangedHeightsCovered(edgeBefore, edgeTerrain))
				return Fail("Corner brush region omitted changed heights.");
		}

		// 이미 최대 높이라 실제 변화가 없다면 업로드를 요청하지 않아야 합니다.
		auto saturated = MakeBrushTerrain();
		std::fill(saturated.HeightData.begin(), saturated.HeightData.end(), 1.f);

		if (TerrainUtility::ApplyBrush(saturated, vec3(0.f), world, brush, 0.25f) ||
			saturated.IsDirty || saturated.HeightDirtyRegion)
			return Fail("Unchanged terrain requested an upload.");

		return 0;
	}

	int CheckRiverSurfaceMesh()
	{
		using namespace Engine;
		const auto release = [](Mesh* mesh) { if (mesh) { mesh->Free(); delete mesh; } };
		SplineComponent spline;
		spline.Closed = false;
		spline.Points = { SplinePoint{vec3(0.f, 8.f, 0.f)}, SplinePoint{vec3(0.f, 4.f, 4.f)}, SplinePoint{vec3(0.f, 0.f, 8.f)} };
		std::vector<std::vector<vec3>> outlines;
		std::unique_ptr<Mesh, decltype(release)> mesh(TerrainUtility::CreateRiverSplineMesh(spline, mat4(1.f), 4.f, 2.f, 8, &outlines), release);
		if (!mesh || mesh->GetVertexCount() != 45 || mesh->GetIndexCount() != 192 || outlines.size() != 1 || outlines[0].size() != 24)
			return Fail("River cross-section topology is incorrect.");
		const auto& pos = mesh->GetRawStreamData(EMeshStream::Position);
		const auto& mat = mesh->GetRawStreamData(EMeshStream::Material);
		auto p = [&](uint32 i) { VertexPosition v{}; std::memcpy(&v, pos.data() + i * sizeof(v), sizeof(v)); return v.position; };
		auto m = [&](uint32 i) { VertexMaterial v{}; std::memcpy(&v, mat.data() + i * sizeof(v), sizeof(v)); return v; };
		if (glm::length(p(2) - spline.Points.front().Position) > 0.0001f || glm::length(p(42) - spline.Points.back().Position) > 0.0001f)
			return Fail("River must preserve the spline centerline.");
		if (!(m(2).color.a > 0.f && m(2).color.a < 0.5f && m(22).color.a == 0.f &&
			m(0).texCoord.x == 0.f && m(2).texCoord.x == 0.5f && m(4).texCoord.x == 1.f))
			return Fail("River endpoint blend and cross-section UV contract is incorrect.");
		if (glm::length(p(0) - outlines[0][0]) > 0.0001f || glm::length(p(4) - outlines[0][20]) > 0.0001f || glm::length(p(1) - outlines[0].back()) > 0.0001f)
			return Fail("River skirt outlines must match the surface boundary.");
		const auto& ib = mesh->GetRawIndexData();
		for (uint32 n = 0; n < mesh->GetIndexCount(); n += 3)
		{
			std::array<uint32, 3> tri{};
			std::memcpy(tri.data(), ib.data() + n * sizeof(uint32), 3 * sizeof(uint32));
			if (std::any_of(tri.begin(), tri.end(), [](uint32 i) { return i >= 45u; }) ||
				glm::length(glm::cross(p(tri[1]) - p(tri[0]), p(tri[2]) - p(tri[0]))) < 1e-6f)
				return Fail("River contains invalid or degenerate triangles.");
		}
		return 0;
	}

	int CheckRectangularGridMesh()
	{
		using namespace Engine;

		const auto release = [](Mesh* mesh)
			{
				mesh->Free();
				delete mesh;
			};

		std::unique_ptr<Mesh, decltype(release)> grid(TerrainUtility::CreateGridMesh(2.0f, 3.0f, 2, 3, true), release);
		if (!grid || grid->GetVertexCount() != 12 || grid->GetIndexCount() != 36 ||
			grid->GetIndexStride() != sizeof(uint32))
			return Fail("Rectangular grid has incorrect buffer dimensions.");

		const auto& raw = grid->GetRawIndexData();
		if (raw.size() != 36 * sizeof(uint32))
			return Fail("Rectangular grid index buffer has an incorrect byte count.");

		std::array<uint32, 6> lastCell{};
		std::memcpy(lastCell.data(), raw.data() + 30 * sizeof(uint32), sizeof(lastCell));
		if (lastCell != std::array<uint32, 6>{ 7, 8, 10, 8, 11, 10 })
			return Fail("Rectangular grid row stride or reversed winding is incorrect.");

		std::unique_ptr<Mesh, decltype(release)> legacy(TerrainUtility::CreateGridMesh(2.0f, 2.0f, 2), release);
		if (!legacy || legacy->GetVertexCount() != 9 || legacy->GetIndexCount() != 24 ||
			legacy->GetRawIndexData().size() != 24 * sizeof(uint32))
			return Fail("Legacy square grid dimensions changed.");

		std::array<uint32, 6> firstCell{};
		std::memcpy(firstCell.data(), legacy->GetRawIndexData().data(), sizeof(firstCell));
		if (firstCell != std::array<uint32, 6>{ 0, 3, 1, 1, 3, 4 })
			return Fail("Legacy square grid winding changed.");

		return 0;
	}
}

// .bamterrain 저장 왕복: 한글 경로, R16 양자화 오차, 손상·불일치 입력 거부
int CheckTerrainDataFile()
{
	using namespace Engine;
	const auto folder = std::filesystem::temp_directory_path() / L"BamTerrainDataCheck";
	std::error_code ec;
	std::filesystem::remove_all(folder, ec);
	std::filesystem::create_directories(folder, ec);
	const auto path = folder / L"지형_데이터.bamterrain";

	const uint32 resolution = 4;
	const std::size_t samples = 25;
	std::vector<f32> heights(samples);
	std::vector<uint8> splat(samples * 4);
	for (std::size_t i = 0; i < samples; ++i)
	{
		heights[i] = static_cast<f32>(i) / static_cast<f32>(samples - 1);
		splat[i * 4] = static_cast<uint8>(i * 10);
		splat[i * 4 + 3] = 200;
	}
	heights[3] = 1.5f; // 범위 밖 값은 저장할 때 잘린다

	if (!TerrainDataFile::Write(path, { resolution, heights, splat })) return Fail("Terrain data write failed for a UTF-8 path.");
	if (std::filesystem::exists(std::filesystem::path(path) += L".tmp")) return Fail("Terrain data write left its temporary file.");

	TerrainDataContent content;
	if (!TerrainDataFile::Read(path, content) || content.Resolution != resolution || content.Heights.size() != samples || content.Splat != splat)
		return Fail("Terrain data round trip changed the layout or splat weights.");
	for (std::size_t i = 0; i < samples; ++i)
	{
		const f32 expected = std::clamp(heights[i], 0.0f, 1.0f);
		if (std::abs(content.Heights[i] - expected) > 1.0f / 65535.0f)
			return Fail("Terrain height round trip exceeded R16 precision.");
	}

	if (TerrainDataFile::Write(folder / L"bad.bamterrain", { resolution, std::vector<f32>(samples - 1), splat }))
		return Fail("Terrain data write accepted a height count that does not match the resolution.");
	if (TerrainDataFile::Write(folder / L"bad.bamterrain", { resolution, heights, std::vector<uint8>(samples * 3) }))
		return Fail("Terrain data write accepted a splat size that does not match the resolution.");

	// 잘린 파일과 매직이 다른 파일은 거부하고 out을 바꾸지 않는다.
	const auto truncated = folder / L"truncated.bamterrain";
	std::filesystem::copy_file(path, truncated, ec);
	std::filesystem::resize_file(truncated, std::filesystem::file_size(truncated) - 1, ec);
	const auto corrupt = folder / L"corrupt.bamterrain";
	std::filesystem::copy_file(path, corrupt, ec);
	{
		std::fstream file(corrupt, std::ios::binary | std::ios::in | std::ios::out);
		file.put('X');
	}
	TerrainDataContent untouched;
	untouched.Resolution = 99;
	if (TerrainDataFile::Read(truncated, untouched) || TerrainDataFile::Read(corrupt, untouched) ||
		TerrainDataFile::Read(folder / L"missing.bamterrain", untouched) || untouched.Resolution != 99)
		return Fail("Corrupt, truncated or missing terrain data was accepted or changed the destination.");

	const auto defaultPath = TerrainDataFile::MakeDefaultPath(folder / L"Level.bamscene.json", 0xABCull);
	if (defaultPath.filename() != L"Level_Terrain_0000000000000ABC.bamterrain")
		return Fail("Default terrain data path must use the scene name and entity ID.");

	std::filesystem::remove_all(folder, ec);
	return 0;
}

// T2-a: 8레이어·속성 맵 저장 왕복, v1 파일 호환, 해상도 상한, 이동·회전한 지형의 페인트 위치
int CheckLayersAndAttributes()
{
	using namespace Engine;
	const auto folder = std::filesystem::temp_directory_path() / L"BamTerrainLayerCheck";
	std::error_code ec;
	std::filesystem::remove_all(folder, ec);
	std::filesystem::create_directories(folder, ec);

	// 해상도 상한: 1024까지 허용, 1025는 거부
	uint32 axis = 0;
	std::size_t samples = 0;
	if (!TerrainUtility::TryGetGridLayout(TerrainComponent::MaxResolution, axis, samples) || axis != 1025 ||
		TerrainUtility::TryGetGridLayout(TerrainComponent::MaxResolution + 1, axis, samples))
		return Fail("Terrain resolution must allow 1024 divisions (1025 vertices) and reject more.");

	// v2 왕복: 레이어 4~7과 속성 맵(Blocked·Hole 포함)이 보존된다
	TerrainDataContent content{ 2, std::vector<f32>(9, 0.25f), std::vector<uint8>(36, 10), std::vector<uint8>(36, 20), std::vector<uint8>(9, 0) };
	content.Attributes[4] = static_cast<uint8>(ETerrainAttribute::Blocked);
	content.Attributes[5] = static_cast<uint8>(ETerrainAttribute::Hole);
	content.SplatExtra[7] = 99;
	TerrainDataContent read;
	if (!TerrainDataFile::Write(folder / L"v2.bamterrain", content) || !TerrainDataFile::Read(folder / L"v2.bamterrain", read) ||
		read.Splat != content.Splat || read.SplatExtra != content.SplatExtra || read.Attributes != content.Attributes)
		return Fail("Terrain data v2 must round-trip layers 4-7 and the attribute map.");

	// v1 파일(채널 4, 속성 없음)을 직접 만들어 읽는다: 레이어 4~7·속성은 0
	{
		std::ofstream v1(folder / L"v1.bamterrain", std::ios::binary);
		const char magic[8] = { 'B', 'A', 'M', 'T', 'E', 'R', 'R', '\0' };
		const uint32 fields[4] = { 1, 1, 1, 4 }; // 버전 1, 해상도 1, R16, 채널 4
		v1.write(magic, 8);
		v1.write(reinterpret_cast<const char*>(fields), sizeof(fields));
		const uint16 heights[4] = { 0, 65535, 0, 65535 };
		v1.write(reinterpret_cast<const char*>(heights), sizeof(heights));
		const uint8 splat[16] = { 255, 0, 0, 0, 0, 255, 0, 0, 255, 0, 0, 0, 0, 0, 255, 0 };
		v1.write(reinterpret_cast<const char*>(splat), sizeof(splat));
	}
	if (!TerrainDataFile::Read(folder / L"v1.bamterrain", read) || read.Resolution != 1 || read.Splat.size() != 16 || read.Splat[5] != 255 ||
		read.SplatExtra != std::vector<uint8>(16, 0) || read.Attributes != std::vector<uint8>(4, 0) || std::abs(read.Heights[1] - 1.0f) > 1e-6f)
		return Fail("Terrain data v1 files must still load with empty layers 4-7 and attributes.");

	// 페인트: 지형을 (100, 0, 50)으로 옮기고 Y축으로 90도 돌린 뒤 로컬 (+4, 0, 0) 위치에 레이어 6을 칠한다
	TerrainComponent terrain;
	terrain.Width = 16.f;
	terrain.Length = 16.f;
	terrain.Resolution = 4; // 정점 간격 4
	terrain.HeightData.assign(25, 0.f);
	const glm::mat4 world = glm::rotate(glm::translate(glm::mat4(1.0f), glm::vec3(100.f, 0.f, 50.f)), glm::radians(90.0f), glm::vec3(0.f, 1.f, 0.f));
	const glm::vec3 hit = glm::vec3(world * glm::vec4(4.f, 0.f, 0.f, 1.f));
	if (!TerrainUtility::ApplyPaint(terrain, hit, world, 6, 1.0f, 1.0f, 1.0f))
		return Fail("Painting a moved and rotated terrain must change the vertex under the cursor.");
	const std::size_t underCursor = 2 * 5 + 3; // 로컬 x=+4 → 열 3, z=0 → 행 2
	const std::size_t origin = 2 * 5 + 2;
	// 레이어 0이 255에서 시작하므로 레이어 6에 255를 더한 뒤 정규화하면 둘 다 약 128이 된다.
	if (terrain.SplatDataExtra.size() != 100 || terrain.SplatDataExtra[underCursor * 4 + 2] < 120 || terrain.SplatData[underCursor * 4] > 135 ||
		terrain.SplatDataExtra[origin * 4 + 2] != 0 || terrain.SplatData[origin * 4] != 255 || !terrain.IsDataDirty)
		return Fail("Layer 6 paint must land on the local vertex under the cursor, not the world-space position.");
	int sum = 0;
	for (int c = 0; c < 4; ++c) sum += terrain.SplatData[underCursor * 4 + c] + terrain.SplatDataExtra[underCursor * 4 + c];
	if (std::abs(sum - 255) > 4)
		return Fail("Painted layer weights across 8 layers must stay normalized to 255.");

	if (!TerrainUtility::ApplyAttributePaint(terrain, hit, world, static_cast<uint8>(ETerrainAttribute::Water), 1.0f) ||
		terrain.AttributeData.size() != 25 || terrain.AttributeData[underCursor] != static_cast<uint8>(ETerrainAttribute::Water) || terrain.AttributeData[origin] != 0 ||
		!terrain.IsAttributeDirty)
		return Fail("Attribute paint must mark only the vertices under the cursor.");
	if (TerrainUtility::ApplyAttributePaint(terrain, hit, world, static_cast<uint8>(ETerrainAttribute::Water), 1.0f))
		return Fail("Repainting the same attribute must report no change.");

	// 수면 분지 채우기(R6c-1b): 둘레가 높은 3×3 분지 두 개. 첫 분지 가운데 (2, 2)를 반경 2로 칠한다(채우기 반경 8).
	{
		TerrainComponent basin;
		basin.Width = 16.f;
		basin.Length = 16.f;
		basin.Resolution = 8; // 정점 간격 2
		basin.MaxHeight = 10.f;
		basin.HeightData.assign(81, 0.5f);
		const auto at = [](int x, int z) { return static_cast<std::size_t>(z) * 9 + static_cast<std::size_t>(x); };
		for (int z = 1; z <= 3; ++z)
			for (int x = 1; x <= 3; ++x) { basin.HeightData[at(x, z)] = 0.1f; basin.HeightData[at(x + 4, z + 4)] = 0.1f; }
		const auto bowlIs = [&](int ox, int oz, float expected)
			{
				for (int z = 1; z <= 3; ++z)
					for (int x = 1; x <= 3; ++x)
						if (std::abs(basin.WaterHeightData[at(x + ox, z + oz)] - expected) > 1e-5f) return false;
				return true;
			};
		const glm::mat4 identity(1.0f);
		const glm::vec3 center(-4.f, 0.f, -4.f);
		const uint8 waterAttr = static_cast<uint8>(ETerrainAttribute::Water);
		// 모서리 (1, 1)은 가운데에서 2.8 떨어져 브러시 반경 밖이지만 이어진 분지라 같이 찬다.
		if (!TerrainUtility::ApplyWaterBrush(basin, center, identity, ETerrainWaterBrushMode::RaiseWater, 2.f, 1.f, 1.f, 0.1f))
			return Fail("Raise water on a dry basin must report a change.");
		const float level = basin.WaterHeightData[at(2, 2)];
		if (!(level > 0.1f) || !bowlIs(0, 0, level) || basin.WaterHeightData[at(0, 0)] != -1.f || !bowlIs(4, 4, -1.f) || basin.AttributeData[at(1, 1)] != waterAttr)
			return Fail("Raise water must fill the connected basin beyond the brush radius to one level and stop at the rim.");
		basin.WaterHeightData[at(1, 1)] = 0.3f; // 예전 브러시가 남긴 계단
		if (!TerrainUtility::ApplyWaterBrush(basin, center, identity, ETerrainWaterBrushMode::FlattenWater, 2.f, 1.f, 1.f, 0.1f) || !bowlIs(0, 0, level))
			return Fail("Flatten water must bring a stepped basin back to the clicked level.");
		// 반경 0.25(채우기 반경 1)는 정점 간격 2보다 작아 마른 땅으로는 못 번지지만, 이어진 물은 반경 밖까지 같이 오른다.
		if (!TerrainUtility::ApplyWaterBrush(basin, center, identity, ETerrainWaterBrushMode::RaiseWater, 0.25f, 1.f, 1.f, 0.1f) ||
			!(basin.WaterHeightData[at(2, 2)] > level) || !bowlIs(0, 0, basin.WaterHeightData[at(2, 2)]))
			return Fail("Raising inside existing water must move the whole connected water, even beyond the fill radius.");
		if (!TerrainUtility::ApplyWaterBrush(basin, center, identity, ETerrainWaterBrushMode::LowerWater, 2.f, 10.f, 1.f, 0.1f) || !bowlIs(0, 0, -1.f) ||
			basin.AttributeData[at(1, 1)] == waterAttr)
			return Fail("Lowering water below the basin floor must dry the whole basin and clear the water attribute.");
	}

	// ETerrainAttribute::Hole 페인트 및 재페인트 판정
	terrain.IsAttributeDirty = false;
	if (!TerrainUtility::ApplyAttributePaint(terrain, hit, world, static_cast<uint8>(ETerrainAttribute::Hole), 1.0f) ||
		terrain.AttributeData[underCursor] != static_cast<uint8>(ETerrainAttribute::Hole) || terrain.AttributeData[origin] != 0 ||
		!terrain.IsAttributeDirty || !terrain.IsDataDirty)
		return Fail("Hole attribute paint must mark only the vertices under the cursor and set dirty flags.");
	if (TerrainUtility::ApplyAttributePaint(terrain, hit, world, static_cast<uint8>(ETerrainAttribute::Hole), 1.0f))
		return Fail("Repainting the Hole attribute must report no change.");

	// 해상도가 바뀌면 레이어 4~7·속성 맵도 새 크기로 맞춘다
	terrain.Resolution = 8;
	TerrainUtility::EnsureLayerData(terrain);
	if (terrain.SplatData.size() != 324 || terrain.SplatDataExtra.size() != 324 || terrain.AttributeData.size() != 81)
		return Fail("Layer planes and the attribute map must follow a resolution change.");

	std::filesystem::remove_all(folder, ec);
	return 0;
}

// 지형 레이어 에셋: 설정 저장 왕복(한글 파일명), 파일의 키·경로가 등록 식별자를 덮어쓰지 않음, 표시 이름·확장자 판정
int CheckFoliageTypeAsset(const std::filesystem::path& folder)
{
	using namespace Engine;
	auto terrain = MakeBrushTerrain();
	TerrainUtility::EnsureLayerData(terrain);
	auto& rule = terrain.FoliageLayers.emplace_back();
	rule.Seed = 2026u;
	rule.Density = 0.5f;
	std::vector<TerrainFoliageInstance> legacy, typed, reordered;
	if (!TerrainUtility::GenerateFoliageInstances(terrain, legacy) || legacy.empty())
		return Fail("Legacy foliage baseline was empty.");
	rule.UseFoliageType = true;
	if (!TerrainUtility::GenerateFoliageInstances(terrain, typed) || !typed.empty())
		return Fail("Missing foliage type must not fall back to the inline layer.");

	const auto path = folder / L"식생.bamfoliage.json";
	FoliageTypeSettings settings;
	settings.ModelVariants.resize(2);
	settings.ModelVariants[0].ModelRoot = L"A";
	settings.ModelVariants[0].UseAuthoredLod2 = true;
	settings.ModelVariants[1].ModelRoot = L"B";
	settings.CullDistance = 77.f;
	auto& manager = ResourceManager::Get();
	auto* source = FoliageTypeAsset::CreateEmpty();
	const bool saved = source && source->SetSettings(settings) && source->SaveToFile(path);
	if (source) manager.DestroyResource(source);
	if (!saved) return Fail("Foliage type save failed.");

	FoliageTypeCreateDesc desc;
	desc.Key = L"Project://Test/FoliageType";
	desc.Path = path.wstring();
	rule.TypeHandle = manager.AddResource<FoliageTypeAsset>(desc.Key, FoliageTypeAsset::Create(&desc));
	auto* type = rule.TypeHandle.Get();
	if (!type || type->GetSettings().ModelVariants.size() != 2 || type->GetSettings().CullDistance != 77.f ||
		!type->GetSettings().ModelVariants[0].UseAuthoredLod2 || type->GetSettings().ModelVariants[1].UseAuthoredLod2 ||
		type->GetKey() != NormalizePath(desc.Key))
		return Fail("Foliage type settings or loader identity did not survive reload.");
	if (!TerrainUtility::GenerateFoliageInstances(terrain, typed) || typed.size() != legacy.size())
		return Fail("A shared appearance changed placement count.");
	const auto hash = TerrainUtility::ComputeFoliageConfigHash(terrain);
	rule.CullDistance = 99.f;
	if (hash != TerrainUtility::ComputeFoliageConfigHash(terrain))
		return Fail("Inactive inline appearance invalidated the shared type.");
	std::swap(settings.ModelVariants[0], settings.ModelVariants[1]);
	if (!type->SetSettings(settings) || hash == TerrainUtility::ComputeFoliageConfigHash(terrain) ||
		!TerrainUtility::GenerateFoliageInstances(terrain, reordered) || reordered.size() != typed.size())
		return Fail("Foliage type edit was not propagated.");
	for (std::size_t i = 0; i < typed.size(); ++i)
	{
		if (legacy[i].LocalPosition != typed[i].LocalPosition || legacy[i].Yaw != typed[i].Yaw ||
			legacy[i].Scale != typed[i].Scale || typed[i].LocalPosition != reordered[i].LocalPosition ||
			typed[i].VariantIndex > 1u || reordered[i].VariantIndex != 1u - typed[i].VariantIndex)
			return Fail("Reordering a shared type changed the selected node or placement.");
	}
	settings.ModelVariants[1].ModelRoot = settings.ModelVariants[0].ModelRoot;
	if (type->SetSettings(settings) || type->GetSettings().ModelVariants[1].ModelRoot != L"A")
		return Fail("Duplicate node keys must be rejected without replacing settings.");
	rule.UseFoliageType = false;
	if (!TerrainUtility::GenerateFoliageInstances(terrain, reordered) || reordered.size() != legacy.size())
		return Fail("Disabling the type must restore inline placement.");
	return 0;
}

int CheckTerrainLayerAsset()
{
	using namespace Engine;
	struct Scope
	{
		bool Reflection = ReflectionRegistry::Create() != nullptr;
		bool Resources = ResourceManager::Create();
		~Scope()
		{
			if (Resources) ResourceManager::Destroy();
			if (Reflection) ReflectionRegistry::Destroy();
		}
	} scope;
	if (!scope.Reflection || !scope.Resources) return Fail("Reflection or resource manager creation failed.");

	const auto folder = std::filesystem::temp_directory_path() / L"BamTerrainLayerAssetCheck";
	std::error_code ec;
	std::filesystem::remove_all(folder, ec);
	std::filesystem::create_directories(folder, ec);
	const auto path = folder / L"암석.bamterrainlayer.json";
	if (const int result = CheckFoliageTypeAsset(folder); result != 0) return result;

	TerrainLayerSettings settings;
	settings.Roughness = 0.42f;
	settings.Metallic = 0.25f;
	settings.Tiling = 3.5f;
	settings.UseTriplanar = true;
	settings.Walkable = false;
	settings.NavCost = 7.0f;
	settings.SurfaceType = "Rock";

	auto* source = TerrainLayerAsset::CreateEmpty();
	source->SetSettings(settings);
	const bool saved = source->SaveToFile(path);
	ResourceManager::Get().DestroyResource(source);
	if (!saved) return Fail("Terrain layer asset save failed for a UTF-8 path.");

	// ResourceManager 로더와 같이 키·경로를 정해 읽는다. 파일 안의 m_Key·m_Path로 바뀌면 안 된다.
	TerrainLayerCreateDesc desc;
	desc.Key = L"Project://Layers/Rock";
	desc.Path = path.wstring();
	auto* loaded = TerrainLayerAsset::Create(&desc);
	if (!loaded) return Fail("Terrain layer asset load failed.");
	const bool sameSettings = loaded->GetSettings() == settings;
	const bool keptIdentity = loaded->GetKey() == NormalizePath(desc.Key);
	const std::string displayName = loaded->GetDisplayName();
	ResourceManager::Get().DestroyResource(loaded);
	if (!sameSettings) return Fail("Terrain layer settings must round-trip through the asset file.");
	if (!keptIdentity) return Fail("Loading a terrain layer must keep the key assigned by the loader.");
	if (displayName != Engine::Unicode::WideToUtf8(L"암석")) return Fail("Terrain layer display name must be the file name without its suffix.");

	// 구형 .bamterrainlayer.json(PBR 필드 누락) 하위 호환: ALLOW_MISSING으로 기본값(Roughness=0.85, Metallic=0.0)을 유지한다.
	const auto legacyPath = folder / L"legacy.bamterrainlayer.json";
	{
		std::ifstream savedFile(path);
		std::string jsonText((std::istreambuf_iterator<char>(savedFile)), std::istreambuf_iterator<char>());
		const std::size_t keyPos = jsonText.find("\"m_Settings\"");
		const std::size_t openBrace = keyPos != std::string::npos ? jsonText.find('{', keyPos) : std::string::npos;
		if (openBrace == std::string::npos) return Fail("Saved terrain layer JSON must contain m_Settings.");
		int depth = 0;
		std::size_t closeBrace = std::string::npos;
		for (std::size_t i = openBrace; i < jsonText.size(); ++i)
		{
			if (jsonText[i] == '{') ++depth;
			else if (jsonText[i] == '}' && --depth == 0) { closeBrace = i; break; }
		}
		if (closeBrace == std::string::npos) return Fail("Saved terrain layer JSON had malformed m_Settings.");
		jsonText.replace(openBrace, closeBrace - openBrace + 1,
			R"({"Tiling":6.0,"Walkable":true,"NavCost":1.5,"SurfaceType":"Grass"})");
		std::ofstream legacyFile(legacyPath, std::ios::trunc);
		legacyFile << jsonText;
	}
	auto* legacyLoaded = TerrainLayerAsset::CreateEmpty();
	const bool legacyOk = legacyLoaded && legacyLoaded->LoadFromFile(legacyPath);
	const TerrainLayerSettings legacySettings = legacyOk ? legacyLoaded->GetSettings() : TerrainLayerSettings{};
	if (legacyLoaded) ResourceManager::Get().DestroyResource(legacyLoaded);
	if (!legacyOk || !Near(legacySettings.Tiling, 6.0f) || !Near(legacySettings.Roughness, 0.85f) ||
		!Near(legacySettings.Metallic, 0.0f) || legacySettings.UseTriplanar || legacySettings.SurfaceType != "Grass")
		return Fail("Legacy terrain layer JSON without PBR/L1 fields must load with defaults.");

	if (!TerrainLayerAsset::IsTerrainLayerFile(L"A.BAMTERRAINLAYER.JSON") || TerrainLayerAsset::IsTerrainLayerFile(L"A.bamtimeline.json"))
		return Fail("Terrain layer file detection must ignore case and reject other assets.");

	std::filesystem::remove_all(folder, ec);
	return 0;
}

// 하이트맵 16비트 PNG·RAW 내보내기 → 가져오기 왕복(한글 경로), 잘못된 입력은 기존 높이를 바꾸지 않는다.
int CheckHeightmapImportExport()
{
	using namespace Engine;
	const auto folder = std::filesystem::temp_directory_path() / L"BamHeightmapCheck";
	std::error_code ec;
	std::filesystem::remove_all(folder, ec);
	std::filesystem::create_directories(folder, ec);

	TerrainComponent source;
	source.Resolution = 8;
	source.HeightData.resize(81);
	for (std::size_t i = 0; i < source.HeightData.size(); ++i)
		source.HeightData[i] = static_cast<f32>((i * 7919) % 1000) / 999.0f; // 8비트로는 구분할 수 없는 간격을 섞는다

	for (const auto* name : { L"높이맵.png", L"높이맵.r16" })
	{
		const auto path = folder / name;
		if (!TerrainUtility::SaveHeightmapToFile(source, path.wstring()))
			return Fail("Heightmap export failed for a UTF-8 path.");
		TerrainComponent imported;
		imported.Resolution = 8;
		if (!TerrainUtility::LoadHeightmapFromFile(imported, path.wstring()) || imported.HeightData.size() != source.HeightData.size() || !imported.IsDataDirty)
			return Fail("Heightmap import failed or did not mark the data edited.");
		for (std::size_t i = 0; i < source.HeightData.size(); ++i)
			if (std::abs(imported.HeightData[i] - source.HeightData[i]) > 1.0f / 65535.0f)
				return Fail("Heightmap round trip lost 16-bit precision.");
	}

	TerrainComponent untouched;
	untouched.Resolution = 8;
	untouched.HeightData.assign(81, 0.5f);
	{
		std::ofstream odd(folder / L"odd.raw", std::ios::binary);
		odd.write("abc", 3);
	}
	if (TerrainUtility::LoadHeightmapFromFile(untouched, (folder / L"odd.raw").wstring()) ||
		TerrainUtility::LoadHeightmapFromFile(untouched, (folder / L"missing.png").wstring()) ||
		untouched.HeightData != std::vector<f32>(81, 0.5f) || untouched.IsDataDirty)
		return Fail("A malformed or missing heightmap must be rejected without changing heights.");

	std::filesystem::remove_all(folder, ec);
	return 0;
}

// PIE 메모리 사본과 복구 스냅샷 임시 사본: 저장하지 않은 편집이 엔티티 ID로 돌아오고 원본 DataPath는 바뀌지 않는다.
int CheckUnsavedTerrainPreservation()
{
	using namespace Engine;
	const auto folder = std::filesystem::temp_directory_path() / L"BamTerrainRecoveryCheck";
	std::error_code ec;
	std::filesystem::remove_all(folder, ec);
	std::filesystem::create_directories(folder, ec);

	const auto makeTerrain = [](entt::registry& registry, uint64 id, f32 height) -> TerrainComponent&
		{
			const auto entity = registry.create();
			registry.emplace<IDComponent>(entity).id = id;
			auto& terrain = registry.emplace<TerrainComponent>(entity);
			terrain.Resolution = 1;
			terrain.HeightData.assign(4, height);
			terrain.SplatData.assign(16, 7);
			terrain.DataPath = "Project://Saved.bamterrain";
			terrain.LoadedDataPath = terrain.DataPath;
			terrain.IsDataDirty = true;
			return terrain;
		};

	// PIE: 원래 씬에서 사본을 잡고, 아카이브로 복원한 것처럼 데이터 없이 다시 만든 씬에 되돌린다.
	entt::registry before;
	makeTerrain(before, 42, 0.75f);
	auto snapshot = TerrainDataFile::CaptureMemory(before);
	entt::registry restored;
	auto& restoredTerrain = makeTerrain(restored, 42, 0.0f);
	restoredTerrain.HeightData.clear();
	restoredTerrain.IsDataDirty = false;
	restoredTerrain.LoadedDataPath.clear();
	TerrainDataFile::RestoreMemory(restored, std::move(snapshot));
	if (restoredTerrain.HeightData != std::vector<f32>(4, 0.75f) || !restoredTerrain.IsDataDirty || restoredTerrain.LoadedDataPath != restoredTerrain.DataPath)
		return Fail("PIE restore must bring back unsaved heights and keep the saved file from overwriting them.");

	// 복구 스냅샷: 사본을 쓰는 동안만 RecoveryDataPath가 채워진다.
	entt::registry live;
	auto& liveTerrain = makeTerrain(live, 7, 0.5f);
	std::string recoveryPath;
	{
		const TerrainDataFile::ScopedRecoveryCopies copies(live, folder, L"AutoSave_Level");
		recoveryPath = liveTerrain.RecoveryDataPath;
		if (!copies.Succeeded() || recoveryPath.empty() || !std::filesystem::exists(Utf8ToPath(recoveryPath)))
			return Fail("Recovery copies must write a temporary terrain file and record it.");
	}
	if (!liveTerrain.RecoveryDataPath.empty() || liveTerrain.DataPath != "Project://Saved.bamterrain")
		return Fail("Recovery copies must clear RecoveryDataPath afterwards and never change DataPath.");

	// 복구한 씬: 임시 사본을 읽고 편집된 상태로 표시한다.
	TerrainComponent recovered;
	recovered.Resolution = 1;
	recovered.DataPath = "Project://Saved.bamterrain";
	recovered.RecoveryDataPath = recoveryPath;
	TerrainDataFile::LoadIfChanged(recovered);
	if (recovered.HeightData.size() != 4 || std::abs(recovered.HeightData[0] - 0.5f) > 1.0f / 65535.0f ||
		!recovered.IsDataDirty || !recovered.RecoveryDataPath.empty() || recovered.LoadedDataPath != recovered.DataPath)
		return Fail("Loading a recovered terrain must use the temporary copy, mark it edited and keep DataPath.");

	std::filesystem::remove_all(folder, ec);
	return 0;
}

// 지형 확장 2단계: 청크 분할·UV 서브영역·AABB·LOD 메시·프러스텀 컬링·히스테리시스 LOD 선택·스트리밍 임계치
int CheckChunkLodAndCulling()
{
	using namespace Engine;

	// 1. 청크 분할 및 UV 서브영역 계산
	uint32 minX = 0, maxX = 0, minZ = 0, maxZ = 0;
	vec2 uvOffset(0.0f), uvScale(0.0f);
	if (!TerrainUtility::ComputeChunkRange(16, 4, 0, 0, minX, maxX, minZ, maxZ, uvOffset, uvScale) ||
		minX != 0 || maxX != 4 || minZ != 0 || maxZ != 4 ||
		!Near(uvOffset.x, 0.0f) || !Near(uvOffset.y, 0.0f) || !Near(uvScale.x, 0.25f) || !Near(uvScale.y, 0.25f))
		return Fail("Chunk (0,0) vertex range or UV sub-rect is incorrect.");

	uint32 nextMinX = 0, nextMaxX = 0, nextMinZ = 0, nextMaxZ = 0;
	if (!TerrainUtility::ComputeChunkRange(16, 4, 1, 2, nextMinX, nextMaxX, nextMinZ, nextMaxZ, uvOffset, uvScale) ||
		nextMinX != maxX || nextMaxX != 8 || nextMinZ != 8 || nextMaxZ != 12 ||
		!Near(uvOffset.x, 0.25f) || !Near(uvOffset.y, 0.5f) || !Near(uvScale.x, 0.25f) || !Near(uvScale.y, 0.25f))
		return Fail("Chunk (1,2) must share boundary with previous chunk and compute exact UV.");

	if (TerrainUtility::ComputeChunkRange(0, 4, 0, 0, minX, maxX, minZ, maxZ, uvOffset, uvScale) ||
		TerrainUtility::ComputeChunkRange(16, 0, 0, 0, minX, maxX, minZ, maxZ, uvOffset, uvScale) ||
		TerrainUtility::ComputeChunkRange(16, 4, 4, 0, minX, maxX, minZ, maxZ, uvOffset, uvScale))
		return Fail("Invalid chunk range parameters must be rejected.");

	// 2. 청크 로컬·월드 AABB 계산
	TerrainComponent terrain;
	terrain.Width = 16.0f;
	terrain.Length = 16.0f;
	terrain.MaxHeight = 20.0f;
	terrain.Resolution = 16;
	terrain.HeightData.assign(17 * 17, 0.1f);
	terrain.HeightData[2 * 17 + 2] = 0.8f; // 청크 (0,0) 내부 봉우리: Y = 16.0

	BoundingBox localBounds00;
	if (!TerrainUtility::ComputeChunkLocalBounds(terrain, 0, 4, 0, 4, localBounds00) ||
		!Near(localBounds00.min.x, -8.0f) || !Near(localBounds00.max.x, -4.0f) ||
		!Near(localBounds00.min.y, 2.0f) || !Near(localBounds00.max.y, 16.0f) ||
		!Near(localBounds00.min.z, -8.0f) || !Near(localBounds00.max.z, -4.0f))
		return Fail("Chunk (0,0) local AABB did not reflect chunk height range.");

	BoundingBox localBounds11;
	if (!TerrainUtility::ComputeChunkLocalBounds(terrain, 4, 8, 4, 8, localBounds11) ||
		!Near(localBounds11.min.y, 2.0f) || !Near(localBounds11.max.y, 2.0f))
		return Fail("Flat chunk (1,1) local AABB height must match flat height.");

	const glm::mat4 world = glm::translate(glm::mat4(1.0f), glm::vec3(100.0f, 10.0f, -50.0f));
	BoundingBox worldBounds00;
	if (!TerrainUtility::ComputeChunkWorldBounds(localBounds00, world, worldBounds00) ||
		!Near(worldBounds00.min.x, 92.0f) || !Near(worldBounds00.max.x, 96.0f) ||
		!Near(worldBounds00.min.y, 12.0f) || !Near(worldBounds00.max.y, 26.0f) ||
		!Near(worldBounds00.min.z, -58.0f) || !Near(worldBounds00.max.z, -54.0f))
		return Fail("Chunk world AABB transform is incorrect.");

	// 3. 청크별 LOD 0/1/2 메시 생성
	const auto releaseMesh = [](Mesh* mesh) { mesh->Free(); delete mesh; };
	std::unique_ptr<Mesh, decltype(releaseMesh)> lod0(TerrainUtility::CreateChunkGridMesh(16.0f, 16.0f, 16, 0, 4, 0, 4, 1), releaseMesh);
	std::unique_ptr<Mesh, decltype(releaseMesh)> lod1(TerrainUtility::CreateChunkGridMesh(16.0f, 16.0f, 16, 0, 4, 0, 4, 2), releaseMesh);
	std::unique_ptr<Mesh, decltype(releaseMesh)> lod2(TerrainUtility::CreateChunkGridMesh(16.0f, 16.0f, 16, 0, 4, 0, 4, 4), releaseMesh);
	if (!lod0 || lod0->GetVertexCount() != 25 || lod0->GetIndexCount() != 96 ||
		!lod1 || lod1->GetVertexCount() != 9 || lod1->GetIndexCount() != 24 ||
		!lod2 || lod2->GetVertexCount() != 4 || lod2->GetIndexCount() != 6)
		return Fail("Chunk LOD 0/1/2 mesh vertex or index counts are incorrect.");
	if (!Near(lod0->GetMin().x, -8.0f) || !Near(lod0->GetMax().x, -4.0f) ||
		!Near(lod2->GetMin().z, -8.0f) || !Near(lod2->GetMax().z, -4.0f))
		return Fail("Chunk LOD mesh bounds do not match chunk span.");

	// 3-b. L0-1 경계 스커트 메시 정점·인덱스·바운드 검증
	std::unique_ptr<Mesh, decltype(releaseMesh)> lod0Skirt(TerrainUtility::CreateChunkGridMesh(16.0f, 16.0f, 16, 0, 4, 0, 4, 1, 2.0f), releaseMesh);
	if (!lod0Skirt || lod0Skirt->GetVertexCount() != 45 || lod0Skirt->GetIndexCount() != 192 ||
		!Near(lod0Skirt->GetMin().y, -2.0f) || !Near(lod0Skirt->GetMax().y, 0.0f))
		return Fail("Chunk LOD skirt mesh vertex, index, or Y bounds are incorrect.");

	// 4. 프러스텀 컬링
	const glm::mat4 view = glm::lookAtRH(glm::vec3(0.0f, 10.0f, 20.0f), glm::vec3(0.0f, 0.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f));
	const glm::mat4 proj = glm::perspectiveRH_ZO(glm::radians(60.0f), 16.0f / 9.0f, 0.1f, 100.0f);
	const Frustum frustum = FrustumCuller::ExtractFrustum(proj * view);
	const BoundingBox frontBox(vec3(-4.0f, 0.0f, -4.0f), vec3(4.0f, 5.0f, 4.0f));
	const BoundingBox behindBox(vec3(-4.0f, 0.0f, 40.0f), vec3(4.0f, 5.0f, 50.0f));
	const BoundingBox sideBox(vec3(200.0f, 0.0f, -4.0f), vec3(210.0f, 5.0f, 4.0f));
	if (!TerrainUtility::IsChunkVisibleInFrustum(frustum, frontBox) ||
		TerrainUtility::IsChunkVisibleInFrustum(frustum, behindBox) ||
		TerrainUtility::IsChunkVisibleInFrustum(frustum, sideBox))
		return Fail("Chunk frustum culling misclassified front, behind, or side bounds.");
	const BoundingBox crossingBox(frontBox.min, sideBox.max);
	if (!FrustumCuller::ContainsBoundingBox(frustum, frontBox) ||
		FrustumCuller::ContainsBoundingBox(frustum, behindBox) ||
		!FrustumCuller::TestBoundingBox(frustum, crossingBox) || FrustumCuller::ContainsBoundingBox(frustum, crossingBox))
		return Fail("Shadow source bounds must distinguish full containment from a partial intersection.");

	// 5. 거리 계산 및 히스테리시스 기반 LOD 선택
	if (!Near(TerrainUtility::ComputeDistanceToBoundingBox(vec3(0.0f, 2.0f, 0.0f), frontBox), 0.0f) ||
		!Near(TerrainUtility::ComputeDistanceToBoundingBox(vec3(7.0f, 2.0f, 0.0f), frontBox), 3.0f))
		return Fail("Distance to chunk AABB is incorrect.");

	if (TerrainUtility::SelectChunkLOD(50.0f, 3u, 80.0f, 180.0f, 350.0f, 8.0f) != 0u ||
		TerrainUtility::SelectChunkLOD(120.0f, 3u, 80.0f, 180.0f, 350.0f, 8.0f) != 1u ||
		TerrainUtility::SelectChunkLOD(250.0f, 3u, 80.0f, 180.0f, 350.0f, 8.0f) != 2u)
		return Fail("Initial distance-based LOD selection is incorrect.");

	// 히스테리시스 구간 [72, 88], [172, 188]에서는 기존 LOD를 유지해야 한다.
	if (TerrainUtility::SelectChunkLOD(85.0f, 0u, 80.0f, 180.0f, 350.0f, 8.0f) != 0u ||
		TerrainUtility::SelectChunkLOD(89.0f, 0u, 80.0f, 180.0f, 350.0f, 8.0f) != 1u ||
		TerrainUtility::SelectChunkLOD(75.0f, 1u, 80.0f, 180.0f, 350.0f, 8.0f) != 1u ||
		TerrainUtility::SelectChunkLOD(71.0f, 1u, 80.0f, 180.0f, 350.0f, 8.0f) != 0u ||
		TerrainUtility::SelectChunkLOD(185.0f, 1u, 80.0f, 180.0f, 350.0f, 8.0f) != 1u ||
		TerrainUtility::SelectChunkLOD(189.0f, 1u, 80.0f, 180.0f, 350.0f, 8.0f) != 2u ||
		TerrainUtility::SelectChunkLOD(175.0f, 2u, 80.0f, 180.0f, 350.0f, 8.0f) != 2u ||
		TerrainUtility::SelectChunkLOD(171.0f, 2u, 80.0f, 180.0f, 350.0f, 8.0f) != 1u ||
		TerrainUtility::SelectChunkLOD(355.0f, 2u, 80.0f, 180.0f, 350.0f, 8.0f) != 2u ||
		TerrainUtility::SelectChunkLOD(359.0f, 2u, 80.0f, 180.0f, 350.0f, 8.0f) != 3u ||
		TerrainUtility::SelectChunkLOD(345.0f, 3u, 80.0f, 180.0f, 350.0f, 8.0f) != 3u ||
		TerrainUtility::SelectChunkLOD(341.0f, 3u, 80.0f, 180.0f, 350.0f, 8.0f) != 2u)
		return Fail("LOD hysteresis failed to prevent boundary popping.");

	// 5-b. L0-2 패스별 독립 LOD 상태 격리 검증
	TerrainChunkRuntime multiPassChunk{};
	multiPassChunk.SetPassLOD(101u, 0u);
	multiPassChunk.SetPassLOD(202u, 2u);
	if (multiPassChunk.GetPassLOD(101u, TerrainComponent::MaxLODLevels) != 0u ||
		multiPassChunk.GetPassLOD(202u, TerrainComponent::MaxLODLevels) != 2u ||
		multiPassChunk.GetPassLOD(303u, TerrainComponent::MaxLODLevels) != TerrainComponent::MaxLODLevels)
		return Fail("Per-pass chunk LOD state was not isolated.");

	// 6. 스트리밍 로드/언로드 임계치 판정
	if (!TerrainUtility::ShouldChunkBeLoaded(9999.0f, false, 0.0f, 10.0f) ||
		!TerrainUtility::ShouldChunkBeLoaded(199.0f, false, 200.0f, 10.0f) ||
		TerrainUtility::ShouldChunkBeLoaded(201.0f, false, 200.0f, 10.0f) ||
		!TerrainUtility::ShouldChunkBeLoaded(205.0f, true, 200.0f, 10.0f) ||
		TerrainUtility::ShouldChunkBeLoaded(211.0f, true, 200.0f, 10.0f))
		return Fail("Chunk streaming load/unload threshold with hysteresis is incorrect.");

	// 7. L0-3 물리 Raycast 구멍(Hole) 통과 및 청크 AABB 가속 일치 검증
	{
		TerrainComponent rayTerrain;
		rayTerrain.Width = 16.0f;
		rayTerrain.Length = 16.0f;
		rayTerrain.MaxHeight = 10.0f;
		rayTerrain.Resolution = 16;
		rayTerrain.HeightData.assign(17 * 17, 0.5f);
		TerrainUtility::EnsureLayerData(rayTerrain);

		const mat4 identity(1.0f);
		const Ray centerRay(vec3(0.0f, 10.0f, 0.0f), vec3(0.0f, -1.0f, 0.0f));
		const Ray sideRay(vec3(5.0f, 10.0f, 5.0f), vec3(0.0f, -1.0f, 0.0f));
		HitResult hit{};
		if (!Collision::Raycast(centerRay, rayTerrain, identity, hit) || !Near(hit.point.y, 5.0f))
			return Fail("Terrain raycast missed solid center.");

		if (!TerrainUtility::ApplyAttributePaint(rayTerrain, vec3(0.0f, 0.0f, 0.0f), identity, static_cast<uint8>(ETerrainAttribute::Hole), 2.0f))
			return Fail("Hole attribute paint failed.");

		// 구멍은 통과하고 비구멍 영역은 적중해야 한다(비청크 경로).
		if (Collision::Raycast(centerRay, rayTerrain, identity, hit))
			return Fail("Terrain raycast hit a Hole cell (non-chunk path).");
		if (!Collision::Raycast(sideRay, rayTerrain, identity, hit) || !Near(hit.point.y, 5.0f))
			return Fail("Terrain raycast missed solid cell outside hole (non-chunk path).");

		// 청크 메타데이터를 채운 청크 AABB 가속 경로에서도 동일한 결과가 나와야 한다.
		rayTerrain.Chunks.clear();
		for (uint32 cz = 0; cz < 4; ++cz)
		{
			for (uint32 cx = 0; cx < 4; ++cx)
			{
				TerrainChunkRuntime chunk{};
				chunk.ChunkX = cx;
				chunk.ChunkZ = cz;
				if (TerrainUtility::ComputeChunkRange(rayTerrain.Resolution, 4, cx, cz,
					chunk.MinVertexX, chunk.MaxVertexX, chunk.MinVertexZ, chunk.MaxVertexZ, chunk.UVOffset, chunk.UVScale) &&
					TerrainUtility::ComputeChunkLocalBounds(rayTerrain, chunk.MinVertexX, chunk.MaxVertexX, chunk.MinVertexZ, chunk.MaxVertexZ, chunk.LocalBounds))
					rayTerrain.Chunks.push_back(std::move(chunk));
			}
		}
		rayTerrain.BuiltChunkCountPerAxis = 4;
		rayTerrain.BuiltChunkResolution = rayTerrain.Resolution;
		rayTerrain.BuiltChunkWidth = rayTerrain.Width;
		rayTerrain.BuiltChunkLength = rayTerrain.Length;
		rayTerrain.BuiltChunkMaxHeight = rayTerrain.MaxHeight;
		rayTerrain.ChunkBoundsDirty = false;

		if (Collision::Raycast(centerRay, rayTerrain, identity, hit))
			return Fail("Terrain raycast hit a Hole cell (chunk-accelerated path).");
		if (!Collision::Raycast(sideRay, rayTerrain, identity, hit) || !Near(hit.point.y, 5.0f))
			return Fail("Terrain raycast missed solid cell outside hole (chunk-accelerated path).");
	}

	// 8. L0-4 스플랫·속성 부분 업로드 영역(DirtyRegion) 추적 및 병합 검증
	{
		TerrainComponent dirtyTerrain;
		dirtyTerrain.Width = 16.0f;
		dirtyTerrain.Length = 16.0f;
		dirtyTerrain.MaxHeight = 10.0f;
		dirtyTerrain.Resolution = 16;
		dirtyTerrain.HeightData.assign(17 * 17, 0.25f);
		TerrainUtility::EnsureLayerData(dirtyTerrain);
		dirtyTerrain.IsSplatDirty = false;
		dirtyTerrain.SplatDirtyRegion.reset();
		dirtyTerrain.IsAttributeDirty = false;
		dirtyTerrain.AttributeDirtyRegion.reset();

		const mat4 identity(1.0f);
		if (!TerrainUtility::ApplyPaint(dirtyTerrain, vec3(-5.0f, 0.0f, -5.0f), identity, 2, 1.5f, 1.0f, 1.0f) ||
			!dirtyTerrain.IsSplatDirty || !dirtyTerrain.SplatDirtyRegion ||
			dirtyTerrain.SplatDirtyRegion->Width() >= 17 || dirtyTerrain.SplatDirtyRegion->Height() >= 17)
			return Fail("Splat paint did not record a bounded partial dirty region.");

		const PixelRect firstSplatRect = *dirtyTerrain.SplatDirtyRegion;
		if (!TerrainUtility::ApplyPaint(dirtyTerrain, vec3(4.0f, 0.0f, 4.0f), identity, 3, 1.5f, 1.0f, 1.0f) ||
			!dirtyTerrain.SplatDirtyRegion ||
			dirtyTerrain.SplatDirtyRegion->maxX <= firstSplatRect.maxX ||
			dirtyTerrain.SplatDirtyRegion->maxY <= firstSplatRect.maxY)
			return Fail("Multiple splat paints did not merge partial dirty regions.");

		dirtyTerrain.MarkSplatDirty();
		if (dirtyTerrain.SplatDirtyRegion.has_value())
			return Fail("Full splat dirty mark did not clear partial dirty region.");

		if (!TerrainUtility::ApplyAttributePaint(dirtyTerrain, vec3(0.0f, 0.0f, 0.0f), identity, static_cast<uint8>(ETerrainAttribute::Hole), 1.5f) ||
			!dirtyTerrain.IsAttributeDirty || !dirtyTerrain.AttributeDirtyRegion ||
			dirtyTerrain.AttributeDirtyRegion->Width() >= 17)
			return Fail("Attribute paint did not record a bounded partial dirty region.");
	}

	return 0;
}

// Phase L2: 고급 브러시(Noise/Terrace/Ramp), 자동 마스크 페인팅, 절차적 생성 및 열·수력 침식 검증
int CheckAuthoringAndErosion()
{
	using namespace Engine;
	const mat4 identity(1.0f);

	// 1. Noise / Terrace 브러시
	{
		TerrainComponent terrain = MakeBrushTerrain();
		TerrainBrushParams noiseBrush;
		noiseBrush.Mode = ETerrainBrushMode::Noise;
		noiseBrush.Radius = 4.0f;
		noiseBrush.Strength = 4.0f;
		noiseBrush.NoiseScale = 0.25f;
		noiseBrush.NoiseSeed = 77u;
		if (!TerrainUtility::ApplyBrush(terrain, vec3(0.0f), identity, noiseBrush, 0.25f) || !terrain.IsDirty)
			return Fail("Noise brush did not modify terrain height.");

		TerrainBrushParams terraceBrush;
		terraceBrush.Mode = ETerrainBrushMode::Terrace;
		terraceBrush.Radius = 4.0f;
		terraceBrush.Strength = 10.0f;
		terraceBrush.TerraceSteps = 4.0f;
		terrain.HeightData.assign(17 * 17, 0.40f); // 0.40 * 4 = 1.60 → 0.50 계단으로 스냅
		terrain.IsDirty = false;
		if (!TerrainUtility::ApplyBrush(terrain, vec3(0.0f), identity, terraceBrush, 0.5f) ||
			std::abs(terrain.HeightData[8 * 17 + 8] - 0.5f) >= std::abs(0.40f - 0.5f))
			return Fail("Terrace brush did not snap heights toward step level.");

		// 부드러운 라이저: x 방향 선형 경사에 계단을 끝까지 적용하면, 날카로움 1은 단 사이가 한 칸에서 뛰고
		// 날카로움 0은 단 사이를 이어 붙여 이웃 칸 차이가 훨씬 작고 높이가 줄지 않는다(등고선을 따르는 라이저).
		// passes > 1이면 세기를 낮춰 여러 번(오래 누른 것처럼) 칠하고, strokeStart면 스트로크 시작 높이를 목표 기준으로 넘긴다.
		const auto terraceRamp = [&](f32 sharpness, int passes = 1, bool strokeStart = false)
			{
				TerrainComponent ramp = MakeBrushTerrain();
				for (uint32 z = 0; z <= 16; ++z)
					for (uint32 x = 0; x <= 16; ++x) ramp.HeightData[z * 17 + x] = 0.1f + 0.6f * static_cast<f32>(x) / 16.0f;
				const std::vector<f32> start = ramp.HeightData;
				const std::function<bool(int32, int32, f32&)> lookup = [&](int32 x, int32 z, f32& out) { out = start[static_cast<std::size_t>(z) * 17 + x]; return true; };
				TerrainBrushParams brush;
				brush.Mode = ETerrainBrushMode::Terrace;
				brush.Radius = 30.0f;
				brush.Strength = passes > 1 ? 0.5f : 1000.0f;
				brush.TerraceSteps = 4.0f;
				brush.TerraceSharpness = sharpness;
				brush.StrokeStartHeight = strokeStart ? &lookup : nullptr;
				for (int pass = 0; pass < passes; ++pass)
					TerrainUtility::ApplyBrush(ramp, vec3(0.0f), identity, brush, 1.0f);
				f32 maxJump = 0.0f;
				bool monotonic = true;
				for (uint32 x = 0; x < 16; ++x)
				{
					const f32 step = ramp.HeightData[8 * 17 + x + 1] - ramp.HeightData[8 * 17 + x];
					maxJump = (std::max)(maxJump, step);
					monotonic &= step >= -1.0e-5f;
				}
				return std::pair{ maxJump, monotonic };
			};
		const auto [hardJump, hardMonotonic] = terraceRamp(1.0f);
		const auto [softJump, softMonotonic] = terraceRamp(0.0f);
		if (!hardMonotonic || !softMonotonic || !(hardJump > 0.2f) || !(softJump < 0.5f * hardJump))
			return Fail("Soft terrace risers must spread the step over several vertices while hard terraces jump a whole step.");
		// 오래 누르기: 지금 높이 기준이면 smoothstep 고정점(단 바닥·꼭대기)으로 갈라져 날카로워지고, 스트로크 시작 기준이면 한 번 칠한 모양에 머문다.
		const auto [heldJump, heldMonotonic] = terraceRamp(0.0f, 80, false);
		const auto [startJump, startMonotonic] = terraceRamp(0.0f, 80, true);
		if (!heldMonotonic || !startMonotonic || !(heldJump > 2.0f * softJump) || std::abs(startJump - softJump) > 1.0e-3f)
			return Fail("Holding a soft terrace must keep the soft riser by aiming at the stroke-start height.");
	}

	// 2. Ramp 선형 경사로
	{
		TerrainComponent terrain = MakeBrushTerrain();
		terrain.HeightData.assign(17 * 17, 0.0f);
		terrain.IsDirty = false;
		terrain.HeightDirtyRegion.reset();
		if (!TerrainUtility::ApplyRamp(terrain, vec3(-4.0f, 2.0f, 0.0f), vec3(4.0f, 8.0f, 0.0f), identity, 2.0f, 1.0f) ||
			!terrain.IsDirty || !terrain.HeightDirtyRegion)
			return Fail("Ramp brush failed to modify terrain or record partial dirty region.");
		const f32 hStart = terrain.HeightData[8 * 17 + 4];
		const f32 hMid = terrain.HeightData[8 * 17 + 8];
		const f32 hEnd = terrain.HeightData[8 * 17 + 12];
		if (!(hStart < hMid && hMid < hEnd) || !Near(hMid, 0.5f))
			return Fail("Ramp brush did not form a linear slope between endpoints.");
	}

	// 3. 자동 마스크 페인팅 (높이 마스크)
	{
		TerrainComponent terrain = MakeBrushTerrain();
		terrain.HeightData.assign(17 * 17, 0.2f);
		terrain.HeightData[8 * 17 + 8] = 0.8f; // 중앙만 높음
		TerrainUtility::EnsureLayerData(terrain);

		TerrainPaintMask mask{};
		mask.UseHeightMask = true;
		mask.MinHeight = 0.6f;
		mask.MaxHeight = 1.0f;
		if (!TerrainUtility::ApplyPaint(terrain, vec3(0.0f), identity, 2, 3.0f, 1.0f, 1.0f, mask))
			return Fail("Height-masked paint should modify vertices inside the height range.");
		if (terrain.SplatData[(8 * 17 + 8) * 4 + 2] == 0 || terrain.SplatData[(8 * 17 + 7) * 4 + 2] != 0)
			return Fail("Height mask failed to exclude low neighbor vertices.");
	}

	// 4. 절차적 지형 생성 결정성 & 열/수력 침식
	{
		TerrainComponent a = MakeBrushTerrain();
		TerrainComponent b = MakeBrushTerrain();
		TerrainProceduralParams proc{};
		proc.Type = ETerrainNoiseType::Ridged;
		proc.Seed = 2026u;
		proc.Frequency = 3.0f;
		proc.Octaves = 4;
		proc.Amplitude = 0.8f;
		proc.BaseHeight = 0.1f;

		if (!TerrainUtility::GenerateProceduralHeightmap(a, proc) || !TerrainUtility::GenerateProceduralHeightmap(b, proc) ||
			a.HeightData != b.HeightData)
			return Fail("Procedural terrain generation must be deterministic for the same seed.");

		for (f32 h : a.HeightData)
			if (!std::isfinite(h) || h < 0.0f || h > 1.0f)
				return Fail("Procedural terrain heights must stay within [0, 1].");

		TerrainErosionParams erosion{};
		erosion.Iterations = 10;
		erosion.TalusAngleDeg = 20.0f;
		erosion.Droplets = 500;
		erosion.Seed = 99u;
		if (!TerrainUtility::ApplyThermalErosion(a, erosion) || !TerrainUtility::ApplyHydraulicErosion(b, erosion))
			return Fail("Thermal or hydraulic erosion failed on procedural terrain.");

		for (std::size_t i = 0; i < a.HeightData.size(); ++i)
		{
			if (!std::isfinite(a.HeightData[i]) || a.HeightData[i] < 0.0f || a.HeightData[i] > 1.0f ||
				!std::isfinite(b.HeightData[i]) || b.HeightData[i] < 0.0f || b.HeightData[i] > 1.0f)
				return Fail("Erosion produced out-of-range or non-finite height.");
		}
	}

	return 0;
}

// Phase L3: 스플라인 기반 지형 높이 변형(Flatten/LowerOnly) 및 자동 스플랫·속성 페인팅 검증
int CheckSplineDeformAndPaint()
{
	using namespace Engine;
	const mat4 identity(1.0f);

	TerrainComponent terrain = MakeBrushTerrain();
	terrain.HeightData.assign(17 * 17, 0.2f); // Y = 2.0m
	terrain.IsDirty = false;
	terrain.HeightDirtyRegion.reset();
	TerrainUtility::EnsureLayerData(terrain);
	terrain.IsSplatDirty = false;
	terrain.SplatDirtyRegion.reset();
	terrain.IsAttributeDirty = false;
	terrain.AttributeDirtyRegion.reset();

	SplineComponent spline;
	spline.Closed = false;
	spline.Points = {
		SplinePoint{ vec3(-5.0f, 6.0f, 0.0f) },
		SplinePoint{ vec3(0.0f, 6.0f, 0.0f) },
		SplinePoint{ vec3(5.0f, 6.0f, 0.0f) }
	};

	// 1. L3-1 Flatten 변형 (Y=6.0m → 정규화 0.6f)
	TerrainSplineDeformParams deform{};
	deform.Mode = ETerrainSplineDeformMode::Flatten;
	deform.Width = 4.0f;
	deform.FalloffWidth = 2.0f;
	deform.Strength = 1.0f;
	if (!TerrainUtility::ApplySplineDeform(terrain, identity, spline, identity, deform) ||
		!terrain.IsDirty || !terrain.HeightDirtyRegion)
		return Fail("Spline flatten deform failed or omitted partial dirty region.");

	if (!Near(terrain.HeightData[8 * 17 + 8], 0.6f) || !Near(terrain.HeightData[0], 0.2f))
		return Fail("Spline flatten deform did not raise center line or altered unrelated corner.");

	// 2. L3-1 LowerOnly 절토 (강바닥 파기: 6.0 - 4.0 = 2.0m → 0.2f)
	deform.Mode = ETerrainSplineDeformMode::LowerOnly;
	deform.HeightOffset = -4.0f;
	if (!TerrainUtility::ApplySplineDeform(terrain, identity, spline, identity, deform) ||
		!Near(terrain.HeightData[8 * 17 + 8], 0.2f))
		return Fail("Spline LowerOnly deform failed to carve trench.");

	// 3. L3-2 자동 레이어 + 속성(Water) 페인팅
	TerrainSplinePaintParams paint{};
	paint.Width = 4.0f;
	paint.FalloffWidth = 2.0f;
	paint.PaintLayer = true;
	paint.TargetLayer = 2;
	paint.LayerIntensity = 1.0f;
	paint.PaintAttribute = true;
	paint.Attribute = static_cast<uint8>(ETerrainAttribute::Water);
	if (!TerrainUtility::ApplySplinePaint(terrain, identity, spline, identity, paint) ||
		!terrain.IsSplatDirty || !terrain.SplatDirtyRegion ||
		!terrain.IsAttributeDirty || !terrain.AttributeDirtyRegion)
		return Fail("Spline auto-paint failed or omitted partial dirty regions.");

	if (terrain.SplatData[(8 * 17 + 8) * 4 + 2] < 240 || terrain.SplatData[2] != 0 ||
		terrain.AttributeData[8 * 17 + 8] != static_cast<uint8>(ETerrainAttribute::Water) ||
		terrain.AttributeData[0] != static_cast<uint8>(ETerrainAttribute::None))
		return Fail("Spline auto-paint did not paint center line layer/attribute or leaked to corner.");

	return 0;
}

// Phase L4: 멀티 타일 경계 심 동기화(SyncTileEdgeSeam / SyncSceneTerrainSeams) 및 원거리 프록시 메시 검증
int CheckMultiTileSeamsAndProxy()
{
	using namespace Engine;

	// 1. L4-2 원거리 프록시 메시 경량화 검증(해상도 128 → 최대 16x16 분할 + 스커트)
	const auto releaseMesh = [](Mesh* mesh) { mesh->Free(); delete mesh; };
	std::unique_ptr<Mesh, decltype(releaseMesh)> proxy(TerrainUtility::CreateProxyGridMesh(128.0f, 128.0f, 128, 2.0f), releaseMesh);
	if (!proxy || proxy->GetVertexCount() > 17 * 17 + 4 * 17 || proxy->GetVertexCount() < 4 || !Near(proxy->GetMin().y, -2.0f))
		return Fail("Proxy terrain mesh vertex count or skirt bounds are incorrect.");

	// 2. L4-1 인접 타일 경계 심 동기화 (+X 동쪽)
	TerrainComponent tileA = MakeBrushTerrain();
	TerrainComponent tileB = MakeBrushTerrain();
	tileA.HeightData.assign(17 * 17, 0.2f);
	tileB.HeightData.assign(17 * 17, 0.8f);
	tileA.IsDirty = false; tileA.HeightDirtyRegion.reset();
	tileB.IsDirty = false; tileB.HeightDirtyRegion.reset();
	TerrainUtility::EnsureLayerData(tileA);
	TerrainUtility::EnsureLayerData(tileB);
	for (std::size_t i = 0; i < 17 * 17; ++i)
	{
		tileA.SplatData[i * 4 + 0] = 200; tileA.SplatData[i * 4 + 1] = 55;
		tileB.SplatData[i * 4 + 0] = 100; tileB.SplatData[i * 4 + 1] = 155;
	}
	tileA.IsSplatDirty = false; tileA.SplatDirtyRegion.reset();
	tileB.IsSplatDirty = false; tileB.SplatDirtyRegion.reset();

	if (!TerrainUtility::SyncTileEdgeSeam(tileA, tileB, 1, 0) ||
		!tileA.IsDirty || !tileB.IsDirty || !tileA.HeightDirtyRegion || !tileB.HeightDirtyRegion ||
		!tileA.IsSplatDirty || !tileB.IsSplatDirty)
		return Fail("SyncTileEdgeSeam(+X) failed or omitted dirty flags.");

	// 공유 경계(tileA x=16 ↔ tileB x=0)는 평균 0.5, 내부(x=8)는 기존값 유지
	if (!Near(tileA.HeightData[8 * 17 + 16], 0.5f) || !Near(tileB.HeightData[8 * 17 + 0], 0.5f) ||
		!Near(tileA.HeightData[8 * 17 + 8], 0.2f) || !Near(tileB.HeightData[8 * 17 + 8], 0.8f) ||
		tileA.SplatData[(8 * 17 + 16) * 4 + 0] != 150 || tileB.SplatData[(8 * 17 + 0) * 4 + 0] != 150)
		return Fail("SyncTileEdgeSeam(+X) did not average shared edge heights/splats accurately.");

	const mat4 identity(1.0f);
	mat4 east = identity;
	east[3].x += tileA.Width;
	mat4 south = identity;
	south[3].z += tileA.Length;
	if (!TerrainUtility::CanShareTerrainNormalEdge(tileA, tileB, identity, east, 1, 0) ||
		!TerrainUtility::CanShareTerrainNormalEdge(tileB, tileA, east, identity, -1, 0) ||
		!TerrainUtility::CanShareTerrainNormalEdge(tileA, tileB, identity, south, 0, 1) ||
		!TerrainUtility::CanShareTerrainNormalEdge(tileB, tileA, south, identity, 0, -1))
		return Fail("Touching terrain tiles must share normal samples in both directions.");

	east[3].x += 0.25f;
	if (TerrainUtility::CanShareTerrainNormalEdge(tileA, tileB, identity, east, 1, 0))
		return Fail("A gap between terrain tiles must prevent normal sample sharing.");
	south[2] *= 2.0f;
	if (TerrainUtility::CanShareTerrainNormalEdge(tileA, tileB, identity, south, 0, 1))
		return Fail("Different terrain bases must prevent normal sample sharing.");
	east[3].x = tileA.Width;
	tileB.MaxHeight += 1.0f;
	if (TerrainUtility::CanShareTerrainNormalEdge(tileA, tileB, identity, east, 1, 0))
		return Fail("Different terrain height scales must prevent normal sample sharing.");

	// 3. L4-1 씬 단위 인접 4방향 타일 자동 심 동기화 (멀리 있는 타일은 제외)
	entt::registry reg;
	const auto makeTile = [&](int32 tx, int32 tz, f32 h)
		{
			const auto e = reg.create();
			auto& t = reg.emplace<TerrainComponent>(e);
			t.Width = 16.0f; t.Length = 16.0f; t.MaxHeight = 10.0f; t.Resolution = 16;
			t.TileX = tx; t.TileZ = tz;
			t.HeightData.assign(17 * 17, h);
			TerrainUtility::EnsureLayerData(t);
			return e;
		};
	const auto eCenter = makeTile(0, 0, 0.2f);
	const auto eEast = makeTile(1, 0, 0.6f);
	const auto eSouth = makeTile(0, 1, 0.8f);
	const auto eFar = makeTile(2, 2, 0.9f);

	const uint32 synced = TerrainUtility::SyncSceneTerrainSeams(reg, eCenter);
	if (synced != 2u ||
		!Near(reg.get<TerrainComponent>(eEast).HeightData[5 * 17 + 0], 0.4f) ||
		!Near(reg.get<TerrainComponent>(eSouth).HeightData[0 * 17 + 5], 0.5f) ||
		!Near(reg.get<TerrainComponent>(eFar).HeightData[0], 0.9f))
		return Fail("SyncSceneTerrainSeams did not sync only 4-way adjacent tiles.");

	// R2-5: 4타일이 만나는 모서리(대각 타일 포함)에서 핀홀 없이 높이와 스플랫이 일치해야 한다.
	const auto eDiag = makeTile(1, 1, 0.4f);
	auto& tCenter = reg.get<TerrainComponent>(eCenter);
	auto& tEast = reg.get<TerrainComponent>(eEast);
	auto& tSouth = reg.get<TerrainComponent>(eSouth);
	auto& tDiag = reg.get<TerrainComponent>(eDiag);
	tCenter.HeightData.assign(17 * 17, 0.2f);
	tEast.HeightData.assign(17 * 17, 0.6f);
	tSouth.HeightData.assign(17 * 17, 0.8f);
	tDiag.HeightData.assign(17 * 17, 0.4f);
	const std::size_t c00Idx = 16 * 17 + 16;
	const std::size_t c10Idx = 16 * 17 + 0;
	const std::size_t c01Idx = 0 * 17 + 16;
	const std::size_t c11Idx = 0;
	tDiag.SplatData[c11Idx * 4 + 0] = 0;
	tDiag.SplatData[c11Idx * 4 + 1] = 255;

	const uint32 synced4 = TerrainUtility::SyncSceneTerrainSeams(reg, eCenter);
	const f32 h00 = tCenter.HeightData[c00Idx];
	if (synced4 != 3u ||
		!Near(tEast.HeightData[c10Idx], h00) ||
		!Near(tSouth.HeightData[c01Idx], h00) ||
		!Near(tDiag.HeightData[c11Idx], h00) ||
		tDiag.SplatData[c11Idx * 4 + 0] != tCenter.SplatData[c00Idx * 4 + 0] ||
		tDiag.SplatData[c11Idx * 4 + 1] != tCenter.SplatData[c00Idx * 4 + 1])
		return Fail("SyncSceneTerrainSeams did not synchronize 4-tile corner without pinholes.");

	return 0;
}

// Phase L5: 레이어·높이·경사·구멍 기반 프로시저럴 식생 산출 및 지형 편집 재스냅 검증
int CheckProceduralFoliageAndResnap()
{
	using namespace Engine;
	const mat4 identity(1.0f);

	TerrainComponent terrain = MakeBrushTerrain();
	terrain.HeightData.assign(17 * 17, 0.25f); // Y = 2.5m
	TerrainUtility::EnsureLayerData(terrain);

	TerrainFoliageLayer rule{};
	rule.Enabled = true;
	rule.TargetTerrainLayer = 0;
	rule.MinLayerWeight = 0.5f;
	rule.Density = 0.5f;
	rule.MinHeight = 0.1f;
	rule.MaxHeight = 0.9f;
	rule.MinSlopeDeg = 0.0f;
	rule.MaxSlopeDeg = 45.0f;
	rule.Seed = 2026u;
	terrain.FoliageLayers.push_back(rule);

	std::vector<TerrainFoliageInstance> firstPass, secondPass;
	if (!TerrainUtility::GenerateFoliageInstances(terrain, firstPass) || firstPass.empty() ||
		!TerrainUtility::GenerateFoliageInstances(terrain, secondPass) || firstPass.size() != secondPass.size())
		return Fail("Procedural foliage generation failed or was not deterministic.");

	for (const auto& inst : firstPass)
	{
		if (!Near(inst.LocalPosition.y, 2.5f))
			return Fail("Generated foliage height did not match flat terrain height.");
	}
	{
		// 영역별 생성(카메라 주변 셀)은 전체 생성의 배치를 겹침 없이 나눠 가져야 한다.
		const f32 splitX = terrain.Width * 0.37f, splitZ = terrain.Length * 0.5f;
		const vec4 rects[] = { { 0.0f, 0.0f, splitX, splitZ }, { splitX, 0.0f, terrain.Width, splitZ },
			{ 0.0f, splitZ, splitX, terrain.Length }, { splitX, splitZ, terrain.Width, terrain.Length } };
		std::vector<TerrainFoliageInstance> merged, part;
		for (const vec4& rect : rects)
		{
			if (!TerrainUtility::GenerateFoliageInstances(terrain, part, &rect))
				return Fail("Region foliage generation failed.");
			merged.insert(merged.end(), part.begin(), part.end());
		}
		const auto byPosition = [](const auto& a, const auto& b)
			{ return std::tie(a.LocalPosition.x, a.LocalPosition.z) < std::tie(b.LocalPosition.x, b.LocalPosition.z); };
		auto full = firstPass;
		std::sort(full.begin(), full.end(), byPosition);
		std::sort(merged.begin(), merged.end(), byPosition);
		const auto same = [](const auto& a, const auto& b) { return a.LocalPosition == b.LocalPosition && a.Yaw == b.Yaw && a.Scale == b.Scale; };
		if (merged.size() != full.size() || !std::equal(merged.begin(), merged.end(), full.begin(), same))
			return Fail("Region foliage generation must partition the full placement exactly.");
	}

	auto& variantLayer = terrain.FoliageLayers.front();
	variantLayer.ModelVariants.resize(3);
	for (std::size_t i = 0; i < variantLayer.ModelVariants.size(); ++i)
		variantLayer.ModelVariants[i].ModelRoot = std::to_wstring(i);
	std::vector<TerrainFoliageInstance> variantRepeat;
	if (!TerrainUtility::GenerateFoliageInstances(terrain, secondPass) || secondPass.size() != firstPass.size() ||
		!TerrainUtility::GenerateFoliageInstances(terrain, variantRepeat) || variantRepeat.size() != firstPass.size())
		return Fail("Model variants must share the original placement count.");
	std::array<bool, 3> variantsSeen{};
	for (std::size_t i = 0; i < firstPass.size(); ++i)
	{
		const auto& placement = secondPass[i];
		if (placement.VariantIndex >= variantsSeen.size() || placement.VariantIndex != variantRepeat[i].VariantIndex ||
			placement.LocalPosition != firstPass[i].LocalPosition || placement.Scale != firstPass[i].Scale ||
			placement.Yaw != firstPass[i].Yaw || placement.LayerIndex != firstPass[i].LayerIndex)
			return Fail("Model variant selection must be deterministic and preserve placement.");
		variantsSeen[placement.VariantIndex] = true;
	}
	if (!variantsSeen[0] || !variantsSeen[1] || !variantsSeen[2])
		return Fail("The seeded fixture must select every model variant.");
	variantLayer.ModelVariants.clear();

	const uint64 legacyHash = TerrainUtility::ComputeFoliageConfigHash(terrain);
	{
		// 3단계: 렌더 전용 설정은 드로우 소스만, 타일 좌표는 배치를 무효화한다.
		auto& rule = terrain.FoliageLayers.front();
		const TerrainFoliageLayer original = rule;
		const uint64 drawHash = TerrainUtility::ComputeFoliageModelStateHash(terrain, {});
		rule.CullDistance += 10.0f;
		rule.Lod1Distance += 5.0f;
		rule.EnableTreeWind = !rule.EnableTreeWind;
		if (TerrainUtility::ComputeFoliageConfigHash(terrain) != legacyHash ||
			TerrainUtility::ComputeFoliageModelStateHash(terrain, {}) == drawHash)
			return Fail("Render-only foliage settings must refresh draw sources without regenerating placement.");
		rule = original;
		rule.UseGrassShading = !rule.UseGrassShading;
		if (TerrainUtility::ComputeFoliageModelStateHash(terrain, {}) == drawHash)
			return Fail("Toggling grass shading must refresh foliage draw sources.");
		rule = original;
		rule.ClumpDryness += 0.1f;
		if (TerrainUtility::ComputeFoliageModelStateHash(terrain, {}) == drawHash)
			return Fail("Changing clump variation must refresh foliage draw sources.");
		rule = original;
		rule.StartDistance = 30.0f;
		if (TerrainUtility::ComputeFoliageModelStateHash(terrain, {}) == drawHash)
			return Fail("Changing the card start distance must refresh foliage draw sources.");
		rule = original;
		++terrain.TileX;
		const bool tileMoved = TerrainUtility::ComputeFoliageConfigHash(terrain) != legacyHash;
		--terrain.TileX;
		if (!tileMoved)
			return Fail("Tile coordinates select variants and must invalidate placement.");
	}
	terrain.FoliageLayers.front().ScaleDensityByLayerWeight = true;
	if (TerrainUtility::ComputeFoliageConfigHash(terrain) == legacyHash ||
		!TerrainUtility::GenerateFoliageInstances(terrain, secondPass) || secondPass.size() != firstPass.size())
		return Fail("Weighted foliage must invalidate the cache and preserve full density at full weight.");

	const auto fullWeights = terrain.SplatData;
	for (std::size_t i = 0; i < terrain.SplatData.size(); i += 4)
	{
		terrain.SplatData[i] = 191u;
		terrain.SplatData[i + 1] = 64u;
	}
	if (!TerrainUtility::GenerateFoliageInstances(terrain, secondPass) || secondPass.empty() || secondPass.size() >= firstPass.size())
		return Fail("Weighted foliage must lower density between the minimum and full layer weights.");
	terrain.FoliageLayers.front().ScaleDensityByLayerWeight = false;
	if (!TerrainUtility::GenerateFoliageInstances(terrain, secondPass) || secondPass.size() != firstPass.size())
		return Fail("Turning weighted foliage off must restore the fixed-density placement rule.");
	terrain.SplatData = fullWeights;

	// L5-2: 지형 높이를 0.75(7.5m)로 올리고 중앙에 Hole을 칠한 뒤 Resnap 검증
	terrain.IsFoliageDirty = false;
	std::fill(terrain.HeightData.begin(), terrain.HeightData.end(), 0.75f);
	terrain.MarkHeightDirty();
	if (!terrain.IsFoliageDirty)
		return Fail("MarkHeightDirty must invalidate foliage cache.");

	TerrainUtility::ApplyAttributePaint(terrain, vec3(0.0f), identity, static_cast<uint8>(ETerrainAttribute::Hole), 4.0f);
	const std::size_t beforeCount = firstPass.size();
	const uint32 removed = TerrainUtility::ResnapFoliageInstances(terrain, firstPass);
	if (removed == 0u || firstPass.size() != beforeCount - removed)
		return Fail("ResnapFoliageInstances did not remove instances over Hole cells.");

	for (const auto& inst : firstPass)
	{
		if (!Near(inst.LocalPosition.y, 7.5f))
			return Fail("ResnapFoliageInstances did not update foliage Y to new terrain height.");
	}

	return 0;
}

int CheckFoliageModelBounds()
{
	using namespace Engine;
	std::array<FoliagePartBounds, 3> parts{};
	parts[0].LocalBounds = BoundingBox(vec3(-1.0f, 0.0f, -1.0f), vec3(1.0f, 4.0f, 1.0f));
	parts[0].ModelLocalTransform = glm::translate(mat4(1.0f), vec3(5.0f, 0.0f, 0.0f));
	parts[0].ModelLocalTransform = glm::scale(parts[0].ModelLocalTransform, vec3(-2.0f, 1.0f, 1.0f));
	parts[1].LocalBounds = BoundingBox(vec3(-1.0f), vec3(1.0f));
	parts[1].ModelLocalTransform = glm::translate(mat4(1.0f), vec3(0.0f, 10.0f, 0.0f));
	parts[1].ModelLocalTransform[1][0] = 1.0f;
	parts[2].LocalBounds = BoundingBox(vec3(-1.0f), vec3(1.0f));
	parts[2].ModelLocalTransform = glm::translate(mat4(1.0f), vec3(0.0f, 0.0f, -4.0f));

	BoundingBox bounds;
	f32 radius = 0.0f;
	if (!TerrainUtility::ComputeFoliageModelBounds(parts, bounds, radius) ||
		bounds.min != vec3(-2.0f, -1.0f, -5.0f) || bounds.max != vec3(7.0f, 11.0f, 1.0f))
		return Fail("Foliage model bounds must include transformed parts and LODs, including mirror and shear.");

	const double expectedRadius = std::sqrt(195.0);
	if (static_cast<double>(radius) < expectedRadius || !Near(radius, static_cast<f32>(expectedRadius)))
		return Fail("Foliage model radius must conservatively enclose the combined AABB around the model origin.");

	const BoundingBox originalBounds = bounds;
	const f32 originalRadius = radius;
	const auto unchanged = [&]() { return bounds.min == originalBounds.min && bounds.max == originalBounds.max && radius == originalRadius; };
	if (TerrainUtility::ComputeFoliageModelBounds({}, bounds, radius) || !unchanged())
		return Fail("An empty Foliage model must fail without modifying its output.");
	parts[1].LocalBounds.min.x = std::numeric_limits<f32>::quiet_NaN();
	if (TerrainUtility::ComputeFoliageModelBounds(parts, bounds, radius) || !unchanged())
		return Fail("Invalid Foliage part bounds must fail without modifying the output.");
	parts[1].LocalBounds.min.x = -1.0f;
	parts[1].ModelLocalTransform[0][3] = 1.0f;
	if (TerrainUtility::ComputeFoliageModelBounds(parts, bounds, radius) || !unchanged())
		return Fail("A non-affine Foliage part transform must fail without modifying the output.");
	parts[1].ModelLocalTransform = mat4(1.0f);
	parts[1].LocalBounds = BoundingBox(vec3((std::numeric_limits<f32>::max)()), vec3((std::numeric_limits<f32>::max)()));
	if (TerrainUtility::ComputeFoliageModelBounds(parts, bounds, radius) || !unchanged())
		return Fail("An unrepresentable Foliage model radius must fail without modifying the output.");
	return 0;
}

int CheckFoliagePartInstances()
{
	using namespace Engine;
	auto trunk = std::make_shared<FoliageDrawSource>();
	auto leaves = std::make_shared<FoliageDrawSource>();
	std::array<FoliagePartInstanceTarget, 2> targets{ FoliagePartInstanceTarget{ trunk }, FoliagePartInstanceTarget{ leaves } };
	targets[1].modelLocalTransform = glm::translate(mat4(1.0f), vec3(3.0f, 4.0f, 0.0f));
	targets[1].modelLocalTransform[1][0] = 0.5f;

	FoliageGpuInstance instance{};
	instance.instance.worldMatrix = glm::translate(mat4(1.0f), vec3(10.0f, 2.0f, -3.0f));
	instance.instance.worldMatrix = glm::scale(instance.instance.worldMatrix, vec3(2.0f));
	instance.instance.pickingData = vec4(7.0f, 1.0f, 0.0f, 0.0f);
	instance.instance.customData = vec4(1.0f, 2.0f, 3.0f, 4.0f);
	instance.centerRadius = vec4(10.0f, 2.0f, -3.0f, 12.0f);
	if (!AppendFoliagePartInstances(targets, instance) || trunk->instances.size() != 1u || leaves->instances.size() != 1u)
		return Fail("A Foliage placement must be added to every part source.");
	if (trunk->instances[0].instance.worldMatrix != instance.instance.worldMatrix ||
		leaves->instances[0].instance.worldMatrix != instance.instance.worldMatrix * targets[1].modelLocalTransform ||
		trunk->instances[0].centerRadius != instance.centerRadius || leaves->instances[0].centerRadius != instance.centerRadius ||
		trunk->instances[0].instance.pickingData != instance.instance.pickingData ||
		leaves->instances[0].instance.pickingData != instance.instance.pickingData ||
		leaves->instances[0].instance.customData != instance.instance.customData)
		return Fail("Foliage parts must compose local matrices while preserving shared bounds and instance data.");

	const auto unchanged = [&]() { return trunk->instances.size() == 1u && leaves->instances.size() == 1u; };
	if (AppendFoliagePartInstances({}, instance) || !unchanged())
		return Fail("An empty Foliage part list must not modify existing sources.");
	targets[1].source.reset();
	if (AppendFoliagePartInstances(targets, instance) || !unchanged())
		return Fail("A missing Foliage part source must roll back previously appended parts.");
	targets[1].source = leaves;
	targets[1].modelLocalTransform[0][3] = 1.0f;
	if (AppendFoliagePartInstances(targets, instance) || !unchanged())
		return Fail("A non-affine Foliage part transform must roll back previously appended parts.");
	targets[1].modelLocalTransform = mat4(1.0f);
	targets[1].modelLocalTransform[0][0] = (std::numeric_limits<f32>::max)();
	if (AppendFoliagePartInstances(targets, instance) || !unchanged())
		return Fail("An overflowing Foliage world transform must roll back previously appended parts.");
	instance.instance.worldMatrix[0][0] = std::numeric_limits<f32>::quiet_NaN();
	if (AppendFoliagePartInstances(targets, instance) || !unchanged())
		return Fail("A non-finite Foliage placement must not modify part sources.");
	return 0;
}

int CheckFoliageMotionIds()
{
	using namespace Engine;
	uint32 firstBase = 0u;
	uint32 secondBase = 0u;
	if (!TryGetFoliageMotionBase(0u, 2u, firstBase) || firstBase != 0x10000u ||
		!TryGetFoliageMotionBase(1u, 2u, secondBase))
		return Fail("Foliage motion ranges must preserve the original first-part IDs.");

	uint32 unchanged = 123u;
	if (TryGetFoliageMotionBase(0u, 0u, unchanged) ||
		TryGetFoliageMotionBase(0u, FoliageMaxExactInstanceCount + 1u, unchanged) ||
		TryGetFoliageMotionBase(63u, FoliageMaxExactInstanceCount, unchanged) || unchanged != 123u)
		return Fail("Invalid or overflowing Foliage motion ranges must fail without modifying their output.");
	uint32 lastBase = 0u;
	constexpr uint32 lastSlot = ((std::numeric_limits<uint32>::max)() - FoliageMotionFirstSubId) / FoliageMotionLodSlots;
	if (!TryGetFoliageMotionBase(lastSlot, 1u, lastBase) || lastBase != 0xfffffffcu ||
		TryGetFoliageMotionBase(lastSlot + 1u, 1u, unchanged))
		return Fail("Foliage motion range allocation must check the uint32 boundary.");

	auto first = std::make_shared<FoliageDrawSource>();
	first->motionIdBase = firstBase;
	first->motionInstanceCount = 2u;
	first->lodCount = 2u;
	first->transition = vec4(40.0f, 48.0f, 0.0f, 0.0f);
	FoliageGpuInstance instance{};
	instance.instance.pickingData.x = 1.0f;
	instance.centerRadius = vec4(44.0f, 0.0f, 0.0f, 1.0f);
	first->instances.push_back(instance);

	auto second = std::make_shared<FoliageDrawSource>();
	second->motionIdBase = secondBase;
	second->motionInstanceCount = 2u;
	second->lodCount = 2u;
	second->transition = first->transition;
	second->instances.push_back(instance);
	const vec3 eye(0.0f);
	std::vector<StaticDrawCommand> commands;
	AppendFoliageCpuDraws({ first, { 1u, 9u, 0u }, 42u, false }, &eye, false, commands);
	AppendFoliageCpuDraws({ second, { 1u, 9u, 0u }, 42u, false }, &eye, false, commands);
	if (commands.size() != 4u)
		return Fail("Both Foliage parts must produce both LODs in the transition.");
	if (commands[0].objectId.subId != firstBase + 4u || commands[1].objectId.subId != firstBase + 5u)
		return Fail("The first Foliage part must preserve the original instance and LOD sub-IDs.");
	for (std::size_t i = 0; i < commands.size(); ++i)
	{
		if (!commands[i].objectId.IsValid() || commands[i].pickingId != 42u)
			return Fail("Foliage parts must keep the same picking ID and valid motion IDs.");
		for (std::size_t j = 0; j < i; ++j)
		{
			constexpr uint64 motionMask = (1ull << 62u) - 1u;
			if ((commands[i].objectId.GetKey() & motionMask) == (commands[j].objectId.GetKey() & motionMask))
				return Fail("Foliage parts and LODs must not share a motion history key.");
		}
	}
	{
		// 4단계: 그림자 정책은 그림자 패스만 거르고 기본값은 기존 그림자 제출을 유지한다.
		auto shadowed = std::make_shared<FoliageDrawSource>(*first);
		const FoliageDrawBatch shadowBatch{ shadowed, { 1u, 9u, 0u }, 42u, false };
		const auto countDraws = [&](bool shadowPass)
			{
				std::vector<StaticDrawCommand> drawn;
				AppendFoliageCpuDraws(shadowBatch, &eye, false, drawn, shadowPass);
				return drawn.size();
			};
		const std::size_t mainCount = countDraws(false);
		ApplyFoliageShadowPolicy(*shadowed, true, 0.0f);
		if (countDraws(true) == 0u || shadowed->shadowRange)
			return Fail("The default foliage shadow policy must keep the existing shadow draws.");
		ApplyFoliageShadowPolicy(*shadowed, true, 30.0f); // 인스턴스는 44m에 있다.
		if (countDraws(true) != 0u || countDraws(false) != mainCount || !shadowed->shadowRange ||
			*shadowed->shadowRange != vec2(30.0f) || !IsFoliageFadeConfigurationValid(*shadowed))
			return Fail("Foliage shadow distance must limit only shadow draws.");
		shadowed->shadowRange.reset();
		ApplyFoliageShadowPolicy(*shadowed, false, 0.0f);
		if (countDraws(true) != 0u || countDraws(false) != mainCount)
			return Fail("Disabling foliage shadows must keep the main pass draws.");
		shadowed->range = vec2(100.0f, 90.0f);
		ApplyFoliageShadowPolicy(*shadowed, true, 200.0f);
		if (!shadowed->shadowRange || *shadowed->shadowRange != vec2(100.0f, 90.0f))
			return Fail("Foliage shadow distance must not extend past the draw range.");
	}
	{
		// C2: 거리 솎기는 시작 거리 안을 건드리지 않고, 밖에서는 falloff/거리 비율만 남기며 남은 인스턴스를 키운다.
		FoliageDensityThin thin;
		if (!ThinFoliageByDistance(30.0f, vec3(1.0f, 0.0f, 2.0f), 29.0f, thin) || thin.scale != 1.0f || thin.fade != 0.0f ||
			!ThinFoliageByDistance(0.0f, vec3(1.0f, 0.0f, 2.0f), 500.0f, thin) || thin.scale != 1.0f)
			return Fail("Foliage density thinning must not affect instances inside the falloff distance or when disabled.");
		const auto keptFraction = [&](f32 distance, f32 expectedScale)
			{
				uint32 kept = 0u;
				for (int z = 0; z < 100; ++z)
					for (int x = 0; x < 100; ++x)
						if (ThinFoliageByDistance(30.0f, vec3(x * 0.731f, 0.0f, z * 0.613f), distance, thin))
						{
							++kept;
							if (std::abs(thin.scale - expectedScale) > 1e-4f || thin.fade < 0.0f || thin.fade > 1.0f) return -1.0f;
						}
				return static_cast<f32>(kept) / 10000.0f;
			};
		const f32 quarter = keptFraction(120.0f, 2.0f);
		const f32 minimum = keptFraction(3000.0f, 1.0f / std::sqrt(FoliageMinDensityFraction));
		if (std::abs(quarter - 0.25f) > 0.02f || std::abs(minimum - FoliageMinDensityFraction) > 0.02f)
			return Fail("Foliage density thinning must keep falloff/distance of instances, clamped to the minimum fraction.");

		// 44m 원 위 64개 인스턴스: CPU 제출 결과가 공용 규칙의 예측(개수·확대)과 같아야 한다.
		auto thinned = std::make_shared<FoliageDrawSource>();
		thinned->motionInstanceCount = 0u;
		thinned->densityFalloffDistance = 22.0f;
		uint32 expected = 0u;
		for (uint32 i = 0; i < 64u; ++i)
		{
			FoliageGpuInstance ring{};
			const f32 angle = static_cast<f32>(i) * 0.098f;
			ring.centerRadius = vec4(44.0f * std::cos(angle), 0.0f, 44.0f * std::sin(angle), 1.0f);
			// 모델 부품처럼 원점이 뿌리에서 0.5m 떨어져 있다. 확대 후에도 뿌리 기준 오프셋이 같은 배율로 늘어야 한다.
			ring.instance.worldMatrix = glm::translate(mat4(1.0f), vec3(ring.centerRadius) + vec3(0.5f, 0.0f, 0.0f));
			expected += ThinFoliageByDistance(22.0f, vec3(ring.centerRadius), glm::length(vec3(ring.centerRadius) - eye), thin) ? 1u : 0u;
			thinned->instances.push_back(ring);
		}
		std::vector<StaticDrawCommand> drawn;
		AppendFoliageCpuDraws({ thinned, { 1u, 9u, 0u }, 42u, false }, &eye, false, drawn);
		if (expected == 0u || expected == 64u || drawn.size() != expected || std::any_of(drawn.begin(), drawn.end(),
			[](const auto& command)
			{
				if (!command.worldBounds) return true;
				const vec3 offset = vec3(command.worldMatrix[3]) - (command.worldBounds->min + command.worldBounds->max) * 0.5f;
				return std::abs(glm::length(vec3(command.worldMatrix[0])) - std::sqrt(2.0f)) > 1e-3f ||
					glm::length(offset - vec3(0.5f * std::sqrt(2.0f), 0.0f, 0.0f)) > 1e-3f;
			}))
			return Fail("CPU foliage draws must scale thinned instances about the instance root, as the shared rule does.");
	}

	commands.clear();
	AppendFoliageCpuDraws({ first, { 1u, 9u, 0u }, 42u, false, 100u, 2u }, &eye, false, commands);
	AppendFoliageCpuDraws({ second, { 1u, 9u, 0u }, 42u, false, 100u, 2u }, &eye, false, commands);
	if (commands.size() != 4u || std::any_of(commands.begin(), commands.end(),
		[](const auto& command) { return command.pickingId != 101u; }))
		return Fail("All parts and LODs of the same Foliage instance must share its individual picking ID.");
	second->motionInstanceCount = 0u;
	for (const f32 invalidIndex : std::array{ 1.0f, -1.0f, 0.5f, std::numeric_limits<f32>::quiet_NaN() })
	{
		second->instances[0].instance.pickingData.x = invalidIndex;
		commands.clear();
		AppendFoliageCpuDraws({ second, { 1u, 9u, 0u }, 42u, false, 0x00ffffffu, 1u }, &eye, false, commands);
		if (commands.size() != 2u || commands[0].pickingId != 42u)
			return Fail("An invalid instance index must use the tile picking ID.");
	}
	second->instances[0].instance.pickingData.x = 0.0f;
	commands.clear();
	AppendFoliageCpuDraws({ second, { 1u, 9u, 0u }, 42u, false, 0x00ffffffu, 1u }, &eye, false, commands);
	if (commands.size() != 2u || commands[0].pickingId != 0x00ffffffu || commands[0].objectId.IsValid())
		return Fail("Individual picking must support the last ID independently of motion tracking.");
	commands.clear();
	AppendFoliageCpuDraws({ second, { 1u, 9u, 0u }, 42u, false, 0x00ffffffu, 2u }, &eye, false, commands);
	if (commands.size() != 2u || commands[0].pickingId != 42u)
		return Fail("An invalid picking range must use the tile picking ID.");
	second->motionInstanceCount = 2u;
	second->instances[0].instance.pickingData.x = 1.0f;
	commands.clear();
	AppendFoliageCpuDraws({ first, { 1u, 9u, 0u }, 42u, false }, &eye, false, commands);

	const uint64 previousStamp = commands[0].motionStamp;
	first->motionInstanceCount = 3u;
	commands.clear();
	AppendFoliageCpuDraws({ first, { 1u, 9u, 0u }, 42u, false }, &eye, false, commands);
	if (commands.size() != 2u || commands[0].objectId.subId != firstBase + 4u || commands[0].motionStamp == previousStamp)
		return Fail("Changing the Foliage instance count must invalidate the previous motion layout.");

	for (const f32 invalidIndex : std::array{ 2.0f, -1.0f, 0.5f, std::numeric_limits<f32>::quiet_NaN() })
	{
		commands.clear();
		second->instances[0].instance.pickingData.x = invalidIndex;
		AppendFoliageCpuDraws({ second, { 1u, 9u, 0u }, 42u, false }, &eye, false, commands);
		if (commands.size() != 2u || commands[0].objectId.IsValid() || commands[1].objectId.IsValid() ||
			commands[0].pickingId != 42u)
			return Fail("An invalid Foliage index must disable motion tracking without suppressing rendering or picking.");
	}
	return 0;
}

int CheckFoliageLodSelection()
{
	using namespace Engine;
	FoliageDrawSource source{};
	source.lodCount = 3u;
	source.transition = vec4(40.0f, 48.0f, 80.0f, 88.0f);
	source.range = vec2(120.0f, 96.0f);
	source.mode[2] = -4.0f;
	std::array<FoliageLodChoice, 2> choices;

	if (SelectFoliageLods(source, 39.0f, false, choices) != 1u || choices[0].lod != 0u || !Near(choices[0].fade, 0.0f))
		return Fail("Foliage before the first transition must use only LOD0.");
	if (SelectFoliageLods(source, 44.0f, false, choices) != 2u || choices[0].lod != 0u || choices[1].lod != 1u ||
		!Near(choices[0].fade, 0.5f) || !Near(choices[1].fade, -0.5f))
		return Fail("Foliage LOD cross-fade must use complementary signed thresholds.");
	if (SelectFoliageLods(source, 48.0f, false, choices) != 1u || choices[0].lod != 1u)
		return Fail("The new LOD must be exclusive at the end of the fade window.");
	if (SelectFoliageLods(source, 84.0f, false, choices) != 2u || choices[0].lod != 1u || choices[1].lod != 2u)
		return Fail("Foliage must transition from LOD1 to the billboard.");
	if (SelectFoliageLods(source, 108.0f, false, choices) != 1u || choices[0].lod != 2u || !Near(choices[0].fade, 0.5f) ||
		SelectFoliageLods(source, 121.0f, false, choices) != 0u)
		return Fail("Foliage must apply the final distance fade and cutoff after LOD transitions.");
	if (SelectFoliageLods(source, 90.0f, true, choices) != 1u || choices[0].lod != 1u)
		return Fail("Foliage shadow must keep the last mesh instead of using the camera billboard.");

	source.transition.x = source.transition.y = 40.0f;
	if (SelectFoliageLods(source, 40.0f, false, choices) != 1u || choices[0].lod != 1u)
		return Fail("A zero-width Foliage LOD transition must snap without dividing by zero.");
	source.minDistance = 30.0f;
	if (SelectFoliageLods(source, 29.0f, false, choices) != 0u ||
		SelectFoliageLods(source, 29.0f, true, choices) != 0u ||
		SelectFoliageLods(source, 30.0f, false, choices) != 1u || choices[0].lod != 0u ||
		SelectFoliageLods(source, 121.0f, false, choices) != 0u)
		return Fail("Foliage minimum distance must include its boundary and preserve the maximum cutoff.");
	source.minDistance = 0.0f;
	if (SelectFoliageLods(source, 0.0f, false, choices) != 1u || choices[0].lod != 0u)
		return Fail("Zero minimum distance must preserve the existing unlimited near range.");
	return 0;
}

int CheckFoliageBillboardTransition()
{
	using namespace Engine;
	FoliageDrawSource part{};
	part.range = vec2(88.0f, 80.0f);
	part.shadowRange = vec2(120.0f, 96.0f);

	FoliageDrawSource billboard{};
	billboard.mode[0] = -4.0f;
	billboard.minDistance = 80.0f;
	billboard.billboardFadeInEnd = 88.0f;
	billboard.range = vec2(120.0f, 96.0f);
	if (!IsFoliageFadeConfigurationValid(part) || !IsFoliageFadeConfigurationValid(billboard))
		return Fail("Valid Foliage model and billboard fade settings were rejected.");

	std::array<FoliageLodChoice, 2> partChoice{}, billboardChoice{};
	if (SelectFoliageLods(part, 79.0f, false, partChoice) != 1u ||
		SelectFoliageLods(billboard, 79.0f, false, billboardChoice) != 0u)
		return Fail("A billboard must not appear before its minimum distance.");
	for (const f32 distance : std::array{ 80.0f, 82.0f, 84.0f, 86.0f, 88.0f })
	{
		if (SelectFoliageLods(part, distance, false, partChoice) != 1u ||
			SelectFoliageLods(billboard, distance, false, billboardChoice) != 1u ||
			!Near(partChoice[0].fade - billboardChoice[0].fade, 1.0f))
			return Fail("Foliage part and billboard fade thresholds must be complementary.");
	}
	if (SelectFoliageLods(part, 89.0f, false, partChoice) != 0u ||
		SelectFoliageLods(billboard, 89.0f, false, billboardChoice) != 1u || !Near(billboardChoice[0].fade, 0.0f))
		return Fail("Only the billboard must remain after the Foliage transition.");
	if (SelectFoliageLods(part, 100.0f, true, partChoice, true) != 1u ||
		!Near(partChoice[0].fade, 1.0f / 6.0f) ||
		SelectFoliageLods(billboard, 100.0f, true, billboardChoice, true) != 0u ||
		SelectFoliageLods(part, 121.0f, true, partChoice, true) != 0u)
		return Fail("Foliage shadows must retain the mesh using the shadow range and never use the billboard.");

	part.lodCount = 2u;
	part.transition = vec4(70.0f, 80.0f, 0.0f, 0.0f);
	if (!IsFoliageFadeConfigurationValid(part) || SelectFoliageLods(part, 79.0f, false, partChoice) != 2u ||
		SelectFoliageLods(part, 80.0f, false, partChoice) != 1u || partChoice[0].lod != 1u || !Near(partChoice[0].fade, 0.0f))
		return Fail("The last mesh LOD transition must finish before the billboard fade-out starts.");
	part.transition.y = 81.0f;
	if (IsFoliageFadeConfigurationValid(part))
		return Fail("Overlapping Foliage LOD and billboard transitions must be rejected.");
	part.lodCount = 1u;

	auto source = std::make_shared<FoliageDrawSource>();
	source->range = part.range;
	source->shadowRange = part.shadowRange;
	FoliageGpuInstance instance{};
	instance.centerRadius = vec4(100.0f, 0.0f, 0.0f, 1.0f);
	source->instances.push_back(instance);
	source->bounds = BoundingBox(vec3(99.0f, -1.0f, -1.0f), vec3(101.0f, 1.0f, 1.0f));
	const vec3 eye(0.0f);
	std::vector<StaticDrawCommand> commands;
	AppendFoliageCpuDraws({ source, { 1u, 9u, 0u }, 42u, false }, &eye, true, commands, true);
	if (commands.size() != 1u || !Near(commands[0].distanceFade, 1.0f / 6.0f))
		return Fail("CPU shadow draws must use the shadow range before distance culling.");
	commands.clear();
	AppendFoliageCpuDraws({ source, { 1u, 9u, 0u }, 42u, false }, &eye, true, commands, false);
	if (!commands.empty())
		return Fail("Non-shadow model-only draws must keep the camera range.");
	const vec3 farEye(-22.0f, 0.0f, 0.0f);
	AppendFoliageCpuDraws({ source, { 1u, 9u, 0u }, 42u, false }, &farEye, true, commands, true);
	if (!commands.empty())
		return Fail("A source outside the shadow range must not emit commands.");
	AppendFoliageCpuDraws({ source, { 1u, 9u, 0u }, 42u, false }, nullptr, true, commands, true);
	if (commands.size() != 1u)
		return Fail("Missing camera data must not reject a bounded shadow source by distance.");
	commands.clear();

	auto billboardSource = std::make_shared<FoliageDrawSource>();
	billboardSource->mode[0] = -4.0f;
	billboardSource->minDistance = 80.0f;
	billboardSource->billboardFadeInEnd = 88.0f;
	billboardSource->range = vec2(120.0f, 96.0f);
	instance.centerRadius.x = 84.0f;
	billboardSource->instances.push_back(instance);
	AppendFoliageCpuDraws({ billboardSource, { 1u, 9u, 0u }, 42u, false }, &eye, false, commands, false);
	if (commands.size() != 1u || !Near(commands[0].distanceFade, -0.5f))
		return Fail("The CPU billboard draw must carry the complementary fade-in threshold.");
	commands.clear();
	AppendFoliageCpuDraws({ billboardSource, { 1u, 9u, 0u }, 42u, false }, &eye, true, commands, true);
	if (!commands.empty())
		return Fail("The standalone billboard must not produce CPU shadow draws.");

	part.range = vec2(80.0f, 80.0f);
	billboard.billboardFadeInEnd = 80.0f;
	if (!IsFoliageFadeConfigurationValid(billboard) ||
		SelectFoliageLods(part, 80.0f, false, partChoice) != 1u || !Near(partChoice[0].fade, 0.0f) ||
		SelectFoliageLods(billboard, 80.0f, false, billboardChoice) != 1u || !Near(billboardChoice[0].fade, -1.0f) ||
		SelectFoliageLods(part, 80.01f, false, partChoice) != 0u ||
		SelectFoliageLods(billboard, 80.01f, false, billboardChoice) != 1u || !Near(billboardChoice[0].fade, 0.0f))
		return Fail("Zero-width Foliage billboard transitions must not show both sources at the boundary.");

	billboard.billboardFadeInEnd = 97.0f;
	if (IsFoliageFadeConfigurationValid(billboard))
		return Fail("Billboard fade-in must not overlap the final fade.");
	billboard.billboardFadeInEnd = 79.0f;
	if (IsFoliageFadeConfigurationValid(billboard))
		return Fail("Billboard fade-in must not end before its minimum distance.");
	billboard.billboardFadeInEnd = std::numeric_limits<f32>::quiet_NaN();
	if (IsFoliageFadeConfigurationValid(billboard))
		return Fail("Non-finite billboard fade settings must be rejected.");
	billboard.billboardFadeInEnd = 88.0f;
	billboard.lodCount = 2u;
	if (IsFoliageFadeConfigurationValid(billboard))
		return Fail("Billboard fade-in must not be used by a multi-LOD source.");
	FoliageDrawSource card;
	card.minDistance = 30.0f;
	card.billboardFadeInEnd = 38.0f;
	card.range = vec2(60.0f, 52.0f);
	if (!IsFoliageFadeConfigurationValid(card) || SelectFoliageLods(card, 29.0f, false, partChoice) != 0u ||
		SelectFoliageLods(card, 34.0f, false, partChoice) != 1u || !Near(partChoice[0].fade, -0.5f) ||
		SelectFoliageLods(card, 45.0f, false, partChoice) != 1u || !Near(partChoice[0].fade, 0.0f))
		return Fail("A grass card source must fade in from its start distance.");
	part.shadowRange = vec2(10.0f, 11.0f);
	if (IsFoliageFadeConfigurationValid(part))
		return Fail("An invalid Foliage shadow range must be rejected.");
	return 0;
}

int CheckFoliageCardPresets()
{
	using namespace Engine;
	using Preset = ETerrainFoliageCardPreset;
	const auto release = [](Mesh* mesh) { if (mesh) { mesh->Free(); delete mesh; } };
	const std::unique_ptr<Mesh, decltype(release)> none(TerrainUtility::CreateFoliageCardMesh(Preset::None), release);
	if (none) return Fail("None must use the assigned mesh instead of generating a card.");

	constexpr std::array presets{ Preset::CrossQuad, Preset::Star3Plane, Preset::BentCluster };
	constexpr std::array<uint32, 3> vertexCounts{ 8u, 12u, 18u };
	constexpr std::array<uint32, 3> indexCounts{ 12u, 18u, 36u };
	for (std::size_t i = 0; i < presets.size(); ++i)
	{
		const std::unique_ptr<Mesh, decltype(release)> mesh(TerrainUtility::CreateFoliageCardMesh(presets[i]), release);
		if (!mesh || mesh->GetVertexCount() != vertexCounts[i] || mesh->GetIndexCount() != indexCounts[i])
			return Fail("Foliage card preset has the wrong topology.");
		const auto& raw = mesh->GetRawStreamData(EMeshStream::Material);
		if (raw.size() != vertexCounts[i] * sizeof(VertexMaterial))
			return Fail("Foliage card mesh must include the material vertex stream.");
		for (uint32 v = 0; v < vertexCounts[i]; ++v)
		{
			VertexMaterial vertex{};
			std::memcpy(&vertex, raw.data() + v * sizeof(vertex), sizeof(vertex));
			const f32 height = i == 2 ? static_cast<f32>((v % 6u) / 2u) * 0.5f : static_cast<f32>((v % 4u) / 2u);
			if (!Near(vertex.texCoord.y, height) || !Near(vertex.color.a, height) || vertex.normal.y <= 0.0f)
				return Fail("Card vertices must preserve root/tip UV, wind weight and the upward normal bias.");
		}
	}

	TerrainComponent terrain = MakeBrushTerrain();
	TerrainUtility::EnsureLayerData(terrain);
	const std::size_t center = (8u * 17u + 8u) * 4u;
	terrain.SplatData[center] = 64u;
	terrain.SplatDataExtra[center + 3u] = 192u;
	std::array<vec3, TerrainComponent::MaxLayers> layerColors;
	layerColors.fill(vec3(0.0f));
	layerColors.front() = vec3(1.0f, 0.0f, 0.0f);
	layerColors.back() = vec3(0.0f, 1.0f, 0.0f);
	const vec3 tint = TerrainUtility::SampleFoliageRootColor(terrain, vec3(0.0f), layerColors);
	if (!Near(tint.r, 0.25f) || !Near(tint.g, 0.75f) || !Near(tint.b, 0.0f))
		return Fail("Foliage root color must normalize contributions across both splat maps.");

	// ColorBake: 해상도가 맞는 결과가 있으면 그 색을 선형 공간에서 쌍선형으로 읽고, 결과가 바뀌면 드로우 해시가 바뀐다.
	const uint64 hashWithoutBake = TerrainUtility::ComputeFoliageModelStateHash(terrain, {});
	auto bake = std::make_shared<TerrainColorBake>();
	bake->axisCount = terrain.Resolution + 1u;
	bake->pixels.assign(static_cast<std::size_t>(bake->axisCount) * bake->axisCount, 0xFF0000FFu); // sRGB 빨강
	const uint32 centerVertex = (terrain.Resolution / 2u) * bake->axisCount + terrain.Resolution / 2u;
	bake->pixels[centerVertex] = 0xFF00FF00u; // sRGB 초록
	terrain.ColorBake = bake;
	const vec3 baked = TerrainUtility::SampleFoliageRootColor(terrain, vec3(0.0f), layerColors);
	if (!Near(baked.r, 0.0f) || !Near(baked.g, 1.0f) || !Near(baked.b, 0.0f))
		return Fail("Foliage root color must read the color bake at a vertex.");
	const f32 halfCell = 0.5f * terrain.Width / static_cast<f32>(terrain.Resolution);
	const vec3 between = TerrainUtility::SampleFoliageRootColor(terrain, vec3(halfCell, 0.0f, 0.0f), layerColors);
	if (!Near(between.r, 0.5f) || !Near(between.g, 0.5f) || !Near(between.b, 0.0f))
		return Fail("Foliage root color must interpolate the color bake in linear space.");
	const uint64 hashBeforeResult = TerrainUtility::ComputeFoliageModelStateHash(terrain, {});
	++bake->generation;
	if (TerrainUtility::ComputeFoliageModelStateHash(terrain, {}) == hashBeforeResult || hashBeforeResult != hashWithoutBake)
		return Fail("Only a new color bake result must change the foliage draw hash.");
	bake->axisCount = terrain.Resolution; // 해상도가 다른 옛 결과
	const vec3 fallback = TerrainUtility::SampleFoliageRootColor(terrain, vec3(0.0f), layerColors);
	if (!Near(fallback.r, tint.r) || !Near(fallback.g, tint.g) || !Near(fallback.b, tint.b))
		return Fail("Foliage root color must ignore a color bake for another resolution.");
	return 0;
}

// Phase L6: 비파괴 Heightfield 레시피 결정성·월드 연속 멀티 타일 경계 일치·바이옴 자동 스플랫 검증
int CheckProceduralRecipeAndBiomes()
{
	using namespace Engine;

	// 1. L6-1 레시피 결정성 (Mountain 프리셋: DomainWarp + Ridged + fBM + ThermalErosion)
	{
		TerrainComponent a = MakeBrushTerrain();
		TerrainComponent b = MakeBrushTerrain();
		const auto recipe = TerrainUtility::MakeProceduralRecipePreset(0u, 777u);
		if (!TerrainUtility::EvaluateProceduralRecipe(a, recipe, vec2(0.0f)) ||
			!TerrainUtility::EvaluateProceduralRecipe(b, recipe, vec2(0.0f)) ||
			a.HeightData != b.HeightData)
			return Fail("Procedural landscape recipe must be deterministic.");
		for (f32 h : a.HeightData)
			if (!std::isfinite(h) || h < 0.0f || h > 1.0f)
				return Fail("Procedural recipe produced out-of-range height.");
	}

	// 2. L6-3 월드 좌표 연속성: 인접 타일 (0,0)과 (1,0)의 공유 경계 높이가 심 동기화 없이도 정확히 일치해야 한다.
	{
		TerrainProceduralRecipe seamlessRecipe{};
		seamlessRecipe.BaseHeight = 0.1f;
		TerrainProceduralOp warp{};
		warp.Type = ETerrainProceduralOpType::DomainWarp;
		warp.Seed = 55u; warp.Frequency = 0.04f; warp.ParamA = 4.0f;
		seamlessRecipe.Ops.push_back(warp);
		TerrainProceduralOp fbm{};
		fbm.Type = ETerrainProceduralOpType::Fbm;
		fbm.Blend = ETerrainOpBlendMode::Add;
		fbm.Seed = 88u; fbm.Frequency = 0.08f; fbm.Octaves = 4; fbm.Amplitude = 0.7f;
		seamlessRecipe.Ops.push_back(fbm);

		TerrainComponent leftTile = MakeBrushTerrain();
		TerrainComponent rightTile = MakeBrushTerrain();
		if (!TerrainUtility::EvaluateProceduralRecipe(leftTile, seamlessRecipe, vec2(0.0f, 0.0f)) ||
			!TerrainUtility::EvaluateProceduralRecipe(rightTile, seamlessRecipe, vec2(16.0f, 0.0f)))
			return Fail("World-continuous recipe evaluation failed.");

		for (uint32 z = 0; z <= 16; ++z)
		{
			if (!Near(leftTile.HeightData[z * 17 + 16], rightTile.HeightData[z * 17 + 0]))
				return Fail("Adjacent procedural tiles did not match seamlessly along shared world edge.");
		}
	}

	// 3. L6-2 바이옴 자동 스플랫 & Hole 보존 검증
	{
		TerrainComponent biomeTerrain = MakeBrushTerrain();
		biomeTerrain.HeightData.assign(17 * 17, 0.5f);
		// 경사에 영향받지 않도록 양쪽 모서리의 경사 계산에 쓰이는 이웃 높이도 맞춘다.
		biomeTerrain.HeightData[0] = biomeTerrain.HeightData[1] = biomeTerrain.HeightData[17] = 0.05f;
		biomeTerrain.HeightData[16 * 17 + 16] = biomeTerrain.HeightData[16 * 17 + 15] =
			biomeTerrain.HeightData[15 * 17 + 16] = 0.90f;
		TerrainUtility::EnsureLayerData(biomeTerrain);
		biomeTerrain.AttributeData[8 * 17 + 8] = static_cast<uint8>(ETerrainAttribute::Hole);

		const auto rules = TerrainUtility::MakeDefaultBiomeRules();
		if (!TerrainUtility::ApplyBiomeAutoSplat(biomeTerrain, rules, true))
			return Fail("ApplyBiomeAutoSplat failed.");

		if (biomeTerrain.AttributeData[8 * 17 + 8] != static_cast<uint8>(ETerrainAttribute::Hole))
			return Fail("ApplyBiomeAutoSplat overwrote an existing Hole attribute.");
		if (biomeTerrain.AttributeData[0] != static_cast<uint8>(ETerrainAttribute::Water))
			return Fail("ApplyBiomeAutoSplat did not mark low elevation vertex as Water.");
		if (biomeTerrain.SplatData[(16 * 17 + 16) * 4 + 3] < 120)
			return Fail("ApplyBiomeAutoSplat did not assign peak layer to high elevation vertex.");
	}

	// 4. L6-3 GenerateWorldProceduralTiles 일괄 생성
	{
		entt::registry reg;
		for (int32 tx = 0; tx < 2; ++tx)
		{
			const auto e = reg.create();
			auto& t = reg.emplace<TerrainComponent>(e);
			t.Width = 16.0f; t.Length = 16.0f; t.MaxHeight = 10.0f; t.Resolution = 16;
			t.TileX = tx; t.TileZ = 0;
		}
		const uint32 built = TerrainUtility::GenerateWorldProceduralTiles(
			reg, entt::null, TerrainUtility::MakeProceduralRecipePreset(2u, 42u), TerrainUtility::MakeDefaultBiomeRules(), true);
		if (built != 2u)
			return Fail("GenerateWorldProceduralTiles did not generate all terrain tiles.");
	}

	// 5. 월드 미리보기는 타일 생성 순서와 무관해야 하며 승인 전에는 원본을 수정하지 않는다.
	{
		TerrainProceduralRecipe recipe{};
		recipe.BaseHeight = 0.35f;
		auto& noise = recipe.Ops.emplace_back();
		noise.Frequency = 0.1f;
		noise.Amplitude = 0.04f;
		std::vector<TerrainBiomeRule> rules(2);
		rules[0].MaxHeight = 0.5f;
		rules[1].MinHeight = 0.5f;
		rules[1].TargetLayer = 5;

		entt::registry forward, reverse;
		std::array<TerrainComponent, 2> original;
		for (int32 x = 0; x < 2; ++x)
		{
			auto& tile = original[x];
			tile = MakeBrushTerrain();
			tile.TileX = x;
			TerrainUtility::EnsureLayerData(tile);
			tile.AttributeData[18] = static_cast<uint8>(ETerrainAttribute::Hole);
			tile.AttributeData[19] = static_cast<uint8>(ETerrainAttribute::Water);
			tile.AttributeData[20] = static_cast<uint8>(ETerrainAttribute::Blocked);
			if (!TerrainUtility::InitializeEditLayers(tile))
				return Fail("World preview edit layer setup failed.");
			for (int z = 4; z <= 12; ++z)
				for (int u = 4; u <= 10 + x; ++u)
					tile.EditLayers.front().HeightDelta[z * 17 + u] = 0.4f;
			if (!TerrainUtility::RecompositeEditLayers(tile))
				return Fail("World preview sculpt setup failed.");
			for (const auto& rule : rules)
			{
				auto& layer = tile.FoliageLayers.emplace_back();
				layer.TargetTerrainLayer = rule.TargetLayer;
				layer.Density = 1.0f;
				layer.MaxSlopeDeg = 90.0f;
			}
			tile.IsDataDirty = false;
			forward.emplace<TerrainComponent>(forward.create(), tile);
		}
		for (int32 x = 1; x >= 0; --x)
			reverse.emplace<TerrainComponent>(reverse.create(), original[x]);

		const auto unchanged = [&](entt::registry& world)
		{
			const auto view = world.view<TerrainComponent>();
			if (view.size() != 2) return false;
			for (auto [entity, tile] : view.each())
			{
				if (tile.TileX < 0 || tile.TileX > 1 || tile.TileZ != 0) return false;
				const auto& before = original[tile.TileX];
				if (tile.IsDataDirty || tile.HeightData != before.HeightData ||
					tile.BaseHeightData != before.BaseHeightData ||
					tile.SplatData != before.SplatData || tile.SplatDataExtra != before.SplatDataExtra ||
					tile.AttributeData != before.AttributeData || tile.EditLayers.size() != 1 ||
					tile.EditLayers.front().HeightDelta != before.EditLayers.front().HeightDelta)
					return false;
			}
			return true;
		};
		TerrainWorldPreview a, b;
		if (!TerrainUtility::PreviewWorldProceduralTiles(forward, entt::null, recipe, rules, true, a) ||
			!TerrainUtility::PreviewWorldProceduralTiles(reverse, entt::null, recipe, rules, true, b) ||
			a.Tiles.size() != 2 || b.Tiles.size() != 2 || !unchanged(forward) || !unchanged(reverse))
			return Fail("World preview must generate both tiles without modifying either registry.");

		const auto findTile = [](const TerrainWorldPreview& preview, int32 x) -> const TerrainTilePreview*
		{
			for (const auto& tile : preview.Tiles)
				if (tile.TileX == x && tile.TileZ == 0) return &tile;
			return nullptr;
		};
		for (int32 x = 0; x < 2; ++x)
		{
			const auto* tile = findTile(a, x);
			const auto* other = findTile(b, x);
			if (!tile || !other || tile->HeightData.size() != 17 * 17 || tile->SplatData.size() != 17 * 17 * 4 ||
				tile->SplatDataExtra.size() != 17 * 17 * 4 || tile->HeightData != other->HeightData ||
				tile->BaseHeightData != other->BaseHeightData ||
				tile->SplatData != other->SplatData || tile->SplatDataExtra != other->SplatDataExtra ||
				tile->AttributeData != other->AttributeData || tile->FoliageCounts != other->FoliageCounts)
				return Fail("Terrain preview changed when tile creation order was reversed.");
			if (tile->AttributeData != original[x].AttributeData || tile->SplatData[0] != 255 ||
				tile->SplatDataExtra[(8 * 17 + 8) * 4 + 1] != 255 || tile->FoliageCounts.size() != 2 ||
				tile->FoliageCounts[0] == 0 || tile->FoliageCounts[1] == 0)
				return Fail("Preview lost protected attributes or failed to scatter both low and sculpted biomes.");
		}
		const auto& left = *findTile(a, 0);
		const auto& right = *findTile(a, 1);
		for (int z = 0; z <= 16; ++z)
		{
			const int l = z * 17 + 16, r = z * 17;
			if (!Near(left.HeightData[l], right.HeightData[r]) ||
				!std::equal(left.SplatData.begin() + l * 4, left.SplatData.begin() + l * 4 + 4,
					right.SplatData.begin() + r * 4) ||
				!std::equal(left.SplatDataExtra.begin() + l * 4, left.SplatDataExtra.begin() + l * 4 + 4,
					right.SplatDataExtra.begin() + r * 4))
				return Fail("Terrain preview produced different height or splat values at the same world edge.");
		}

		b.Tiles.back().HeightData.pop_back();
		if (TerrainUtility::ApplyWorldProceduralPreview(reverse, b) || !unchanged(reverse))
			return Fail("An invalid final tile must prevent the entire preview from being applied.");
		const auto expected = a;
		if (!TerrainUtility::ApplyWorldProceduralPreview(forward, a) || !a.Tiles.empty())
			return Fail("Applying a valid world preview must commit and consume it.");
		for (const auto& tile : expected.Tiles)
		{
			const auto& applied = forward.get<TerrainComponent>(tile.Entity);
			const auto& delta = original[tile.TileX].EditLayers.front().HeightDelta;
			if (applied.TileX != tile.TileX || !applied.IsDataDirty || applied.HeightData != tile.HeightData ||
				applied.SplatData != tile.SplatData || applied.SplatDataExtra != tile.SplatDataExtra ||
				applied.AttributeData != tile.AttributeData || applied.EditLayers.size() != 1 ||
				applied.EditLayers.front().HeightDelta != delta || applied.BaseHeightData.size() != delta.size() ||
				applied.BaseHeightData != tile.BaseHeightData)
				return Fail("Applied terrain differs from the preview or discarded a manual edit layer.");
			for (std::size_t i = 0; i < delta.size(); ++i)
				if (!Near(applied.HeightData[i], applied.BaseHeightData[i] + delta[i]))
					return Fail("Procedural terrain must compose the manual delta on top of the generated base.");
			std::vector<TerrainFoliageInstance> instances;
			if (!TerrainUtility::GenerateFoliageInstances(applied, instances))
				return Fail("Could not regenerate foliage after applying the preview.");
			std::vector<uint32> counts(2);
			for (const auto& instance : instances)
			{
				if (instance.LayerIndex >= counts.size()) return Fail("Invalid foliage layer after preview.");
				++counts[instance.LayerIndex];
			}
			if (counts != tile.FoliageCounts)
				return Fail("Preview counts must match actual placements per target terrain layer.");
		}
	}

	// 6. 한쪽만 조각한 경계도 같은 경사로 분류하고 소유자와 타일 양쪽의 변경을 감지한다.
	{
		entt::registry world;
		const auto parent = world.create();
		auto& owner = world.emplace<LandscapeComponent>(parent);
		owner.TileWidth = owner.TileLength = 16.f;
		owner.TileResolution = 16;
		owner.MaxHeight = 10.f;
		owner.FoliageLayers.emplace_back().Density = 1.f;
		auto& children = world.emplace<HierarchyComponent>(parent).children;
		for (int32 x = 0; x < 2; ++x)
		{
			const auto entity = world.create();
			children.push_back(entity);
			world.emplace<HierarchyComponent>(entity).parent = parent;
			auto& tile = world.emplace<TerrainComponent>(entity, MakeBrushTerrain());
			tile.TileX = x;
			TerrainUtility::EnsureLayerData(tile);
			if (x == 0)
			{
				if (!TerrainUtility::InitializeEditLayers(tile)) return Fail("Could not prepare edge sculpt.");
				for (int z = 0; z <= 16; ++z) tile.EditLayers.front().HeightDelta[z * 17 + 15] = 0.2f;
			}
		}
		TerrainProceduralRecipe recipe;
		recipe.BaseHeight = 0.4f;
		std::vector<TerrainBiomeRule> rules(2);
		rules[0].MaxSlopeDeg = 20.f;
		rules[1].MinSlopeDeg = 30.f;
		rules[1].TargetLayer = 1;
		TerrainWorldPreview preview;
		if (!TerrainUtility::PreviewWorldProceduralTiles(world, parent, recipe, rules, true, preview) ||
			preview.Tiles.size() != 2 || preview.Tiles[0].FoliageCounts.size() != 1 ||
			preview.Tiles[0].SplatData[(8 * 17 + 16) * 4 + 1] != 255 ||
			preview.Tiles[1].SplatData[8 * 17 * 4 + 1] != 255)
			return Fail("Both sides must classify the shared 45 degree slope using the landscape rules.");
		auto& left = world.get<TerrainComponent>(children.front());
		auto& right = world.get<TerrainComponent>(children.back());
		owner.FoliageLayers.front().Density = 0.f;
		if (TerrainUtility::ApplyWorldProceduralPreview(world, preview) || left.HeightData.front() != 0.25f)
			return Fail("A changed landscape must invalidate the preview before tile synchronization.");
		if (!TerrainUtility::PreviewWorldProceduralTiles(world, parent, recipe, rules, false, preview))
			return Fail("Height-only preview failed.");
		right.HeightData.front() = 0.8f;
		if (TerrainUtility::ApplyWorldProceduralPreview(world, preview) || left.HeightData.front() != 0.25f)
			return Fail("A changed source tile must invalidate the entire preview.");
		const auto paint = left.SplatData;
		if (!TerrainUtility::PreviewWorldProceduralTiles(world, parent, recipe, rules, false, preview) ||
			!TerrainUtility::ApplyWorldProceduralPreview(world, preview) || left.SplatData != paint ||
			!Near(left.HeightData.front(), 0.4f))
			return Fail("Height-only apply must preserve paint.");
	}

	return 0;
}

// Phase L7: 커스텀 폴오프·알파 스탬프·대칭 조각·국소 브러시·영역 복사/붙여넣기·비파괴 편집 레이어 검증
int CheckAdvancedBrushesAndEditLayers()
{
	using namespace Engine;
	const glm::mat4 identity(1.0f);

	// 1. L7-1 커스텀 폴오프 커브 단조성 및 곡률 비교
	const f32 fLin = TerrainUtility::EvaluateFalloff(0.5f, 1.0f, ETerrainFalloffCurve::Linear);
	const f32 fSph = TerrainUtility::EvaluateFalloff(0.5f, 1.0f, ETerrainFalloffCurve::Spherical);
	const f32 fTip = TerrainUtility::EvaluateFalloff(0.5f, 1.0f, ETerrainFalloffCurve::Tip);
	if (!Near(fLin, 0.5f) || !(fSph > fLin && fLin > fTip) ||
		!Near(TerrainUtility::EvaluateFalloff(0.0f, 1.0f, ETerrainFalloffCurve::Smooth), 1.0f) ||
		!Near(TerrainUtility::EvaluateFalloff(1.0f, 1.0f, ETerrainFalloffCurve::Smooth), 0.0f))
		return Fail("Custom falloff curves did not evaluate expected profile.");

	// 2. L7-1 내장 알파 스탬프(Crater) + 브러시 적용 + L7-2 월드 높이 샘플링
	const TerrainAlphaStamp crater = TerrainUtility::MakeBuiltinAlphaStamp(2u, 32u);
	if (!crater.IsValid() || TerrainUtility::SampleAlphaStamp(crater, 0.5f, 0.5f) >= TerrainUtility::SampleAlphaStamp(crater, 0.8f, 0.5f))
		return Fail("Builtin Crater alpha stamp did not form a raised rim.");

	TerrainComponent terrain = MakeBrushTerrain();
	terrain.HeightData.assign(17 * 17, 0.25f);
	TerrainBrushParams brush{};
	brush.Mode = ETerrainBrushMode::Raise;
	brush.Radius = 4.0f;
	brush.Strength = 8.0f;
	brush.Falloff = 0.5f;
	brush.AlphaStamp = &crater;
	brush.MirrorX = true;
	if (!TerrainUtility::ApplyBrush(terrain, vec3(3.0f, 0.0f, 0.0f), identity, brush, 0.5f))
		return Fail("Alpha stamp mirrored brush failed.");

	f32 wyPos = 0.0f, wyNeg = 0.0f, normH = 0.0f;
	if (!TerrainUtility::SampleHeightWorld(terrain, identity, 3.0f, 0.0f, wyPos, &normH) ||
		!TerrainUtility::SampleHeightWorld(terrain, identity, -3.0f, 0.0f, wyNeg) ||
		!Near(wyPos, wyNeg, 0.02f))
		return Fail("MirrorX sculpt or SampleHeightWorld did not produce symmetric heights.");

	// 3. L7-3 국소 브러시(Clay / Erode / Pinch) 정상 동작 및 범위 유지
	brush.AlphaStamp = nullptr;
	brush.MirrorX = false;
	for (ETerrainBrushMode m : { ETerrainBrushMode::Clay, ETerrainBrushMode::Erode, ETerrainBrushMode::Pinch })
	{
		brush.Mode = m;
		TerrainUtility::ApplyBrush(terrain, vec3(0.0f), identity, brush, 0.25f);
	}
	for (f32 h : terrain.HeightData)
		if (!std::isfinite(h) || h < 0.0f || h > 1.0f)
			return Fail("Advanced local brush produced out-of-range or non-finite height.");

	// 4. L7-3 영역 복사/붙여넣기 스탬프(높이 + 스플랫)
	TerrainComponent cpTerrain = MakeBrushTerrain();
	cpTerrain.HeightData.assign(17 * 17, 0.2f);
	TerrainUtility::EnsureLayerData(cpTerrain);
	cpTerrain.HeightData[8 * 17 + 4] = 0.7f; // x=-4, z=0에 봉우리
	cpTerrain.SplatData[(8 * 17 + 4) * 4 + 0] = 0;
	cpTerrain.SplatData[(8 * 17 + 4) * 4 + 1] = 255;

	TerrainRegionStamp stamp{};
	if (!TerrainUtility::CopyTerrainRegion(cpTerrain, vec3(-4.0f, 0.0f, 0.0f), identity, 2.5f, stamp, true) || !stamp.IsValid() || !stamp.HasSplat)
		return Fail("CopyTerrainRegion failed to capture height and splat.");
	if (!TerrainUtility::PasteTerrainRegion(cpTerrain, vec3(4.0f, 0.0f, 0.0f), identity, stamp, 1.0f, 0.35f, true))
		return Fail("PasteTerrainRegion failed.");
	if (cpTerrain.SplatData[(8 * 17 + 12) * 4 + 1] < 200)
		return Fail("PasteTerrainRegion did not transfer splat layer to destination.");

	// 5. L7-4 비파괴 편집 레이어 (가시성 토글·가중치 조절·재합성·병합)
	TerrainComponent layered = MakeBrushTerrain();
	layered.HeightData.assign(17 * 17, 0.2f);
	if (!TerrainUtility::InitializeEditLayers(layered) || layered.EditLayers.size() != 1u || layered.ActiveEditLayerIndex != 0)
		return Fail("InitializeEditLayers failed.");

	TerrainBrushParams raiseBrush{};
	raiseBrush.Mode = ETerrainBrushMode::Raise;
	raiseBrush.Radius = 3.0f;
	raiseBrush.Strength = 4.0f;
	if (!TerrainUtility::ApplyBrush(layered, vec3(0.0f), identity, raiseBrush, 0.5f))
		return Fail("Brush on active edit layer failed.");
	const f32 sculptedH = layered.HeightData[8 * 17 + 8];
	if (sculptedH <= 0.21f)
		return Fail("Active edit layer did not raise composite height.");

	layered.EditLayers[0].Visible = false;
	TerrainUtility::RecompositeEditLayers(layered);
	if (!Near(layered.HeightData[8 * 17 + 8], 0.2f))
		return Fail("Hiding edit layer did not restore base height.");

	layered.EditLayers[0].Visible = true;
	layered.EditLayers[0].Weight = 0.5f;
	TerrainUtility::RecompositeEditLayers(layered);
	const f32 halfH = layered.HeightData[8 * 17 + 8];
	if (!Near(halfH, 0.2f + (sculptedH - 0.2f) * 0.5f, 0.005f))
		return Fail("Adjusting edit layer weight did not scale delta accurately.");

	if (!TerrainUtility::BakeEditLayers(layered) || !layered.EditLayers.empty() || layered.ActiveEditLayerIndex != -1 ||
		!Near(layered.HeightData[8 * 17 + 8], halfH, 0.002f))
		return Fail("BakeEditLayers did not flatten and clear edit layers.");

	return 0;
}

// LandscapeRestructurePlan 5절 규칙 2~7: 기존 지형을 랜드스케이프로 묶는 변환(R1-3).
int CheckLandscapeConversion()
{
	using namespace Engine;
	std::unique_ptr<Scene, void (*)(Scene*)> owner(Scene::Create(), [](Scene* scene) { if (scene) scene->Release(); });
	if (!owner) return Fail("Landscape conversion: scene creation failed.");
	Scene& scene = *owner;
	auto& world = scene.GetRegistry();

	const quat yaw = glm::angleAxis(glm::radians(90.0f), vec3(0.0f, 1.0f, 0.0f));
	const auto makeEntity = [&](const vec3& position, const quat& rotation, Entity parent) -> Entity
		{
			Entity entity = scene.CreateEntity();
			const auto handle = entity.GetEntityHandle();
			world.emplace<NameComponent>(handle, L"Terrain");
			world.emplace<FlagComponent>(handle, EEntityFlag::Default);
			world.emplace<HierarchyComponent>(handle);
			world.emplace<WorldTransformComponent>(handle);
			auto& transform = world.emplace<TransformComponent>(handle);
			static_cast<void>(transform.SetLocalRotation(rotation));
			if (parent)
			{
				world.get<HierarchyComponent>(handle).parent = parent.GetEntityHandle();
				world.get<HierarchyComponent>(parent.GetEntityHandle()).children.push_back(handle);
			}
			static_cast<void>(transform.SetLocalPosition(position));
			return entity;
		};
	const auto makeTile = [&](int32 tileX, int32 tileZ, const vec3& position, const quat& rotation, Entity parent, uint32 resolution = 4) -> entt::entity
		{
			const auto handle = makeEntity(position, rotation, parent).GetEntityHandle();
			auto& terrain = world.emplace<TerrainComponent>(handle);
			terrain.Width = 8.0f;
			terrain.Length = 8.0f;
			terrain.Resolution = resolution;
			terrain.TileX = tileX;
			terrain.TileZ = tileZ;
			terrain.HeightData.assign((resolution + 1) * (resolution + 1), 0.1f * static_cast<f32>(entt::to_integral(handle) % 7));
			return handle;
		};

	// A: 회전된 2x2 격자 중 3칸, 한 칸은 LOD 설정이 다르다. B: 격자에서 벗어난 칸. C: 해상도가 다른 칸. D: 부모 아래 두 칸.
	const vec3 originA(100.0f, 5.0f, 200.0f);
	const auto gridA = [&](int32 x, int32 z) { return originA + yaw * vec3(static_cast<f32>(x) * 8.0f, 0.0f, static_cast<f32>(z) * 8.0f); };
	const auto a00 = makeTile(0, 0, gridA(0, 0), yaw, Entity::Null());
	const auto a10 = makeTile(1, 0, gridA(1, 0), yaw, Entity::Null());
	const auto a01 = makeTile(0, 1, gridA(0, 1), yaw, Entity::Null());
	world.get<TerrainComponent>(a10).LOD0Distance = 55.0f;
	const auto offGrid = makeTile(2, 0, gridA(2, 0) + vec3(0.5f, 0.0f, 0.0f), yaw, Entity::Null());
	const auto otherResolution = makeTile(1, 1, gridA(1, 1), yaw, Entity::Null(), 8);
	Entity parent = makeEntity(vec3(0.0f, 10.0f, 0.0f), quat::wxyz(1.0f, 0.0f, 0.0f, 0.0f), Entity::Null());
	const auto d00 = makeTile(0, 0, vec3(-40.0f, 0.0f, 0.0f), quat::wxyz(1.0f, 0.0f, 0.0f, 0.0f), parent);
	const auto d01 = makeTile(0, 1, vec3(-40.0f, 0.0f, 8.0f), quat::wxyz(1.0f, 0.0f, 0.0f, 0.0f), parent);
	const std::array tiles{ a00, a10, a01, offGrid, otherResolution, d00, d01 };

	if (!TransformSystem::UpdateHierarchy(world)) return Fail("Landscape conversion: initial transform update failed.");
	std::vector<mat4> worldBefore;
	std::vector<std::vector<f32>> heightsBefore;
	for (const auto tile : tiles)
	{
		mat4 matrix;
		if (!TransformSystem::TryGetWorldMatrix(world, tile, matrix)) return Fail("Landscape conversion: world matrix unavailable.");
		worldBefore.push_back(matrix);
		heightsBefore.push_back(world.get<TerrainComponent>(tile).HeightData);
	}

	const auto converted = ConvertLegacyTerrainsToLandscapes(scene);
	if (converted.TerrainCount != 7 || converted.LandscapeCount != 4 || !converted.UsedRepresentativeSettings)
		return Fail("Landscape conversion: unexpected group count or missing representative-settings warning.");

	for (std::size_t i = 0; i < tiles.size(); ++i)
	{
		mat4 matrix;
		if (!TerrainUtility::IsLandscapeTile(world, tiles[i]) || !TransformSystem::TryGetWorldMatrix(world, tiles[i], matrix))
			return Fail("Landscape conversion: a terrain was not attached to a landscape.");
		for (int c = 0; c < 4; ++c)
			for (int r = 0; r < 4; ++r)
				if (!Near(matrix[c][r], worldBefore[i][c][r], 1.0e-3f)) return Fail("Landscape conversion changed a tile world matrix.");
		if (world.get<TerrainComponent>(tiles[i]).HeightData != heightsBefore[i]) return Fail("Landscape conversion changed height data.");
	}

	const auto landscapeOf = [&](entt::entity tile) { return TerrainUtility::FindOwningLandscape(world, tile); };
	if (landscapeOf(a00) != landscapeOf(a10) || landscapeOf(a00) != landscapeOf(a01) || landscapeOf(d00) != landscapeOf(d01) ||
		landscapeOf(offGrid) == landscapeOf(a00) || landscapeOf(otherResolution) == landscapeOf(a00) || landscapeOf(d00) == landscapeOf(a00))
		return Fail("Landscape conversion grouped the wrong tiles.");
	if (world.get<HierarchyComponent>(landscapeOf(d00)).parent != parent.GetEntityHandle())
		return Fail("Landscape conversion did not keep the original parent.");
	const auto& single = world.get<TerrainComponent>(offGrid);
	if (single.TileX != 0 || single.TileZ != 0) return Fail("Single-tile landscape did not reset TileX/TileZ.");
	if (world.get<TerrainComponent>(a10).LOD0Distance != world.get<TerrainComponent>(a00).LOD0Distance ||
		world.get<LandscapeComponent>(landscapeOf(a00)).LOD0Distance != world.get<TerrainComponent>(a00).LOD0Distance)
		return Fail("Landscape conversion did not apply the representative tile settings.");

	const auto entityCount = world.view<IDComponent>().size();
	const auto again = ConvertLegacyTerrainsToLandscapes(scene);
	if (again.LandscapeCount != 0 || again.TerrainCount != 0 || world.view<IDComponent>().size() != entityCount)
		return Fail("Landscape conversion is not idempotent.");

	// R1-4: d01(0,1)은 TileX·TileZ로는 a00(0,0)의 이웃이지만 다른 랜드스케이프이므로 이음새를 맞추지 않는다.
	for (const auto tile : { a10, a01, d01 }) world.get<TerrainComponent>(tile).HeightData.assign(25, 0.5f);
	world.get<TerrainComponent>(a00).HeightData.assign(25, 0.0f);
	if (TerrainUtility::SyncSceneTerrainSeams(world, a00) != 2u || world.get<TerrainComponent>(d01).HeightData.front() != 0.5f)
		return Fail("Seam sync crossed a landscape boundary.");
	return 0;
}

// R2-1: 랜드스케이프 영역 모으기·나눠 쓰기. 그대로 나눠 쓰면 비트 단위로 같고, 공유 모서리를 바꾸면 네 타일에 모두 쓴다.
int CheckLandscapeRegionBuffer()
{
	using namespace Engine;
	entt::registry world;
	const auto landscapeEntity = world.create();
	world.emplace<LandscapeComponent>(landscapeEntity).TileResolution = 4;
	auto& children = world.emplace<HierarchyComponent>(landscapeEntity).children;
	std::array<entt::entity, 4> tiles{};
	for (int32 i = 0; i < 4; ++i)
	{
		const auto tile = world.create();
		auto& terrain = world.emplace<TerrainComponent>(tile);
		terrain.Resolution = 4;
		terrain.TileX = i % 2;
		terrain.TileZ = i / 2;
		// 경계 값이 일부러 서로 다르다. 마지막 타일에는 스플랫·속성이 없다.
		terrain.HeightData.resize(25);
		for (std::size_t k = 0; k < 25; ++k) terrain.HeightData[k] = static_cast<f32>(i * 100 + static_cast<int32>(k)) * 0.001f;
		if (i != 3)
		{
			terrain.SplatData.assign(100, static_cast<uint8>(10 + i));
			terrain.SplatDataExtra.assign(100, static_cast<uint8>(20 + i));
			terrain.AttributeData.assign(25, static_cast<uint8>(i));
		}
		world.emplace<HierarchyComponent>(tile).parent = landscapeEntity;
		children.push_back(tile);
		tiles[i] = tile;
	}
	std::array<TerrainComponent, 4> before{ world.get<TerrainComponent>(tiles[0]), world.get<TerrainComponent>(tiles[1]),
		world.get<TerrainComponent>(tiles[2]), world.get<TerrainComponent>(tiles[3]) };

	TerrainRegionBuffer region;
	if (!TerrainUtility::GatherLandscapeRegion(world, landscapeEntity, -1, -1, 9, 9, region) || region.Width != 11 || region.Tiles.size() != 4)
		return Fail("Landscape region gather failed.");
	if (region.Coverage[region.Index(-1, -1)] != 0 || region.Coverage[region.Index(8, 8)] != 1 || region.Coverage[region.Index(9, 0)] != 0)
		return Fail("Landscape region coverage is wrong.");
	// 경계 정점 (4, 0)은 (TileZ, TileX)가 가장 작은 타일 0의 오른쪽 끝 값이다. 타일 3의 빈 스플랫은 기본값으로 채운다.
	if (region.Heights[region.Index(4, 0)] != before[0].HeightData[4] || region.Splat0[region.Index(8, 8) * 4] != 255 || region.Splat1[region.Index(8, 8) * 4] != 0)
		return Fail("Landscape region gather picked the wrong source values.");

	if (TerrainUtility::ScatterLandscapeRegion(world, region) != 0u)
		return Fail("Unchanged landscape region scatter reported changes.");
	for (std::size_t i = 0; i < 4; ++i)
	{
		const auto& after = world.get<TerrainComponent>(tiles[i]);
		if (after.HeightData != before[i].HeightData || after.SplatData != before[i].SplatData || after.SplatDataExtra != before[i].SplatDataExtra ||
			after.AttributeData != before[i].AttributeData || after.IsDirty || after.IsSplatDirty || after.IsAttributeDirty || after.IsDataDirty)
			return Fail("Landscape region round trip changed tile data.");
	}

	// 네 타일이 만나는 정점 (4, 4)와 타일 3 안쪽 (6, 6)을 바꾼다.
	region.Heights[region.Index(4, 4)] = 0.75f;
	region.Splat1[region.Index(6, 6) * 4 + 2] = 99;
	if (TerrainUtility::ScatterLandscapeRegion(world, region) != 4u)
		return Fail("Shared landscape corner was not written to every tile.");
	const std::array<std::size_t, 4> cornerIndex{ 4 * 5 + 4, 4 * 5 + 0, 0 * 5 + 4, 0 };
	for (std::size_t i = 0; i < 4; ++i)
	{
		const auto& after = world.get<TerrainComponent>(tiles[i]);
		if (after.HeightData[cornerIndex[i]] != 0.75f || !after.IsDirty || !after.HeightDirtyRegion ||
			after.HeightDirtyRegion->maxX - after.HeightDirtyRegion->minX != 1)
			return Fail("Shared landscape corner write or dirty region is wrong.");
	}
	const auto& last = world.get<TerrainComponent>(tiles[3]);
	if (last.SplatDataExtra.size() != 100 || last.SplatDataExtra[(2 * 5 + 2) * 4 + 2] != 99 || last.SplatData[0] != 255)
		return Fail("Landscape region splat write did not create the missing layer data.");
	return 0;
}

// R2-2 회귀: 격자 공용 경로로 옮긴 단일 지형 브러시가 옮기기 전 구현(TerrainBrushLegacy.inl)과 비트 단위로 같다.
namespace
{
	bool SameRect(const std::optional<Engine::PixelRect>& a, const std::optional<Engine::PixelRect>& b)
	{
		if (a.has_value() != b.has_value()) return false;
		return !a || (a->minX == b->minX && a->minY == b->minY && a->maxX == b->maxX && a->maxY == b->maxY);
	}

	bool SameTerrainEdit(const Engine::TerrainComponent& a, const Engine::TerrainComponent& b)
	{
		if (a.EditLayers.size() != b.EditLayers.size()) return false;
		for (std::size_t i = 0; i < a.EditLayers.size(); ++i)
			if (a.EditLayers[i].HeightDelta != b.EditLayers[i].HeightDelta) return false;
		return a.HeightData == b.HeightData && a.SplatData == b.SplatData && a.SplatDataExtra == b.SplatDataExtra &&
			a.AttributeData == b.AttributeData && a.IsDirty == b.IsDirty && a.IsSplatDirty == b.IsSplatDirty &&
			a.IsAttributeDirty == b.IsAttributeDirty && a.IsDataDirty == b.IsDataDirty && SameRect(a.HeightDirtyRegion, b.HeightDirtyRegion) &&
			SameRect(a.SplatDirtyRegion, b.SplatDirtyRegion) && SameRect(a.AttributeDirtyRegion, b.AttributeDirtyRegion);
	}

	Engine::TerrainComponent MakeRegressionTerrain(bool withEditLayer)
	{
		using namespace Engine;
		TerrainComponent terrain;
		terrain.Width = 32.0f;
		terrain.Length = 24.0f;
		terrain.MaxHeight = 20.0f;
		terrain.Resolution = 32;
		const uint32 axis = 33;
		terrain.HeightData.resize(axis * axis);
		terrain.SplatData.resize(axis * axis * 4);
		terrain.SplatDataExtra.resize(axis * axis * 4);
		terrain.AttributeData.assign(axis * axis, 0);
		uint32 seed = 12345u;
		for (uint32 z = 0; z < axis; ++z)
			for (uint32 x = 0; x < axis; ++x)
			{
				const std::size_t i = static_cast<std::size_t>(z) * axis + x;
				terrain.HeightData[i] = 0.5f + 0.3f * std::sin(static_cast<f32>(x) * 0.37f) * std::cos(static_cast<f32>(z) * 0.23f);
				for (uint32 c = 0; c < 4; ++c)
				{
					seed = seed * 1664525u + 1013904223u;
					terrain.SplatData[i * 4 + c] = static_cast<uint8>(seed >> 24);
					terrain.SplatDataExtra[i * 4 + c] = static_cast<uint8>((seed >> 16) & 0x3Fu);
				}
			}
		if (withEditLayer)
		{
			terrain.BaseHeightData = terrain.HeightData;
			terrain.EditLayers.push_back({ "Base", true, 1.0f, std::vector<f32>(axis * axis, 0.0f) });
			terrain.EditLayers.push_back({ "Sculpt", true, 0.7f, std::vector<f32>(axis * axis, 0.0f) });
			terrain.ActiveEditLayerIndex = 1;
		}
		return terrain;
	}
}

int CheckBrushRegression()
{
	using namespace Engine;
	const mat4 world = glm::translate(mat4(1.0f), vec3(5.0f, 1.0f, -3.0f)) * glm::rotate(mat4(1.0f), 0.3f, vec3(0.0f, 1.0f, 0.0f));
	const auto toWorld = [&](f32 x, f32 y, f32 z) { return vec3(world * vec4(x, y, z, 1.0f)); };
	// 가운데, 가장자리에 걸침, 모서리에 걸침
	const std::array<vec3, 3> hits{ toWorld(1.3f, 4.0f, -0.7f), toWorld(14.5f, 6.0f, 2.0f), toWorld(-15.2f, 2.0f, -11.4f) };
	const TerrainAlphaStamp stamp = TerrainUtility::MakeBuiltinAlphaStamp(1u, 16u);

	const ETerrainBrushMode modes[] = { ETerrainBrushMode::Raise, ETerrainBrushMode::Lower, ETerrainBrushMode::Smooth, ETerrainBrushMode::Flatten,
		ETerrainBrushMode::Noise, ETerrainBrushMode::Terrace, ETerrainBrushMode::Erode, ETerrainBrushMode::Pinch, ETerrainBrushMode::Clay };
	for (const bool editLayer : { false, true })
		for (const ETerrainBrushMode mode : modes)
			for (std::size_t h = 0; h < hits.size(); ++h)
			{
				TerrainBrushParams params;
				params.Mode = mode;
				params.Radius = 6.0f;
				params.Strength = 3.0f;
				params.TargetHeight = 8.0f;
				params.NoiseScale = 0.3f;
				params.NoiseSeed = 7u;
				params.TerraceSteps = 5.0f;
				params.TerraceSharpness = 1.0f; // 예전 브러시(반올림 계단)와 비교한다
				params.DabIndex = static_cast<uint32>(h) + 3u;
				params.ScaleJitter = 0.3f;
				params.RotationJitterDeg = 20.0f;
				params.FalloffCurve = static_cast<ETerrainFalloffCurve>(h % 4);
				params.AlphaStamp = h == 1 ? &stamp : nullptr;
				params.MirrorX = h != 2;
				params.MirrorZ = h == 0;
				auto legacy = MakeRegressionTerrain(editLayer);
				auto current = legacy;
				// 같은 지형에 두 번 칠해 앞선 더티 범위와의 합치기도 비교한다.
				for (int pass = 0; pass < 2; ++pass)
				{
					const bool a = TerrainLegacy::ApplyBrush(legacy, hits[h], world, params, 0.1f);
					const bool b = TerrainUtility::ApplyBrush(current, hits[h], world, params, 0.1f);
					if (a != b || !SameTerrainEdit(legacy, current)) return Fail("ApplyBrush differs from the pre-R2-2 implementation.");
				}
			}

	for (std::size_t h = 0; h < hits.size(); ++h)
	{
		auto legacy = MakeRegressionTerrain(false);
		auto current = legacy;
		const vec3 end = hits[(h + 1) % hits.size()];
		if (TerrainLegacy::ApplyRamp(legacy, hits[h], end, world, 4.0f, 0.8f) != TerrainUtility::ApplyRamp(current, hits[h], end, world, 4.0f, 0.8f) ||
			!SameTerrainEdit(legacy, current))
			return Fail("ApplyRamp differs from the pre-R2-2 implementation.");

		TerrainPaintMask mask;
		mask.UseHeightMask = h == 1;
		mask.MinHeight = 0.3f;
		mask.MaxHeight = 0.7f;
		mask.UseSlopeMask = h != 1;
		mask.MinSlopeDeg = 2.0f;
		mask.MaxSlopeDeg = 60.0f;
		for (uint32 layer : { 0u, 5u })
			if (TerrainLegacy::ApplyPaint(legacy, hits[h], world, layer, 5.0f, 0.4f, 0.6f, mask, h != 2, h == 0) !=
				TerrainUtility::ApplyPaint(current, hits[h], world, layer, 5.0f, 0.4f, 0.6f, mask, h != 2, h == 0) || !SameTerrainEdit(legacy, current))
				return Fail("ApplyPaint differs from the pre-R2-2 implementation.");

		if (TerrainLegacy::ApplyAttributePaint(legacy, hits[h], world, 2u, 3.5f) != TerrainUtility::ApplyAttributePaint(current, hits[h], world, 2u, 3.5f) ||
			!SameTerrainEdit(legacy, current))
			return Fail("ApplyAttributePaint differs from the pre-R2-2 implementation.");

		TerrainRegionStamp copied;
		if (!TerrainUtility::CopyTerrainRegion(MakeRegressionTerrain(false), hits[0], world, 4.0f, copied, true))
			return Fail("CopyTerrainRegion failed for the regression stamp.");
		if (TerrainLegacy::PasteTerrainRegion(legacy, hits[h], world, copied, 0.8f, 0.4f, true) !=
			TerrainUtility::PasteTerrainRegion(current, hits[h], world, copied, 0.8f, 0.4f, true) || !SameTerrainEdit(legacy, current))
			return Fail("PasteTerrainRegion differs from the pre-R2-2 implementation.");
	}

	// 스플랫·속성이 없는 지형: 페인트 전에 레이어 데이터를 만드는 순서도 같다.
	{
		auto legacy = MakeRegressionTerrain(false);
		legacy.SplatData.clear();
		legacy.SplatDataExtra.clear();
		legacy.AttributeData.clear();
		auto current = legacy;
		if (TerrainLegacy::ApplyPaint(legacy, hits[0], world, 3u, 5.0f, 0.0f, 0.6f, {}, false, false) !=
			TerrainUtility::ApplyPaint(current, hits[0], world, 3u, 5.0f, 0.0f, 0.6f, {}, false, false) || !SameTerrainEdit(legacy, current))
			return Fail("ApplyPaint early-out differs from the pre-R2-2 implementation.");
		if (TerrainLegacy::ApplyPaint(legacy, hits[0], world, 3u, 5.0f, 0.5f, 0.6f, {}, false, false) !=
			TerrainUtility::ApplyPaint(current, hits[0], world, 3u, 5.0f, 0.5f, 0.6f, {}, false, false) || !SameTerrainEdit(legacy, current))
			return Fail("ApplyPaint on missing layer data differs from the pre-R2-2 implementation.");
	}

	// 랜드스케이프 영역 경로: 1타일 영역은 단일 지형 경로와 같은 결과, 2타일에 걸친 붓질은 경계가 같은 값으로 남는다.
	{
		entt::registry reg;
		const auto landscapeEntity = reg.create();
		auto& landscape = reg.emplace<LandscapeComponent>(landscapeEntity);
		landscape.TileWidth = 32.0f;
		landscape.TileLength = 24.0f;
		landscape.MaxHeight = 20.0f;
		landscape.TileResolution = 32;
		auto& children = reg.emplace<HierarchyComponent>(landscapeEntity).children;
		for (int32 tx = 0; tx < 2; ++tx)
		{
			const auto tile = reg.create();
			auto& terrain = reg.emplace<TerrainComponent>(tile, MakeRegressionTerrain(false));
			terrain.TileX = tx;
			reg.emplace<HierarchyComponent>(tile).parent = landscapeEntity;
			children.push_back(tile);
		}
		auto single = MakeRegressionTerrain(false);
		TerrainBrushParams params;
		params.Mode = ETerrainBrushMode::Smooth;
		params.Radius = 6.0f;
		params.Strength = 3.0f;
		const vec3 local(1.3f, 4.0f, -0.7f);
		TerrainRegionBuffer region;
		if (!TerrainUtility::GatherLandscapeRegion(reg, landscapeEntity, 0, 0, 32, 32, region) ||
			!TerrainUtility::ApplyBrush(region, local, params, 0.1f) ||
			!TerrainUtility::ApplyBrush(single, local, mat4(1.0f), params, 0.1f))
			return Fail("Landscape region brush did not apply.");
		TerrainUtility::ScatterLandscapeRegion(reg, region);
		if (reg.get<TerrainComponent>(children[0]).HeightData != single.HeightData)
			return Fail("Single-tile landscape region brush differs from the single-terrain brush.");

		// 타일 0의 오른쪽 끝(로컬 x = 16)에 Raise. 공유 경계 정점이 두 타일에서 같은 값이어야 한다.
		params.Mode = ETerrainBrushMode::Raise;
		if (!TerrainUtility::GatherLandscapeRegion(reg, landscapeEntity, 20, 0, 44, 32, region) ||
			!TerrainUtility::ApplyBrush(region, vec3(16.0f, 0.0f, 0.0f), params, 0.1f) ||
			TerrainUtility::ScatterLandscapeRegion(reg, region) != 2u)
			return Fail("Landscape region brush across a tile edge did not write both tiles.");
		const auto& left = reg.get<TerrainComponent>(children[0]);
		const auto& right = reg.get<TerrainComponent>(children[1]);
		for (uint32 z = 0; z <= 32; ++z)
			if (left.HeightData[z * 33 + 32] != right.HeightData[z * 33] && (z >= 11 && z <= 21))
				return Fail("Landscape region brush left a seam between tiles.");

		// R2-4: 타일 경계를 걸친 Noise 브러시가 두 타일에서 같은 경계 높이를 내고, 타일 1이 타일 0의 노이즈를 반복하지 않아야 한다.
		auto& leftNoise = reg.get<TerrainComponent>(children[0]);
		auto& rightNoise = reg.get<TerrainComponent>(children[1]);
		leftNoise = MakeRegressionTerrain(false);
		rightNoise = MakeRegressionTerrain(false);
		rightNoise.TileX = 1;
		leftNoise.HeightData.assign(33 * 33, 0.5f);
		rightNoise.HeightData.assign(33 * 33, 0.5f);
		params.Mode = ETerrainBrushMode::Noise;
		params.NoiseScale = 0.35f;
		params.NoiseSeed = 42u;
		if (!TerrainUtility::GatherLandscapeRegion(reg, landscapeEntity, 20, 0, 44, 32, region) ||
			!TerrainUtility::ApplyBrush(region, vec3(16.0f, 0.0f, 0.0f), params, 0.25f) ||
			TerrainUtility::ScatterLandscapeRegion(reg, region) != 2u)
			return Fail("Landscape Noise brush across a tile edge did not write both tiles.");
		for (uint32 z = 0; z <= 32; ++z)
			if (leftNoise.HeightData[z * 33 + 32] != rightNoise.HeightData[z * 33])
				return Fail("Landscape Noise brush left a seam between tiles.");
		if (std::equal(leftNoise.HeightData.begin(), leftNoise.HeightData.end(), rightNoise.HeightData.begin()))
			return Fail("Landscape Noise brush repeated tile-local noise across tiles.");

		// R4-1: 랜드스케이프 절벽 설정이 타일 전파와 기본 바이옴 규칙(절벽 레이어·경사 범위·이동 차단 경사·비활성화)에 공유된다.
		landscape.ApplyCliffLayer = true;
		landscape.CliffLayerIndex = 4u;
		landscape.CliffStartSlopeDeg = 28.0f;
		landscape.CliffEndSlopeDeg = 46.0f;
		landscape.WalkableMaxSlopeDeg = 52.0f;
		TerrainUtility::SyncLandscapeTiles(reg);
		const auto& syncedTile = reg.get<TerrainComponent>(children[0]);
		if (!syncedTile.ApplyCliffLayer || syncedTile.CliffLayerIndex != 4u ||
			!Near(syncedTile.CliffStartSlopeDeg, 28.0f) || !Near(syncedTile.CliffEndSlopeDeg, 46.0f) ||
			!Near(syncedTile.WalkableMaxSlopeDeg, 52.0f))
			return Fail("SyncLandscapeTiles did not propagate cliff settings to child tiles.");
		// 3단계: 변경 비교 후 복사로 바꿨으므로 규칙 편집과 되돌리기가 모두 전파되어야 한다.
		landscape.FoliageLayers.resize(1);
		landscape.FoliageLayers[0].Density = 0.5f;
		TerrainUtility::SyncLandscapeTiles(reg);
		const bool foliageSynced = syncedTile.FoliageLayers == landscape.FoliageLayers;
		landscape.FoliageLayers.clear();
		TerrainUtility::SyncLandscapeTiles(reg);
		if (!foliageSynced || !syncedTile.FoliageLayers.empty())
			return Fail("SyncLandscapeTiles did not propagate foliage rule edits to child tiles.");
		const auto customRules = TerrainUtility::MakeDefaultBiomeRules(landscape);
		const auto cliffIt = std::find_if(customRules.begin(), customRules.end(),
			[](const TerrainBiomeRule& r) { return r.MarkBlockedAboveSlope; });
		if (cliffIt == customRules.end() || cliffIt->TargetLayer != 4u || !Near(cliffIt->MinSlopeDeg, 28.0f) ||
			!Near(cliffIt->SlopeFalloffDeg, 18.0f) || !Near(cliffIt->BlockedSlopeDeg, 52.0f) || cliffIt->Weight <= 0.0f)
			return Fail("MakeDefaultBiomeRules did not share landscape cliff settings.");
		landscape.ApplyCliffLayer = false;
		const auto disabledRules = TerrainUtility::MakeDefaultBiomeRules(landscape);
		const auto disabledCliffIt = std::find_if(disabledRules.begin(), disabledRules.end(),
			[](const TerrainBiomeRule& r) { return r.MarkBlockedAboveSlope; });
		if (disabledCliffIt == disabledRules.end() || disabledCliffIt->Weight != 0.0f || !Near(disabledCliffIt->BlockedSlopeDeg, 52.0f))
			return Fail("Disabling ApplyCliffLayer did not zero out cliff splat weight.");

		// R5-1: 절차 생성(GenerateProceduralHeightmap)이 TileX/TileZ 기준으로 타일 경계에서 연속이어야 한다.
		auto procLeft = MakeRegressionTerrain(false);
		auto procRight = MakeRegressionTerrain(false);
		procRight.TileX = 1;
		TerrainProceduralParams procParams;
		procParams.Seed = 123u;
		procParams.Frequency = 3.5f;
		if (!TerrainUtility::GenerateProceduralHeightmap(procLeft, procParams) ||
			!TerrainUtility::GenerateProceduralHeightmap(procRight, procParams))
			return Fail("GenerateProceduralHeightmap failed on landscape tiles.");
		for (uint32 z = 0; z <= 32; ++z)
			if (!Near(procLeft.HeightData[z * 33 + 32], procRight.HeightData[z * 33]))
				return Fail("GenerateProceduralHeightmap left a seam across tile boundary.");
		if (procLeft.HeightData == procRight.HeightData)
			return Fail("GenerateProceduralHeightmap repeated tile-local pattern on adjacent tile.");

		// R5-2: 편집 레이어 리베이스(바뀐 샘플만 재계산, 클램프 지점의 Base 유지) 및 침식 → 브러시 → 가중치 변경 유지 검증.
		{
			auto editTerrain = MakeRegressionTerrain(false);
			editTerrain.HeightData.assign(33 * 33, 0.5f);
			editTerrain.HeightData[0] = 0.85f; // 클램프 테스트용 높은 지점
			TerrainUtility::InitializeEditLayers(editTerrain);
			editTerrain.EditLayers[0].HeightDelta[0] = 0.30f; // 0.85 + 0.30 = 1.15 -> 클램프 1.0
			TerrainUtility::RecompositeEditLayers(editTerrain);
			if (!Near(editTerrain.HeightData[0], 1.0f))
				return Fail("Edit layer recomposite did not clamp peak height.");

			// 정점 10만 직접 수정(침식 등)하고 클램프 정점 0은 건드리지 않은 뒤 리베이스한다.
			editTerrain.HeightData[10] = 0.65f;
			if (!TerrainUtility::RebaseEditLayers(editTerrain))
				return Fail("RebaseEditLayers did not update modified sample.");
			if (!Near(editTerrain.BaseHeightData[0], 0.85f))
				return Fail("RebaseEditLayers modified BaseHeightData at clamped sample.");
			if (!Near(editTerrain.BaseHeightData[10], 0.65f))
				return Fail("RebaseEditLayers did not update BaseHeightData at modified sample.");

			// 랜드스케이프 영역 브러시(ScatterLandscapeRegion)가 활성 편집 레이어 델타에 쓰고 Base 침식 결과를 유지하는지 검증한다.
			entt::registry editReg;
			const auto editLandscape = editReg.create();
			auto& editL = editReg.emplace<LandscapeComponent>(editLandscape);
			editL.TileWidth = 32.0f; editL.TileLength = 24.0f; editL.MaxHeight = 20.0f; editL.TileResolution = 32;
			auto& editChildren = editReg.emplace<HierarchyComponent>(editLandscape).children;
			const auto editTileEntity = editReg.create();
			auto& editTile = editReg.emplace<TerrainComponent>(editTileEntity, MakeRegressionTerrain(false));
			editTile.HeightData.assign(33 * 33, 0.4f);
			editTile.HeightData[16 * 33 + 16] = 0.8f; // 봉우리
			TerrainUtility::InitializeEditLayers(editTile);
			editReg.emplace<HierarchyComponent>(editTileEntity).parent = editLandscape;
			editChildren.push_back(editTileEntity);

			TerrainErosionParams erosion{};
			erosion.Iterations = 5;
			TerrainUtility::ApplyThermalErosion(editTile, erosion);
			const std::vector<f32> erodedBase = editTile.BaseHeightData;

			TerrainRegionBuffer editRegion;
			TerrainBrushParams raiseParams;
			raiseParams.Mode = ETerrainBrushMode::Raise;
			raiseParams.Radius = 5.0f;
			raiseParams.Strength = 4.0f;
			if (!TerrainUtility::GatherLandscapeRegion(editReg, editLandscape, 0, 0, 32, 32, editRegion) ||
				!TerrainUtility::ApplyBrush(editRegion, vec3(0.0f, 0.0f, 0.0f), raiseParams, 0.2f) ||
				TerrainUtility::ScatterLandscapeRegion(editReg, editRegion) != 1u)
				return Fail("ScatterLandscapeRegion with active edit layer failed.");
			if (editTile.BaseHeightData != erodedBase)
				return Fail("ScatterLandscapeRegion overwrote eroded BaseHeightData instead of writing active edit layer.");

			editTile.EditLayers[0].Weight = 0.0f;
			TerrainUtility::RecompositeEditLayers(editTile);
			if (editTile.HeightData != erodedBase)
				return Fail("Setting edit layer weight to 0 did not restore eroded BaseHeightData.");
		}
	}
	return 0;
}

int main()
{
	using namespace Engine;

	const std::vector<f32> slope{ 0.0f, 0.5f, 0.5f, 1.0f };
	std::vector<f32> result;
	if (!TerrainUtility::ResampleHeightData(slope, 1, 2, result) || result.size() != 9)
		return Fail("Heightmap enlargement failed.");

	for (uint32 z = 0; z < 3; ++z)
		for (uint32 x = 0; x < 3; ++x)
			if (!Near(result[z * 3 + x], static_cast<float>(x + z) * 0.25f))
				return Fail("Resampling changed a planar slope.");

	const auto enlarged = result;
	if (!TerrainUtility::ResampleHeightData(enlarged, 2, 1, result) || result != slope)
		return Fail("Heightmap reduction lost the corner heights.");

	const std::vector<f32> flat(4, 0.4f);
	if (!TerrainUtility::ResampleHeightData(flat, 1, 4, result) || result.size() != 25 ||
		std::any_of(result.begin(), result.end(), [](f32 value) { return !Near(value, 0.4f); }))
		return Fail("Resampling changed a constant height.");

	auto aliased = slope;
	if (!TerrainUtility::ResampleHeightData(aliased, 1, 2, aliased) || aliased != enlarged)
		return Fail("Aliased source and destination failed.");

	const std::vector<f32> sentinel{ -7.0f };
	result = sentinel;
	const auto rejected = [&](const std::vector<f32>& data, uint32 from, uint32 to)
		{
			return !TerrainUtility::ResampleHeightData(data, from, to, result) && result == sentinel;
		};

	const uint32 invalidResolution = (std::numeric_limits<uint32>::max)();
	if (!rejected({ 0.0f, 0.5f, 1.0f }, 1, 2) ||
		!rejected(slope, 0, 2) || !rejected(slope, 1, 0) ||
		!rejected(slope, invalidResolution, 2) || !rejected(slope, 1, invalidResolution))
		return Fail("Invalid dimensions were accepted or changed the destination.");

	auto invalid = slope;
	invalid[1] = std::numeric_limits<f32>::quiet_NaN();
	if (!rejected(invalid, 1, 2)) return Fail("NaN height was accepted.");
	invalid[1] = std::numeric_limits<f32>::infinity();
	if (!rejected(invalid, 1, 2)) return Fail("Infinite height was accepted.");

	if (const int checkResult = CheckHeightDirtyRegions(); checkResult != 0)
		return checkResult;

	if (const int checkResult = CheckRectangularGridMesh(); checkResult != 0)
		return checkResult;
	if (const int checkResult = CheckRiverSurfaceMesh(); checkResult != 0)
		return checkResult;

	if (const int checkResult = CheckTerrainDataFile(); checkResult != 0)
		return checkResult;

	if (const int checkResult = CheckUnsavedTerrainPreservation(); checkResult != 0)
		return checkResult;

	if (const int checkResult = CheckHeightmapImportExport(); checkResult != 0)
		return checkResult;

	if (const int checkResult = CheckLayersAndAttributes(); checkResult != 0)
		return checkResult;

	if (const int checkResult = CheckTerrainLayerAsset(); checkResult != 0)
		return checkResult;

	if (const int checkResult = CheckChunkLodAndCulling(); checkResult != 0)
		return checkResult;

	if (const int checkResult = CheckAuthoringAndErosion(); checkResult != 0)
		return checkResult;

	if (const int checkResult = CheckSplineDeformAndPaint(); checkResult != 0)
		return checkResult;

	if (const int checkResult = CheckMultiTileSeamsAndProxy(); checkResult != 0)
		return checkResult;

	if (const int checkResult = CheckFoliageModelBounds(); checkResult != 0)
		return checkResult;
	if (const int checkResult = CheckFoliagePartInstances(); checkResult != 0)
		return checkResult;
	if (const int checkResult = CheckFoliageMotionIds(); checkResult != 0)
		return checkResult;
	if (const int checkResult = CheckFoliageLodSelection(); checkResult != 0)
		return checkResult;
	if (const int checkResult = CheckFoliageBillboardTransition(); checkResult != 0)
		return checkResult;
	if (const int checkResult = CheckFoliageCardPresets(); checkResult != 0)
		return checkResult;
	if (const int checkResult = CheckProceduralFoliageAndResnap(); checkResult != 0)
		return checkResult;

	if (const int checkResult = CheckProceduralRecipeAndBiomes(); checkResult != 0)
		return checkResult;

	if (const int checkResult = CheckAdvancedBrushesAndEditLayers(); checkResult != 0)
		return checkResult;

	if (const int checkResult = CheckLandscapeConversion(); checkResult != 0)
		return checkResult;

	if (const int checkResult = CheckLandscapeRegionBuffer(); checkResult != 0)
		return checkResult;

	if (const int checkResult = CheckBrushRegression(); checkResult != 0)
		return checkResult;

	std::cout << "Terrain data checks passed.\n";
	return 0;
}
