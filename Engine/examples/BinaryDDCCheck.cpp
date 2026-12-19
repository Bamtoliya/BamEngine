#include "BinaryDDC.h"
#include "JobSystem.h"
#include "PSOPrewarmManager.h"
#include "PakArchive.h"
#include "PlatformPath.h"
#include "ReflectionRegistry.h"
#include "ResourceManager.h"
#include "ResourceStreamer.h"
#include "Scene.h"
#include "SceneManager.h"
#include "Vertex.h"

#include <archive/BeveArchive.h>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using namespace Engine;

namespace
{
    int g_Failures = 0;

    bool Check(bool condition, const char* message, int line)
    {
        if (!condition)
        {
            std::cerr << "[FAIL] Line " << line << ": " << message << std::endl;
            ++g_Failures;
            return false;
        }
        std::cout << "[PASS] " << message << std::endl;
        return true;
    }

#define EXPECT(cond, msg) Check((cond), (msg), __LINE__)

    void SpinForMilliseconds(double ms)
    {
        using Clock = std::chrono::steady_clock;
        const auto start = Clock::now();
        while (std::chrono::duration<double, std::milli>(Clock::now() - start).count() < ms)
        {
            std::this_thread::yield();
        }
    }

    bool TestBinaryDDC(const fs::path& tempRoot)
    {
        std::cout << "\n=== [Test 1] BinaryDDC: Put/Hit/Miss, Invalidation, Corruption, LRU, LZ4 ===" << std::endl;

        BinaryDDC ddc(tempRoot / "ddc");
        ddc.ResetStats();

        // 1. Cold miss
        const std::string sourceV1 = "mesh_source_payload_version_1";
        const DDCKey keyV1{
            "Project://Meshes/Hero.bammesh",
            "Mesh",
            BinaryDDC::ComputeContentHash64(sourceV1),
            1u
        };

        std::vector<uint8_t> outBytes;
        EXPECT(!ddc.TryGet(keyV1, outBytes), "Cold lookup returns miss");
        EXPECT(ddc.GetStats().MissCount == 1, "MissCount incremented to 1");

        // 2. LZ4 round-trip on repetitive compressible payload (16 KB)
        std::vector<uint8_t> compressible(16384u);
        for (size_t i = 0; i < compressible.size(); ++i)
        {
            compressible[i] = static_cast<uint8_t>((i / 16u) & 0xFFu);
        }

        EXPECT(ddc.Put(keyV1, compressible, true), "Put compressible payload with LZ4 succeeds");
        const auto statsAfterPut = ddc.GetStats();
        EXPECT(statsAfterPut.PutCount == 1, "PutCount incremented to 1");
        EXPECT(statsAfterPut.CompressedPutCount == 1, "LZ4 compression engaged for compressible payload");

        const fs::path entryPath = ddc.GetEntryFilePath(keyV1);
        std::error_code ec;
        const uint64 onDiskSize = fs::file_size(entryPath, ec);
        EXPECT(!ec && onDiskSize > BDDC_HEADER_SIZE && onDiskSize < compressible.size(),
            "LZ4 on-disk file is smaller than uncompressed payload");

        EXPECT(ddc.TryGet(keyV1, outBytes), "Warm lookup returns hit");
        EXPECT(outBytes == compressible, "LZ4 decompressed bytes match original payload exactly");
        EXPECT(ddc.GetStats().HitCount == 1, "HitCount incremented to 1");

        // 3. Content-hash & format-version invalidation on source change
        const std::string sourceV2 = "mesh_source_payload_version_2_modified";
        const DDCKey keyV2{
            keyV1.AssetUri,
            keyV1.AssetType,
            BinaryDDC::ComputeContentHash64(sourceV2),
            1u
        };
        EXPECT(keyV2.ContentHash != keyV1.ContentHash, "Modified source produces distinct 64-bit content hash");
        EXPECT(!ddc.TryGet(keyV2, outBytes), "Modified content hash misses cache automatically");

        DDCKey keyNewFormat = keyV1;
        keyNewFormat.FormatVersion = 2u;
        EXPECT(!ddc.TryGet(keyNewFormat, outBytes), "FormatVersion bump misses cache automatically");

        // 4. Corruption checksum rejection (payload flip + header flip)
        {
            std::fstream corruptFile(entryPath, std::ios::binary | std::ios::in | std::ios::out);
            EXPECT(corruptFile.is_open(), "Opened DDC entry for payload corruption test");
            corruptFile.seekg(static_cast<std::streamoff>(BDDC_HEADER_SIZE), std::ios::beg);
            char byteVal = 0;
            corruptFile.read(&byteVal, 1);
            byteVal ^= static_cast<char>(0x5A);
            corruptFile.seekp(static_cast<std::streamoff>(BDDC_HEADER_SIZE), std::ios::beg);
            corruptFile.write(&byteVal, 1);
            corruptFile.flush();
        }
        const uint64 corruptBefore = ddc.GetStats().CorruptionCount;
        EXPECT(!ddc.TryGet(keyV1, outBytes), "Payload byte corruption rejected by CRC32");
        EXPECT(outBytes.empty(), "Corrupted lookup clears output buffer");
        EXPECT(ddc.GetStats().CorruptionCount == corruptBefore + 1, "CorruptionCount incremented on payload corruption");

        // Re-put cleanly, then corrupt header byte
        EXPECT(ddc.Put(keyV1, compressible, true), "Re-put after payload corruption succeeds");
        {
            std::fstream corruptHeader(entryPath, std::ios::binary | std::ios::in | std::ios::out);
            EXPECT(corruptHeader.is_open(), "Opened DDC entry for header corruption test");
            corruptHeader.seekg(8, std::ios::beg);
            char byteVal = 0;
            corruptHeader.read(&byteVal, 1);
            byteVal ^= static_cast<char>(0xFF);
            corruptHeader.seekp(8, std::ios::beg);
            corruptHeader.write(&byteVal, 1);
            corruptHeader.flush();
        }
        EXPECT(!ddc.TryGet(keyV1, outBytes), "Header byte corruption rejected by HeaderCrc32");
        EXPECT(ddc.GetStats().CorruptionCount == corruptBefore + 2, "CorruptionCount incremented on header corruption");

        // 5. Explicit Invalidate
        EXPECT(ddc.Invalidate(keyV1), "Invalidate removes existing cache file");
        EXPECT(!ddc.Contains(keyV1), "Contains is false after Invalidate");

        // 6. LRU / budget eviction
        ddc.Clear();
        std::vector<uint8_t> rawPayload(4096u);
        for (size_t i = 0; i < rawPayload.size(); ++i)
            rawPayload[i] = static_cast<uint8_t>((i * 73u + 19u) & 0xFFu);

        DDCKey lruKeys[4];
        for (int i = 0; i < 4; ++i)
        {
            lruKeys[i] = {
                "Project://Assets/Item_" + std::to_string(i) + ".bin",
                "RawBlob",
                BinaryDDC::ComputeContentHash64("item_blob_" + std::to_string(i)),
                1u
            };
            EXPECT(ddc.Put(lruKeys[i], rawPayload, false), "Put uncompressed LRU test entry");
        }

        // Touch lruKeys[0] so LRU order (oldest -> newest) becomes: 1, 2, 3, 0
        EXPECT(ddc.TryGet(lruKeys[0], outBytes), "Touch entry 0 to refresh LRU rank");

        // Each entry is 4096 + 48 = 4144 bytes; budget 9000 fits at most 2 entries (8288 bytes)
        const size_t evicted = ddc.EvictIfExceedsBudget(9000u);
        EXPECT(evicted == 2u, "EvictIfExceedsBudget evicted exactly 2 LRU entries");
        EXPECT(ddc.GetTotalDiskBytes() <= 9000u, "Total disk bytes <= budget after eviction");
        EXPECT(!ddc.Contains(lruKeys[1]) && !ddc.Contains(lruKeys[2]), "Oldest entries (1, 2) were evicted");
        EXPECT(ddc.Contains(lruKeys[3]) && ddc.Contains(lruKeys[0]), "Recently used entries (3, 0) were retained");

        // 7. JSON -> BEVE DDC fast-load helper
        const std::string sampleSceneJson =
            R"({"Scene":{"Version":1,"Name":"DDCFastScene","Active":true,"Entities":[]}})";
        const std::span<const uint8_t> jsonSpan(
            reinterpret_cast<const uint8_t*>(sampleSceneJson.data()), sampleSceneJson.size());

        archive::BeveArchive coldArchive;
        bool wasHit = true;
        auto loadRes = ddc.LoadJsonBytesAsBeveCached(
            "Project://Scenes/DDCFastScene.bamscene.json", "SceneArchive", jsonSpan, coldArchive, 1u, &wasHit);
        EXPECT(static_cast<bool>(loadRes), "Cold JSON->BEVE DDC load succeeded");
        EXPECT(!wasHit, "First JSON->BEVE load was a DDC miss");

        archive::BeveArchive warmArchive;
        wasHit = false;
        loadRes = ddc.LoadJsonBytesAsBeveCached(
            "Project://Scenes/DDCFastScene.bamscene.json", "SceneArchive", jsonSpan, warmArchive, 1u, &wasHit);
        EXPECT(static_cast<bool>(loadRes), "Warm BEVE DDC load succeeded");
        EXPECT(wasHit, "Second JSON->BEVE load was a DDC hit (skipped JSON parsing)");

        std::string restoredName;
        bool unused = false;
        const auto readNameRes = warmArchive.ReadObject("Scene", unused, [&](archive::IArchive& obj, bool&)
        {
            return obj.Read("Name", restoredName);
        });
        EXPECT(static_cast<bool>(readNameRes) && restoredName == "DDCFastScene",
            "Warm BEVE archive preserved exact Scene.Name value");

        return g_Failures == 0;
    }

