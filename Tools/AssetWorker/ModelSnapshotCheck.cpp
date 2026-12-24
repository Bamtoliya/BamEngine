#include "ModelConverter.h"

#include <filesystem>
#include <iostream>
#include <string>

int wmain(int argc, wchar_t* argv[])
{
    if (argc != 2 && argc != 3)
    {
        std::cerr << "Usage: AssetWorkerSnapshotCheck <snapshot-path>\n";
        return 2;
    }

    const std::wstring mode = argc == 3 ? argv[2] : L"";
    if (mode == L"--convert-rigid-animation" || mode == L"--convert-mixed-animation")
    {
        Tools::ModelConversion::Options options;
        options.GenerateLODs = false;
        const auto converted = Tools::ModelConversion::ConvertStaticModel(std::filesystem::path(argv[1]), options);
        if (!converted)
        {
            std::cerr << "Animated model conversion failed: " << converted.Message << '\n';
            return 1;
        }
        const auto& model = *converted.Model;
        bool hasRigid = false, hasSkin = false, hasNodeTrack = false;
        for (const auto& mesh : model.Meshes)
        {
            hasSkin |= mesh.HasSkinning;
            hasRigid |= !mesh.HasSkinning;
        }
        for (const auto& clip : model.Animations)
            for (const auto& track : clip.Tracks)
                hasNodeTrack |= !track.BoneName.empty() &&
                    (!track.PositionKeys.empty() || !track.RotationKeys.empty() || !track.ScaleKeys.empty());
        const bool expectSkin = mode == L"--convert-mixed-animation";
        if (!hasRigid || hasSkin != expectSkin || model.Bones.empty() == expectSkin || !hasNodeTrack)
        {
            std::cerr << "Rigid/skin classification failed: bones=" << model.Bones.size()
                      << " rigid=" << hasRigid << " skinned=" << hasSkin
                      << " animationTrack=" << hasNodeTrack << '\n';
            return 1;
        }
        return 0;
    }

    const auto result = Tools::ModelConversion::ReadModelSnapshot(std::filesystem::path(argv[1]));
    if (!result)
    {
        std::cerr << "Model snapshot could not be consumed: " << result.Message << '\n';
        return 1;
    }

    if (argc == 3)
    {
        const std::wstring mode = argv[2];
        bool different = false;
        bool sawVertex = false;
        bool expectedFirstUv = false;
        bool nonzeroUv = false;
        for (const auto& mesh : result.Model->Meshes)
        {
            for (const auto& vertex : mesh.Vertices)
            {
                sawVertex = true;
                different |= vertex.TexCoord != vertex.TexCoord1;
                nonzeroUv |= vertex.TexCoord[0] != 0.0f || vertex.TexCoord[1] != 0.0f;
                if (vertex.Position[0] == 0.0f && vertex.Position[1] == 0.0f)
                    expectedFirstUv |= vertex.TexCoord[0] == 0.0f && vertex.TexCoord1[0] == 0.25f;
            }
        }
        if (!sawVertex || (mode == L"--expect-fallback" && (different || !nonzeroUv)) ||
            (mode == L"--expect-distinct" && (!different || !expectedFirstUv)) ||
            (mode != L"--expect-fallback" && mode != L"--expect-distinct"))
        {
            std::cerr << "Unexpected UV1 snapshot data.\n";
            return 1;
        }
        // 시험 glTF는 머티리얼 하나를 쓴다. Assimp가 덧붙이는 미사용 기본 머티리얼은 빠져야 한다.
        if (mode == L"--expect-distinct" && (result.Model->MaterialCount != 1u || result.Model->Materials.size() != 1u))
        {
            std::cerr << "Unused trailing materials must not be exported.\n";
            return 1;
        }
    }

    return 0;
}
