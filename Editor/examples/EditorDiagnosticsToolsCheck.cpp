#include "SizeMapLayout.h"
#include "TimelineProfilerModel.h"
#include "GraphEditorCommon.h"

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

namespace
{
	int g_Failed = 0;

	void Expect(bool cond, const char* expr, int line)
	{
		if (!cond)
		{
			std::cerr << "[FAIL] Line " << line << ": " << expr << "\n";
			++g_Failed;
		}
	}

	bool Near(float a, float b, float eps = 1e-3f)
	{
		return std::abs(a - b) <= eps;
	}
}

#define CHECK(expr) Expect((expr), #expr, __LINE__)

static void TestSizeMap()
{
	using namespace Editor::SizeMap;

	// DAG + cycle: A -> B -> C -> A (must not infinite loop or double-count)
	std::vector<NodeEntry> nodes = {
		{ 1, "Scene/Main.bamscene.json", InferCategoryFromKey("Scene/Main.bamscene.json"), 100, 0, true, { 2 } },
		{ 2, "Mat/Hero.bammat.json", InferCategoryFromKey("Mat/Hero.bammat.json"), 200, 0, true, { 3, 4 } },
		{ 3, "Tex/Albedo.png", InferCategoryFromKey("Tex/Albedo.png"), 500, 0, true, { 1 } },
		{ 4, "Mesh/Hero.bammodel.json", InferCategoryFromKey("Mesh/Hero.bammodel.json"), 300, 0, true, {} },
	};
	ComputeTransitiveSizes(nodes);
	CHECK(nodes[0].category == "Scene");
	CHECK(nodes[1].category == "Material");
	CHECK(nodes[2].category == "Texture");
	CHECK(nodes[3].category == "Mesh");
	CHECK(nodes[0].transitiveBytes == 1100);
	CHECK(nodes[1].transitiveBytes == 1100);
	CHECK(nodes[2].transitiveBytes == 1100);
	CHECK(nodes[3].transitiveBytes == 300);

	const auto rects = ComputeSquarifiedTreemap(nodes, 10.0f, 20.0f, 400.0f, 200.0f, false);
	CHECK(rects.size() == 4);
	float areaSum = 0.0f;
	float shareSum = 0.0f;
	for (const auto& r : rects)
	{
		CHECK(r.w > 0.0f && r.h > 0.0f);
		CHECK(r.x >= 9.99f && r.y >= 19.99f);
		CHECK(r.x + r.w <= 410.01f && r.y + r.h <= 220.01f);
		areaSum += r.w * r.h;
		shareSum += r.share;
	}
	CHECK(Near(areaSum, 400.0f * 200.0f, 2.0f));
	CHECK(Near(shareSum, 1.0f, 1e-3f));
	// Largest selfBytes node (Tex/Albedo = 500) must appear first.
	CHECK(rects[0].id == 3);
}

static void TestTimelineProfiler()
{
	using namespace Editor::Profiler;

	ProfilerRingBuffer ring(4);
	ring.SetSpikeThresholdMs(20.0f);
	CHECK(ring.Capacity() == 4);
	CHECK(ring.Size() == 0);

	for (uint64_t i = 1; i <= 6; ++i)
	{
		FrameSample s{};
		s.frameIndex = i;
		s.deltaMs = (i == 4) ? 35.0f : 10.0f;
		s.totalCpuMs = 6.0f;
		s.totalGpuMs = 8.0f;
		ring.PushFrame(s);
	}
	CHECK(ring.Size() == 4);
	CHECK(ring.TotalPushed() == 6);
	CHECK(ring.GetOrderedFrame(0)->frameIndex == 3);
	CHECK(ring.GetOrderedFrame(3)->frameIndex == 6);
	CHECK(ring.GetLatestFrame()->frameIndex == 6);
	CHECK(ring.GetSpikes().size() == 1);
	CHECK(ring.GetSpikes()[0].frameIndex == 4);

	const FrameStats stats = ring.ComputeStats();
	CHECK(stats.sampleCount == 4);
	CHECK(stats.spikeCount == 1);
	CHECK(Near(stats.maxMs, 35.0f));

	TimelineViewState view{};
	const float pivotMs = 5.0f;
	const float screenBefore = (pivotMs - view.offsetMs) * view.pixelsPerMs;
	view.ZoomAt(2.0f, pivotMs);
	const float screenAfter = (pivotMs - view.offsetMs) * view.pixelsPerMs;
	CHECK(Near(screenBefore, screenAfter, 1e-2f));
	view.PanByPixels(-50.0f);
	CHECK(view.offsetMs >= 0.0f);
	view.Reset();
	CHECK(Near(view.offsetMs, 0.0f));
}