    bool TestPSOPrewarmManager(const fs::path& tempRoot)
    {
        std::cout << "\n=== [Test 2] PSOPrewarmManager: Manifest Save/Load + Cooked Pak + Async JobSystem Prewarm ===" << std::endl;

        PSOPrewarmManager recorder;
        constexpr int kPsoCount = 6;
        std::vector<uint64> recordedKeys;
        recordedKeys.reserve(kPsoCount);

        for (int i = 0; i < kPsoCount; ++i)
        {
            RHIPipelineDesc desc{};
            desc.pipelineType = (i == kPsoCount - 1) ? EPipelineType::Compute : EPipelineType::Graphics;
            desc.blendState = (i % 3 == 0) ? BlendState(EBlendMode::Opaque)
                            : (i % 3 == 1) ? BlendState(EBlendMode::AlphaBlend)
                                           : BlendState(EBlendMode::Additive);
            desc.cullMode = (i % 2 == 0) ? ECullMode::Back : ECullMode::None;
            desc.fillMode = EFillMode::Solid;
            desc.colorAttachmentCount = (i == kPsoCount - 1) ? 0u : static_cast<uint32>(1 + (i % 2));
            desc.colorAttachmentFormats[0] = (i % 2 == 0) ? ETextureFormat::R8G8B8A8_UNORM : ETextureFormat::R16G16B16A16_FLOAT;
            desc.colorAttachmentFormats[1] = ETextureFormat::R16G16B16A16_FLOAT;
            desc.depthStencilAttachmentFormat = ETextureFormat::D32_FLOAT;
            desc.depthStencilState.depthTestEnable = (i % 2 == 0);
            desc.depthStencilState.depthWriteEnable = (i % 3 == 0);
            desc.depthStencilState.depthCompareOp = (i % 2 == 0) ? ECompareOp::Less : ECompareOp::LessOrEqual;

            InputLayoutDesc layout{};
            layout.stride = static_cast<uint32>(12 + i * 4);
            layout.inputRate = EVertexInputRate::PerVertex;
            layout.elements.push_back({ "POSITION", 0u, 0u, EVertexElementFormat::Float3, 0u });
            if (i % 2 == 1)
                layout.elements.push_back({ "TEXCOORD", 0u, 1u, EVertexElementFormat::Float2, 12u });
            desc.inputLayouts.push_back(std::move(layout));

            const uint64 key = recorder.RecordPipeline(desc, "TestPSO_" + std::to_string(i));
            EXPECT(key != 0, "Recorded PSO produced non-zero deterministic PipelineKey");
            recordedKeys.push_back(key);
        }

        EXPECT(recorder.GetRecordedCount() == kPsoCount, "Recorder holds all 6 distinct PSO entries");

        // 1. Save & Load round-trip on disk
        const fs::path manifestPath = tempRoot / "cache" / "pso_manifest.bin";
        EXPECT(recorder.SaveManifest(manifestPath) == EResult::Success, "SaveManifest wrote binary manifest to disk");

        PSOPrewarmManager diskLoader;
        EXPECT(diskLoader.LoadManifest(manifestPath) == EResult::Success, "LoadManifest read binary manifest from disk");
        EXPECT(diskLoader.GetRecordedCount() == kPsoCount, "Loaded manifest entry count matches");
        EXPECT(diskLoader.GetEntries() == recorder.GetEntries(),
            "Deserialized PSO manifest entries match original entries bit-for-bit");

        // 2. Cooked .bampak manifest load round-trip
        std::vector<uint8_t> manifestBytes;
        EXPECT(recorder.SerializeManifest(manifestBytes) == EResult::Success, "SerializeManifest succeeded");
        const fs::path cookedPakPath = tempRoot / "CookedPSO.bampak";
        {
            PakWriter writer;
            EXPECT(writer.AddEntry("Project://Cache/pso_manifest.bin", manifestBytes, EPakPayloadFormat::Raw) == EResult::Success,
                "Added PSO manifest entry into cooked .bampak");
            EXPECT(writer.WriteToFile(cookedPakPath) == EResult::Success, "Wrote cooked .bampak file");
        }
        auto& pakMounts = PakMountManager::Get();
        pakMounts.UnmountAll();
        EXPECT(pakMounts.MountPak(cookedPakPath) == EResult::Success, "Mounted cooked .bampak");
        {
            PSOPrewarmManager pakLoader;
            EXPECT(pakLoader.LoadManifest("Project://Cache/pso_manifest.bin") == EResult::Success,
                "Loaded PSO manifest directly from cooked .bampak");
            EXPECT(pakLoader.GetEntries() == recorder.GetEntries(),
                "Cooked .bampak PSO manifest entries match original");
        }
        pakMounts.UnmountAll();

        // 3. Corruption rejection on manifest bytes
        {
            std::vector<uint8_t> corrupted = manifestBytes;
            corrupted.back() ^= 0xAAu;
            PSOPrewarmManager corruptLoader;
            EXPECT(corruptLoader.DeserializeManifest(corrupted) != EResult::Success,
                "Corrupted PSO manifest rejected by CRC32");
        }

        // 4. Async prewarm via JobSystem
        std::atomic<uint32> compiledCallbackCount{ 0 };
        const EResult prewarmRes = diskLoader.PrewarmManifest(
            nullptr,
            nullptr,
            true,
            nullptr,
            [&compiledCallbackCount](const PSOManifestEntry& entry) -> bool
            {
                SpinForMilliseconds(0.5);
                if (entry.PipelineKey == 0)
                    return false;
                compiledCallbackCount.fetch_add(1u, std::memory_order_acq_rel);
                return true;
            });
        EXPECT(prewarmRes == EResult::Success, "Async PrewarmManifest dispatched via JobSystem");

        diskLoader.WaitForPrewarm();
        EXPECT(diskLoader.IsComplete(), "PSOPrewarmManager reports IsComplete() == true after prewarm");
        EXPECT(!diskLoader.IsPrewarming(), "PSOPrewarmManager reports IsPrewarming() == false after prewarm");
        EXPECT(diskLoader.GetTotalCount() == kPsoCount, "TotalCount matches manifest count (6)");
        EXPECT(diskLoader.GetCompiledCount() == kPsoCount, "CompiledCount matches manifest count (6)");
        EXPECT(diskLoader.GetFailedCount() == 0u, "FailedCount is 0");
        EXPECT(std::fabs(diskLoader.GetProgress() - 1.0f) < 1e-4f, "GetProgress() == 1.0f");
        EXPECT(compiledCallbackCount.load(std::memory_order_acquire) == kPsoCount,
            "All 6 PSO entries executed through JobSystem worker callbacks");

        return g_Failures == 0;
    }

    bool TestTimeSlicedStreaming(const fs::path& tempRoot)
    {
        std::cout << "\n=== [Test 3] Time-Sliced Async Streaming Queue (Budget & Bounded Completion) ===" << std::endl;

        ResourceStreamer* streamer = ResourceStreamer::Create();
        EXPECT(streamer != nullptr, "ResourceStreamer::Create() succeeded");
        if (!streamer)
            return false;

        streamer->SetFrameUploadBudgetMs(2.0f);
        EXPECT(std::fabs(streamer->GetFrameUploadBudgetMs() - 2.0f) < 1e-4f,
            "SetFrameUploadBudgetMs(2.0f) applied");

        constexpr size_t kTaskCount = 12;
        std::vector<int> executionOrder;
        executionOrder.reserve(kTaskCount);

        for (size_t i = 0; i < kTaskCount; ++i)
        {
            ResourceStreamer::StreamingCommitTask task;
            task.DebugName = "SceneChunkUpload_" + std::to_string(i);
            // Give the last enqueued task highest priority to verify priority ordering.
            task.Priority = (i == kTaskCount - 1) ? 10.0f : 1.0f;
            task.EstimatedBytes = 64u * 1024u;
            task.Execute = [&executionOrder, id = static_cast<int>(i)]()
            {
                SpinForMilliseconds(0.8);
                executionOrder.push_back(id);
            };
            streamer->EnqueueCommitTask(std::move(task));
        }

        EXPECT(streamer->RemainingCount() == kTaskCount, "Commit queue holds 12 pending tasks");

        // Tick 1: with 2.0ms budget and 0.8ms/task, should stop early and leave remaining tasks.
        const size_t firstTickDone = streamer->StepCommitQueue();
        EXPECT(firstTickDone >= 1 && firstTickDone < kTaskCount,
            "First time-sliced tick respected frame budget and deferred remaining work");
        EXPECT(streamer->RemainingCount() == kTaskCount - firstTickDone,
            "RemainingCount decreased by exact tasks completed on tick 1");
        EXPECT(!executionOrder.empty() && executionOrder.front() == static_cast<int>(kTaskCount - 1),
            "Highest-priority streaming commit executed first");

        // Drain across bounded frames
        constexpr int kMaxFrames = 24;
        int ticks = 1;
        while (streamer->RemainingCount() > 0 && ticks < kMaxFrames)
        {
            const size_t done = streamer->StepCommitQueue();
            EXPECT(done >= 1, "Each time-sliced tick makes forward progress");
            ++ticks;
        }

        EXPECT(streamer->RemainingCount() == 0, "RemainingCount() == 0 after bounded frames");
        EXPECT(ticks >= 2 && ticks <= kMaxFrames, "Completed across multiple time-sliced frames within bound");
        EXPECT(executionOrder.size() == kTaskCount, "All 12 streaming commit tasks executed exactly once");

        ResourceStreamer::Destroy();

        // End-to-end time-sliced async additive scene streaming + BinaryDDC fast-load check
        if (!ReflectionRegistry::IsCreated()) ReflectionRegistry::Create();
        if (!ResourceManager::IsCreated()) ResourceManager::Create();
        if (!SceneManager::IsCreated()) SceneManager::Create();

        BinaryDDC::Get().SetRootDirectory(tempRoot / "global_ddc");
        BinaryDDC::Get().ResetStats();

        const fs::path subSceneAPath = tempRoot / "SubChunkA.bamscene.json";
        const fs::path subSceneBPath = tempRoot / "SubChunkB.bamscene.json";
        {
            std::ofstream outA(subSceneAPath, std::ios::binary);
            outA << R"({"Scene":{"Version":1,"Name":"SubChunkA","Active":true,"Entities":[]}})";
            std::ofstream outB(subSceneBPath, std::ios::binary);
            outB << R"({"Scene":{"Version":1,"Name":"SubChunkB","Active":true,"Entities":[]}})";
        }

        auto& sceneMgr = SceneManager::Get();
        sceneMgr.SetFrameUploadBudgetMs(4.0f);
        EXPECT(std::fabs(sceneMgr.GetFrameUploadBudgetMs() - 4.0f) < 1e-4f,
            "SceneManager::SetFrameUploadBudgetMs(4.0f) applied");

        EXPECT(sceneMgr.BeginLoadSceneAdditive(subSceneAPath, "SubA") == EResult::Success,
            "BeginLoadSceneAdditive(SubA) dispatched");
        EXPECT(sceneMgr.BeginLoadSceneAdditive(subSceneBPath, "SubB") == EResult::Success,
            "BeginLoadSceneAdditive(SubB) dispatched");

        for (int frame = 0; frame < 200 && sceneMgr.GetPendingAdditiveStreamCount() > 0; ++frame)
        {
            static_cast<void>(sceneMgr.StepAdditiveSceneStreaming());
            if (sceneMgr.GetPendingAdditiveStreamCount() > 0)
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }

        EXPECT(sceneMgr.GetPendingAdditiveStreamCount() == 0, "All async additive scenes completed");
        EXPECT(sceneMgr.GetAdditiveScene("SubA") != nullptr && sceneMgr.GetAdditiveScene("SubB") != nullptr,
            "SubA and SubB activated as additive scenes");

        // Unload and reload SubA to confirm warm BinaryDDC hit on scene reload
        EXPECT(sceneMgr.UnloadAdditiveScene("SubA") == EResult::Success, "Unloaded SubA");
        const uint64 hitsBeforeReload = BinaryDDC::Get().GetStats().HitCount;
        EXPECT(sceneMgr.LoadSceneAdditive(subSceneAPath, "SubA") == EResult::Success,
            "Warm reload of SubA succeeded via BinaryDDC");
        EXPECT(BinaryDDC::Get().GetStats().HitCount > hitsBeforeReload,
            "Warm reload of JSON scene hit BinaryDDC (skipped JSON re-parsing)");

        sceneMgr.UnloadAllAdditiveScenes();
        BinaryDDC::Get().SetRootDirectory({});
        SceneManager::Destroy();
        ResourceManager::Destroy();
        ReflectionRegistry::Destroy();

        return g_Failures == 0;
    }
}

int main()
{
    const fs::path tempRoot = fs::temp_directory_path() / "BamEngine_BinaryDDCCheck";
    std::error_code ec;
    fs::remove_all(tempRoot, ec);
    fs::create_directories(tempRoot, ec);
    PlatformPath::SetProjectRoot(tempRoot);

    std::cout << "========================================" << std::endl;
    std::cout << "Starting BinaryDDCCheck" << std::endl;
    std::cout << "========================================" << std::endl;

    const bool ok1 = TestBinaryDDC(tempRoot);
    const bool ok2 = TestPSOPrewarmManager(tempRoot);
    const bool ok3 = TestTimeSlicedStreaming(tempRoot);

    JobSystem::Get().WaitAll();
    JobSystem::Get().Shutdown();
    fs::remove_all(tempRoot, ec);

    if (!ok1 || !ok2 || !ok3 || g_Failures > 0)
    {
        std::cerr << "\nBinaryDDCCheck FAILED with " << g_Failures << " failure(s)." << std::endl;
        return 1;
    }

    std::cout << "\n========================================" << std::endl;
    std::cout << "All BinaryDDCCheck tests passed!" << std::endl;
    std::cout << "========================================" << std::endl;
    return 0;
}