static void TestGraphCommon()
{
	using namespace Editor::GraphCommon;

	CanvasViewportState state{};
	const glm::vec2 origin(100.0f, 50.0f);
	const glm::vec2 canvasPt(120.0f, 80.0f);
	const glm::vec2 screenPt = CanvasToScreen(state, canvasPt, origin);
	CHECK(Near(screenPt.x, 220.0f) && Near(screenPt.y, 130.0f));
	const glm::vec2 roundTrip = ScreenToCanvas(state, screenPt, origin);
	CHECK(Near(roundTrip.x, canvasPt.x) && Near(roundTrip.y, canvasPt.y));

	const glm::vec2 pivot(200.0f, 150.0f);
	const glm::vec2 worldUnderPivotBefore = ScreenToCanvas(state, origin + pivot, origin);
	ZoomCanvasAt(state, 1.5f, pivot);
	const glm::vec2 worldUnderPivotAfter = ScreenToCanvas(state, origin + pivot, origin);
	CHECK(Near(worldUnderPivotBefore.x, worldUnderPivotAfter.x, 1e-2f));
	CHECK(Near(worldUnderPivotBefore.y, worldUnderPivotAfter.y, 1e-2f));

	PanCanvas(state, glm::vec2(25.0f, -10.0f));
	const auto grid = ComputeGridLines(state, 32.0f, 4);
	CHECK(grid.minorStepPx >= 12.0f && grid.majorStepPx > grid.minorStepPx);

	MarqueeSelectionState marquee{};
	BeginMarquee(marquee, glm::vec2(100.0f, 100.0f));
	UpdateMarquee(marquee, glm::vec2(20.0f, 30.0f));
	const auto norm = GetNormalizedMarqueeRect(marquee);
	CHECK(Near(norm.min.x, 20.0f) && Near(norm.min.y, 30.0f));
	CHECK(Near(norm.max.x, 100.0f) && Near(norm.max.y, 100.0f));

	const std::vector<GraphNodeRect> rects = {
		{ { 0.0f, 0.0f }, { 50.0f, 50.0f } },
		{ { 200.0f, 200.0f }, { 40.0f, 40.0f } },
		{ { 80.0f, 80.0f }, { 60.0f, 40.0f } },
	};
	const auto hits = CollectMarqueeNodeIndices(marquee, rects);
	CHECK(hits.size() == 2);
	CHECK(hits[0] == 0 && hits[1] == 2);
	(void)EndMarquee(marquee);
	CHECK(!marquee.active);

	const auto inputCol = GetStandardPinColorRGBA(EStandardPinKind::Input);
	const auto outputCol = GetStandardPinColorRGBA(EStandardPinKind::Output);
	CHECK(inputCol.a == 255 && outputCol.a == 255);
	CHECK(inputCol.b > outputCol.b);
}

int main(int argc, char** argv)
{
	const std::string suite = (argc > 1) ? argv[1] : "all";
	if (suite == "all" || suite == "size_map") TestSizeMap();
	if (suite == "all" || suite == "timeline_profiler") TestTimelineProfiler();
	if (suite == "all" || suite == "graph_common") TestGraphCommon();

	if (g_Failed == 0)
	{
		std::cout << "[PASS] EditorDiagnosticsToolsCheck (" << suite << ")\n";
		return 0;
	}
	std::cerr << "[FAIL] EditorDiagnosticsToolsCheck (" << suite << ") failures=" << g_Failed << "\n";
	return 1;
}
