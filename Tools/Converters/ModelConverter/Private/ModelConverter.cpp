#include "ModelConverter.h"

#include <meshoptimizer.h>

#include <assimp/GltfMaterial.h>
#include <assimp/Importer.hpp>
#include <assimp/ProgressHandler.hpp>
#include <assimp/postprocess.h>
#include <assimp/scene.h>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <fstream>
#include <limits>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include "../../Common/DdcCommon.h"

#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>
#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

namespace Tools::ModelConversion
{
    bool IsGltfSource(const std::filesystem::path& path)
    {
        std::string extension = path.extension().string();
        for (char& character : extension)
            character = static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
        return extension == ".gltf" || extension == ".glb" || extension == ".vrm";
    }

    namespace
    {
        constexpr uint32_t MODEL_DDC_MAGIC = 0x43444D42; // "BMDC"
        constexpr uint32_t MODEL_DDC_VERSION = 7; // 7: MorphTargetData 및 MorphTrackData 저장

        struct RgbaImage
        {
            std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> Pixels{ nullptr, stbi_image_free };
            int Width = 0;
            int Height = 0;
        };

        RgbaImage ReadMaterialImage(const TextureBindingInfo& texture, const std::filesystem::path& sourcePath)
        {
            std::vector<uint8_t> fileBytes;
            const auto* encoded = &texture.EmbeddedData;
            if (!texture.IsEmbedded)
            {
                std::string decodedPath;
                for (size_t index = 0; index < texture.Path.size(); ++index)
                {
                    if (texture.Path[index] == '%' && texture.Path.size() - index >= 3)
                    {
                        const auto* first = texture.Path.data() + index + 1;
                        unsigned int value = 0;
                        const auto parsed = std::from_chars(first, first + 2, value, 16);
                        if (parsed.ec == std::errc{} && parsed.ptr == first + 2)
                        {
                            if (value == 0)
                                return {};
                            decodedPath.push_back(static_cast<char>(value));
                            index += 2;
                            continue;
                        }
                    }
                    decodedPath.push_back(texture.Path[index]);
                }
                std::filesystem::path texturePath = sourcePath.parent_path() / std::filesystem::u8path(decodedPath);
                std::error_code existsEc;
                if (!std::filesystem::is_regular_file(texturePath, existsEc) || existsEc)
                {
                    // Poly Haven 등 일부 glTF는 .jpg URI를 기록하지만 실제 텍스처가 .png 등으로 제공되는 경우가 있다.
                    static constexpr std::array<const char*, 5> kFallbackExts = { ".png", ".jpg", ".jpeg", ".tga", ".bmp" };
                    for (const char* ext : kFallbackExts)
                    {
                        std::filesystem::path alt = texturePath;
                        alt.replace_extension(ext);
                        existsEc.clear();
                        if (std::filesystem::is_regular_file(alt, existsEc) && !existsEc)
                        {
                            texturePath = std::move(alt);
                            break;
                        }
                    }
                }
                std::ifstream file(texturePath, std::ios::binary | std::ios::ate);
                const auto size = file.tellg();
                if (size <= 0 || size > std::numeric_limits<int>::max())
                    return {};
                fileBytes.resize(static_cast<size_t>(size));
                file.seekg(0);
                if (!file.read(reinterpret_cast<char*>(fileBytes.data()), static_cast<std::streamsize>(fileBytes.size())))
                    return {};
                encoded = &fileBytes;
            }

            RgbaImage image;
            if (!encoded->empty() && encoded->size() <= static_cast<size_t>(std::numeric_limits<int>::max()))
                image.Pixels.reset(stbi_load_from_memory(encoded->data(), static_cast<int>(encoded->size()), &image.Width, &image.Height, nullptr, STBI_rgb_alpha));
            return image;
        }

        constexpr uint8_t ScaleChannel(uint8_t channel, float factor)
        {
            return static_cast<uint8_t>(channel * std::clamp(factor, 0.0f, 1.0f) + 0.5f);
        }

        constexpr std::array<uint8_t, 4> PackGltfPbr(uint8_t roughness, uint8_t metallic, uint8_t ao,
            float roughnessFactor, float metallicFactor, float aoStrength)
        {
            // The current Lit shader treats AO <= 0.01 as an absent channel.
            const auto packedAo = static_cast<uint8_t>(255 - ScaleChannel(static_cast<uint8_t>(255 - ao), aoStrength));
            return { ScaleChannel(roughness, roughnessFactor), ScaleChannel(metallic, metallicFactor), 255,
                std::max<uint8_t>(3, packedAo) };
        }

        static_assert(PackGltfPbr(200, 255, 80, 0.5f, 0.0f, 1.0f) == std::array<uint8_t, 4>{100, 0, 255, 80});

        bool BuildGltfPbrTexture(MaterialData& material, const TextureBindingInfo& occlusion,
            const std::filesystem::path& sourcePath, float occlusionStrength)
        {
            auto& mr = material.MetallicRoughnessTexture;
            if (mr.Path.empty() && occlusion.Path.empty())
                return true;

            const RgbaImage mrImage = mr.Path.empty() ? RgbaImage{} : ReadMaterialImage(mr, sourcePath);
            const bool sharedImage = !mr.Path.empty() && mr.Path == occlusion.Path;
            const RgbaImage aoImage = occlusion.Path.empty() || sharedImage ? RgbaImage{} : ReadMaterialImage(occlusion, sourcePath);
            if ((!mr.Path.empty() && !mrImage.Pixels) || (!occlusion.Path.empty() && !sharedImage && !aoImage.Pixels))
                return false;

            const int width = std::max(mrImage.Width, aoImage.Width);
            const int height = std::max(mrImage.Height, aoImage.Height);
            const auto pixelCount = static_cast<size_t>(width) * height;
            if (pixelCount > static_cast<size_t>(std::numeric_limits<int>::max()) / 4)
                return false;
            std::vector<uint8_t> pixels(pixelCount * 4);
            const auto sample = [width, height](const RgbaImage& image, int x, int y, size_t channel) -> uint8_t
                {
                    if (!image.Pixels)
                        return 255;
                    if (image.Width == width && image.Height == height)
                        return image.Pixels.get()[(static_cast<size_t>(y) * width + x) * 4 + channel];

                    const float u = std::clamp((x + 0.5f) * image.Width / width - 0.5f, 0.0f, static_cast<float>(image.Width - 1));
                    const float v = std::clamp((y + 0.5f) * image.Height / height - 0.5f, 0.0f, static_cast<float>(image.Height - 1));
                    const int left = static_cast<int>(u), top = static_cast<int>(v);
                    const int right = std::min(left + 1, image.Width - 1), bottom = std::min(top + 1, image.Height - 1);
                    const auto at = [&](int col, int row) { return static_cast<float>(image.Pixels.get()[(static_cast<size_t>(row) * image.Width + col) * 4 + channel]); };
                    return static_cast<uint8_t>(std::lerp(std::lerp(at(left, top), at(right, top), u - left),
                        std::lerp(at(left, bottom), at(right, bottom), u - left), v - top) + 0.5f);
                };
            for (int y = 0; y < height; ++y)
            {
                for (int x = 0; x < width; ++x)
                {
                    const auto pbr = PackGltfPbr(sample(mrImage, x, y, 1), sample(mrImage, x, y, 2),
                        sample(sharedImage ? mrImage : aoImage, x, y, 0), material.RoughnessFactor, material.MetallicFactor, occlusionStrength);
                    std::copy(pbr.begin(), pbr.end(), pixels.data() + (static_cast<size_t>(y) * width + x) * 4);
                }
            }

            TextureBindingInfo packed;
            const auto appendPng = [](void* context, void* bytes, int size)
                {
                    auto& output = *static_cast<std::vector<uint8_t>*>(context);
                    const auto* begin = static_cast<const uint8_t*>(bytes);
                    output.insert(output.end(), begin, begin + size);
                };
            if (!stbi_write_png_to_func(appendPng, &packed.EmbeddedData, width, height, 4, pixels.data(), width * 4))
                return false;
            packed.Path = "PBR.png";
            packed.IsEmbedded = true;
            mr = std::move(packed);
            return true;
        }

        struct LegacyVertexData
        {
            std::array<float, 3> Position;
            std::array<float, 3> Normal;
            std::array<float, 2> TexCoord;
            std::array<float, 3> Tangent;
            std::array<float, 3> Bitangent;
            std::array<float, 4> Color;
            std::array<std::uint32_t, 4> BoneIndices;
            std::array<float, 4> BoneWeights;
        };

        void WriteString(std::ostream& os, const std::string& str)
        {
            const uint32_t len = static_cast<uint32_t>(str.size());
            os.write(reinterpret_cast<const char*>(&len), sizeof(len));
            if (len > 0) os.write(str.data(), len);
        }

        bool ReadString(std::istream& is, std::string& str)
        {
            uint32_t len = 0;
            is.read(reinterpret_cast<char*>(&len), sizeof(len));
            if (!is || len > 64 * 1024) return false;
            str.resize(len);
            if (len > 0) is.read(str.data(), len);
            return is.good();
        }

        template<typename T>
        void WritePodVector(std::ostream& os, const std::vector<T>& vec)
        {
            const uint32_t count = static_cast<uint32_t>(vec.size());
            os.write(reinterpret_cast<const char*>(&count), sizeof(count));
            if (count > 0)
            {
                const std::size_t byteCount = static_cast<std::size_t>(count) * sizeof(T);
                os.write(reinterpret_cast<const char*>(vec.data()), static_cast<std::streamsize>(byteCount));
            }
        }

        template<typename T>
        bool ReadPodVector(std::istream& is, std::vector<T>& vec)
        {
            uint32_t count = 0;
            is.read(reinterpret_cast<char*>(&count), sizeof(count));
            if (!is) return false;
            if (count == 0)
            {
                vec.clear();
                return is.good();
            }

            if (static_cast<std::size_t>(count) > std::numeric_limits<std::size_t>::max() / sizeof(T))
                return false;
            const std::size_t byteCount = static_cast<std::size_t>(count) * sizeof(T);

            // Guard against corrupted counts by checking remaining stream size on large payloads.
            if (byteCount > 64ull * 1024 * 1024)
            {
                const std::streampos curPos = is.tellg();
                is.seekg(0, std::ios::end);
                const std::streampos endPos = is.tellg();
                is.seekg(curPos, std::ios::beg);
                if (curPos < 0 || endPos < curPos)
                    return false;
                const auto remaining = static_cast<std::size_t>(endPos - curPos);
                if (byteCount > remaining)
                    return false;
            }

            vec.resize(count);
            is.read(reinterpret_cast<char*>(vec.data()), static_cast<std::streamsize>(byteCount));
            return is.good();
        }

        void WriteMesh(std::ostream& os, const MeshData& mesh)
        {
            WriteString(os, mesh.Name);
            os.write(reinterpret_cast<const char*>(&mesh.MaterialIndex), sizeof(mesh.MaterialIndex));
            os.write(reinterpret_cast<const char*>(&mesh.HasSkinning), sizeof(mesh.HasSkinning));
            os.write(reinterpret_cast<const char*>(mesh.BoundsMin.data()), sizeof(float) * 3);
            os.write(reinterpret_cast<const char*>(mesh.BoundsMax.data()), sizeof(float) * 3);
            WritePodVector(os, mesh.Vertices);
            WritePodVector(os, mesh.Indices);

            const uint32_t lodCount = static_cast<uint32_t>(mesh.LODs.size());
            os.write(reinterpret_cast<const char*>(&lodCount), sizeof(lodCount));
            for (const auto& lod : mesh.LODs) WriteMesh(os, lod);

            const uint32_t morphCount = static_cast<uint32_t>(mesh.MorphTargets.size());
            os.write(reinterpret_cast<const char*>(&morphCount), sizeof(morphCount));
            for (const auto& morph : mesh.MorphTargets)
            {
                WriteString(os, morph.Name);
                WritePodVector(os, morph.Deltas);
            }
        }

        bool ReadMesh(std::istream& is, MeshData& mesh, uint32_t version, bool allowLODs = true)
        {
            if (!ReadString(is, mesh.Name)) return false;
            is.read(reinterpret_cast<char*>(&mesh.MaterialIndex), sizeof(mesh.MaterialIndex));
            is.read(reinterpret_cast<char*>(&mesh.HasSkinning), sizeof(mesh.HasSkinning));
            is.read(reinterpret_cast<char*>(mesh.BoundsMin.data()), sizeof(float) * 3);
            is.read(reinterpret_cast<char*>(mesh.BoundsMax.data()), sizeof(float) * 3);
            if (version == 3)
            {
                std::vector<LegacyVertexData> legacy;
                if (!ReadPodVector(is, legacy)) return false;
                mesh.Vertices.resize(legacy.size());
                for (std::size_t i = 0; i < legacy.size(); ++i)
                {
                    const auto& src = legacy[i];
                    auto& dst = mesh.Vertices[i];
                    dst.Position = src.Position;
                    dst.Normal = src.Normal;
                    dst.TexCoord = src.TexCoord;
                    dst.Tangent = src.Tangent;
                    dst.Bitangent = src.Bitangent;
                    dst.Color = src.Color;
                    dst.BoneIndices = src.BoneIndices;
                    dst.BoneWeights = src.BoneWeights;
                    dst.TexCoord1 = src.TexCoord;
                }
            }
            else if (!ReadPodVector(is, mesh.Vertices)) return false;
            if (!ReadPodVector(is, mesh.Indices)) return false;

            uint32_t lodCount = 0;
            is.read(reinterpret_cast<char*>(&lodCount), sizeof(lodCount));
            if (!is || lodCount > (allowLODs ? 16u : 0u)) return false;
            mesh.LODs.resize(lodCount);
            for (uint32_t i = 0; i < lodCount; ++i)
            {
                if (!ReadMesh(is, mesh.LODs[i], version, false)) return false;
            }

            mesh.MorphTargets.clear();
            if (version >= 7)
            {
                uint32_t morphCount = 0;
                is.read(reinterpret_cast<char*>(&morphCount), sizeof(morphCount));
                if (!is || morphCount > 1024u) return false;
                mesh.MorphTargets.resize(morphCount);
                for (uint32_t i = 0; i < morphCount; ++i)
                {
                    if (!ReadString(is, mesh.MorphTargets[i].Name)) return false;
                    if (!ReadPodVector(is, mesh.MorphTargets[i].Deltas)) return false;
                }
            }
            return is.good();
        }

        std::filesystem::path GetModelDdcPath(const std::filesystem::path& sourcePath, const Options& options)
        {
            std::error_code ec;
            if (!std::filesystem::exists(sourcePath, ec)) return {};

            Tools::Ddc::DdcHasher hasher;
            const auto u8Path = sourcePath.u8string();
            hasher.Combine(u8Path.data(), u8Path.size());
            hasher.CombineFileMetadata(sourcePath);
            hasher.CombinePod(options.FlipUVs);
            hasher.CombinePod(options.ConvertToLeftHanded);
            hasher.CombinePod(options.UniformScale);
            hasher.CombinePod(options.FlipWindingOrder);
            hasher.CombinePod(options.FlipPitch);
            hasher.CombinePod(options.FlipHeading);
            hasher.CombinePod(options.GenerateLODs);
            hasher.CombinePod(options.LODCount);
            hasher.CombinePod(options.TargetError);
            for (float rate : options.LODReductionRates) hasher.CombinePod(rate);
            hasher.CombineString("model_ddc_v6");
            if (IsGltfSource(sourcePath))
                hasher.CombineString("packed_gltf_pbr_v2");

            return hasher.ResolvePath(Tools::Ddc::FindDdcDirectory("models"));
        }

        bool ReadModelData(const std::filesystem::path& path, ModelData& model)
        {
            std::ifstream file(path, std::ios::binary);
            if (!file.is_open()) return false;

            uint32_t magic = 0, version = 0;
            file.read(reinterpret_cast<char*>(&magic), sizeof(magic));
            file.read(reinterpret_cast<char*>(&version), sizeof(version));
            if (magic != MODEL_DDC_MAGIC || (version != 3 && version != 5 && version != 6 && version != MODEL_DDC_VERSION)) return false;

            std::string sourcePathStr;
            if (!ReadString(file, sourcePathStr)) return false;
            model.SourcePath = std::filesystem::path(std::u8string(sourcePathStr.begin(), sourcePathStr.end()));
            file.read(reinterpret_cast<char*>(&model.MaterialCount), sizeof(model.MaterialCount));

            // 1. Materials
            uint32_t matCount = 0;
            file.read(reinterpret_cast<char*>(&matCount), sizeof(matCount));
            model.Materials.resize(matCount);
            for (auto& mat : model.Materials)
            {
                if (!ReadString(file, mat.Name)) return false;
                file.read(reinterpret_cast<char*>(mat.BaseColorFactor.data()), sizeof(float) * 4);
                file.read(reinterpret_cast<char*>(&mat.MetallicFactor), sizeof(float));
                file.read(reinterpret_cast<char*>(&mat.RoughnessFactor), sizeof(float));
                if (version >= 6)
                {
                    uint8_t alphaModeRaw = 0;
                    file.read(reinterpret_cast<char*>(&alphaModeRaw), sizeof(uint8_t));
                    mat.AlphaMode = alphaModeRaw <= static_cast<uint8_t>(MaterialAlphaMode::Blend)
                        ? static_cast<MaterialAlphaMode>(alphaModeRaw) : MaterialAlphaMode::Opaque;
                    file.read(reinterpret_cast<char*>(&mat.AlphaCutoff), sizeof(float));
                    file.read(reinterpret_cast<char*>(&mat.DoubleSided), sizeof(bool));
                }
                auto readTexInfo = [&file](TextureBindingInfo& info) -> bool
                    {
                        if (!ReadString(file, info.Path)) return false;
                        file.read(reinterpret_cast<char*>(&info.IsEmbedded), sizeof(bool));
                        return ReadPodVector(file, info.EmbeddedData);
                    };
                if (!readTexInfo(mat.BaseColorTexture) || !readTexInfo(mat.NormalTexture) ||
                    !readTexInfo(mat.MetallicRoughnessTexture) || !readTexInfo(mat.EmissiveTexture))
                    return false;
            }

            // 2. Meshes
            uint32_t meshCount = 0;
            file.read(reinterpret_cast<char*>(&meshCount), sizeof(meshCount));
            model.Meshes.resize(meshCount);
            for (auto& mesh : model.Meshes)
            {
                if (!ReadMesh(file, mesh, version)) return false;
            }

            // 3. Nodes
            uint32_t nodeCount = 0;
            file.read(reinterpret_cast<char*>(&nodeCount), sizeof(nodeCount));
            model.Nodes.resize(nodeCount);
            for (auto& node : model.Nodes)
            {
                if (!ReadString(file, node.Name)) return false;
                file.read(reinterpret_cast<char*>(&node.ParentIndex), sizeof(node.ParentIndex));
                file.read(reinterpret_cast<char*>(node.LocalTransform.data()), sizeof(float) * 16);
                if (!ReadPodVector(file, node.MeshIndices)) return false;
            }

            // 4. Bones
            uint32_t boneCount = 0;
            file.read(reinterpret_cast<char*>(&boneCount), sizeof(boneCount));
            model.Bones.resize(boneCount);
            for (auto& bone : model.Bones)
            {
                if (!ReadString(file, bone.Name)) return false;
                file.read(reinterpret_cast<char*>(&bone.ParentIndex), sizeof(bone.ParentIndex));
                file.read(reinterpret_cast<char*>(bone.OffsetMatrix.data()), sizeof(float) * 16);
                file.read(reinterpret_cast<char*>(bone.LocalTransform.data()), sizeof(float) * 16);
            }

            // 5. Animations
            uint32_t animCount = 0;
            file.read(reinterpret_cast<char*>(&animCount), sizeof(animCount));
            model.Animations.resize(animCount);
            for (auto& anim : model.Animations)
            {
                if (!ReadString(file, anim.Name)) return false;
                file.read(reinterpret_cast<char*>(&anim.Duration), sizeof(anim.Duration));
                file.read(reinterpret_cast<char*>(&anim.TicksPerSecond), sizeof(anim.TicksPerSecond));
                uint32_t trackCount = 0;
                file.read(reinterpret_cast<char*>(&trackCount), sizeof(trackCount));
                anim.Tracks.resize(trackCount);
                for (auto& track : anim.Tracks)
                {
                    if (!ReadString(file, track.BoneName)) return false;
                    if (!ReadPodVector(file, track.PositionKeys) || !ReadPodVector(file, track.RotationKeys) ||
                        !ReadPodVector(file, track.ScaleKeys))
                        return false;
                }
                anim.MorphTracks.clear();
                if (version >= 7)
                {
                    uint32_t morphTrackCount = 0;
                    file.read(reinterpret_cast<char*>(&morphTrackCount), sizeof(morphTrackCount));
                    if (!file || morphTrackCount > 1024u) return false;
                    anim.MorphTracks.resize(morphTrackCount);
                    for (auto& mt : anim.MorphTracks)
                    {
                        if (!ReadString(file, mt.TargetMorphName)) return false;
                        if (!ReadPodVector(file, mt.WeightKeys)) return false;
                    }
                }
            }

            return file.good();
        }

        bool WriteModelData(const std::filesystem::path& path, const ModelData& model)
        {
            std::ofstream file(path, std::ios::binary | std::ios::trunc);
            if (!file.is_open()) return false;

            file.write(reinterpret_cast<const char*>(&MODEL_DDC_MAGIC), sizeof(MODEL_DDC_MAGIC));
            file.write(reinterpret_cast<const char*>(&MODEL_DDC_VERSION), sizeof(MODEL_DDC_VERSION));
            const auto utf8Path = model.SourcePath.u8string();
            WriteString(file, std::string(utf8Path.begin(), utf8Path.end()));
            file.write(reinterpret_cast<const char*>(&model.MaterialCount), sizeof(model.MaterialCount));

            // 1. Materials
            const uint32_t matCount = static_cast<uint32_t>(model.Materials.size());
            file.write(reinterpret_cast<const char*>(&matCount), sizeof(matCount));
            for (const auto& mat : model.Materials)
            {
                WriteString(file, mat.Name);
                file.write(reinterpret_cast<const char*>(mat.BaseColorFactor.data()), sizeof(float) * 4);
                file.write(reinterpret_cast<const char*>(&mat.MetallicFactor), sizeof(float));
                file.write(reinterpret_cast<const char*>(&mat.RoughnessFactor), sizeof(float));
                const uint8_t alphaModeRaw = static_cast<uint8_t>(mat.AlphaMode);
                file.write(reinterpret_cast<const char*>(&alphaModeRaw), sizeof(uint8_t));
                file.write(reinterpret_cast<const char*>(&mat.AlphaCutoff), sizeof(float));
                file.write(reinterpret_cast<const char*>(&mat.DoubleSided), sizeof(bool));
                auto writeTexInfo = [&file](const TextureBindingInfo& info)
                    {
                        WriteString(file, info.Path);
                        file.write(reinterpret_cast<const char*>(&info.IsEmbedded), sizeof(bool));
                        WritePodVector(file, info.EmbeddedData);
                    };
                writeTexInfo(mat.BaseColorTexture);
                writeTexInfo(mat.NormalTexture);
                writeTexInfo(mat.MetallicRoughnessTexture);
                writeTexInfo(mat.EmissiveTexture);
            }

            // 2. Meshes
            const uint32_t meshCount = static_cast<uint32_t>(model.Meshes.size());
            file.write(reinterpret_cast<const char*>(&meshCount), sizeof(meshCount));
            for (const auto& mesh : model.Meshes) WriteMesh(file, mesh);

            // 3. Nodes
            const uint32_t nodeCount = static_cast<uint32_t>(model.Nodes.size());
            file.write(reinterpret_cast<const char*>(&nodeCount), sizeof(nodeCount));
            for (const auto& node : model.Nodes)
            {
                WriteString(file, node.Name);
                file.write(reinterpret_cast<const char*>(&node.ParentIndex), sizeof(node.ParentIndex));
                file.write(reinterpret_cast<const char*>(node.LocalTransform.data()), sizeof(float) * 16);
                WritePodVector(file, node.MeshIndices);
            }

            // 4. Bones
            const uint32_t boneCount = static_cast<uint32_t>(model.Bones.size());
            file.write(reinterpret_cast<const char*>(&boneCount), sizeof(boneCount));
            for (const auto& bone : model.Bones)
            {
                WriteString(file, bone.Name);
                file.write(reinterpret_cast<const char*>(&bone.ParentIndex), sizeof(bone.ParentIndex));
                file.write(reinterpret_cast<const char*>(bone.OffsetMatrix.data()), sizeof(float) * 16);
                file.write(reinterpret_cast<const char*>(bone.LocalTransform.data()), sizeof(float) * 16);
            }

            // 5. Animations
            const uint32_t animCount = static_cast<uint32_t>(model.Animations.size());
            file.write(reinterpret_cast<const char*>(&animCount), sizeof(animCount));
            for (const auto& anim : model.Animations)
            {
                WriteString(file, anim.Name);
                file.write(reinterpret_cast<const char*>(&anim.Duration), sizeof(anim.Duration));
                file.write(reinterpret_cast<const char*>(&anim.TicksPerSecond), sizeof(anim.TicksPerSecond));
                const uint32_t trackCount = static_cast<uint32_t>(anim.Tracks.size());
                file.write(reinterpret_cast<const char*>(&trackCount), sizeof(trackCount));
                for (const auto& track : anim.Tracks)
                {
                    WriteString(file, track.BoneName);
                    WritePodVector(file, track.PositionKeys);
                    WritePodVector(file, track.RotationKeys);
                    WritePodVector(file, track.ScaleKeys);
                }
                const uint32_t morphTrackCount = static_cast<uint32_t>(anim.MorphTracks.size());
                file.write(reinterpret_cast<const char*>(&morphTrackCount), sizeof(morphTrackCount));
                for (const auto& mt : anim.MorphTracks)
                {
                    WriteString(file, mt.TargetMorphName);
                    WritePodVector(file, mt.WeightKeys);
                }
            }

            file.close();
            return file.good();
        }

        void SaveModelToDdc(const std::filesystem::path& ddcPath, const ModelData& model)
        {
            auto tmpPath = ddcPath;
            tmpPath += ".tmp";
            if (WriteModelData(tmpPath, model))
            {
                std::error_code ec;
                std::filesystem::rename(tmpPath, ddcPath, ec);
            }
        }

        Result Fail(Error code, std::string message)
        {
            return { code, std::move(message), std::nullopt };
        }

        std::array<float, 3> CopyVector(const aiVector3D& value,
            const aiVector3D& axisSign = aiVector3D(1.0f, 1.0f, 1.0f), float scale = 1.0f)
        {
            return {
                static_cast<float>(value.x * axisSign.x) * scale,
                static_cast<float>(value.y * axisSign.y) * scale,
                static_cast<float>(value.z * axisSign.z) * scale
            };
        }

        std::array<float, 16> CopyMatrixColumnMajor(const aiMatrix4x4& matrix, float translationScale = 1.0f)
        {
            return {
                static_cast<float>(matrix.a1), static_cast<float>(matrix.b1), static_cast<float>(matrix.c1), static_cast<float>(matrix.d1),
                static_cast<float>(matrix.a2), static_cast<float>(matrix.b2), static_cast<float>(matrix.c2), static_cast<float>(matrix.d2),
                static_cast<float>(matrix.a3), static_cast<float>(matrix.b3), static_cast<float>(matrix.c3), static_cast<float>(matrix.d3),
                static_cast<float>(matrix.a4) * translationScale, static_cast<float>(matrix.b4) * translationScale,
                static_cast<float>(matrix.c4) * translationScale, static_cast<float>(matrix.d4)
            };
        }

        template<std::size_t N>
        bool IsFinite(const std::array<float, N>& values)
        {
            return std::all_of(values.begin(), values.end(), [](float value) { return std::isfinite(value); });
        }
    } // namespace

    void GenerateMeshLODs(MeshData& mesh, const Options& options)
        {
            if (!options.GenerateLODs || options.LODCount <= 1 || mesh.Indices.empty() || mesh.Vertices.empty())
                return;

            const size_t sourceIndexCount = mesh.Indices.size();
            const size_t sourceVertexCount = mesh.Vertices.size();
            const size_t lodLevelsToGenerate = std::min<size_t>(
                static_cast<size_t>(options.LODCount - 1),
                options.LODReductionRates.size());

            mesh.LODs.reserve(lodLevelsToGenerate);

            for (size_t lodIdx = 0; lodIdx < lodLevelsToGenerate; ++lodIdx)
            {
                const float targetRatio = options.LODReductionRates[lodIdx];
                if (targetRatio <= 0.0f || targetRatio >= 1.0f)
                    continue;

                size_t targetIndexCount = static_cast<size_t>(static_cast<float>(sourceIndexCount) * targetRatio);
                targetIndexCount = (targetIndexCount / 3) * 3;
                if (targetIndexCount < 3)
                    targetIndexCount = 3;

                // 원거리 LOD일수록 화면 크기가 작아지므로 허용 기하 오차를 점진적으로 확대 (LOD1: ~3~5%, LOD2: ~8~15%)
                const float stepMultiplier = lodIdx == 0 ? 2.5f : 6.0f;
                const float lodTargetError = std::clamp(options.TargetError * stepMultiplier, 0.01f, 0.30f);

                std::vector<unsigned int> destinationIndices(sourceIndexCount);
                float resultError = 0.0f;
                size_t simplifiedIndexCount = meshopt_simplify(
                    destinationIndices.data(),
                    mesh.Indices.data(),
                    sourceIndexCount,
                    &mesh.Vertices[0].Position[0],
                    sourceVertexCount,
                    sizeof(VertexData),
                    targetIndexCount,
                    lodTargetError,
                    0,
                    &resultError
                );

                // UV Seam이나 비다양체 에지로 인해 목표치에 충분히 도달하지 못한 경우 meshopt_simplifySloppy로 추가 축소
                const size_t acceptableThreshold = static_cast<size_t>(static_cast<double>(targetIndexCount) * 1.15);
                if (simplifiedIndexCount > acceptableThreshold)
                {
                    std::vector<unsigned int> sloppyIndices(sourceIndexCount);
                    float sloppyError = 0.0f;
                    const size_t sloppyCount = meshopt_simplifySloppy(
                        sloppyIndices.data(),
                        mesh.Indices.data(),
                        sourceIndexCount,
                        &mesh.Vertices[0].Position[0],
                        sourceVertexCount,
                        sizeof(VertexData),
                        targetIndexCount,
                        lodTargetError * 1.5f,
                        &sloppyError
                    );

                    if (sloppyCount > 0 && sloppyCount < simplifiedIndexCount)
                    {
                        simplifiedIndexCount = sloppyCount;
                        destinationIndices = std::move(sloppyIndices);
                    }
                }

                if (simplifiedIndexCount > 0 && simplifiedIndexCount < sourceIndexCount)
                {
                    destinationIndices.resize(simplifiedIndexCount);

                    std::vector<unsigned int> remap(sourceVertexCount);
                    const size_t uniqueVertexCount = meshopt_generateVertexRemap(
                        remap.data(),
                        destinationIndices.data(),
                        simplifiedIndexCount,
                        mesh.Vertices.data(),
                        sourceVertexCount,
                        sizeof(VertexData)
                    );

                    MeshData lodMesh;
                    lodMesh.Name = mesh.Name + "_LOD" + std::to_string(lodIdx + 1);
                    lodMesh.MaterialIndex = mesh.MaterialIndex;
                    lodMesh.HasSkinning = mesh.HasSkinning;
                    lodMesh.Vertices.resize(uniqueVertexCount);
                    lodMesh.Indices.resize(simplifiedIndexCount);

                    meshopt_remapVertexBuffer(
                        lodMesh.Vertices.data(),
                        mesh.Vertices.data(),
                        sourceVertexCount,
                        sizeof(VertexData),
                        remap.data()
                    );

                    meshopt_remapIndexBuffer(
                        lodMesh.Indices.data(),
                        destinationIndices.data(),
                        simplifiedIndexCount,
                        remap.data()
                    );

                    if (!lodMesh.Vertices.empty())
                    {
                        lodMesh.BoundsMin = lodMesh.BoundsMax = lodMesh.Vertices[0].Position;
                        for (const auto& v : lodMesh.Vertices)
                        {
                            for (size_t a = 0; a < 3; ++a)
                            {
                                lodMesh.BoundsMin[a] = std::min(lodMesh.BoundsMin[a], v.Position[a]);
                                lodMesh.BoundsMax[a] = std::max(lodMesh.BoundsMax[a], v.Position[a]);
                            }
                        }
                    }

                    mesh.LODs.push_back(std::move(lodMesh));
                }
            }
        }

        class AssimpProgressBridge final : public Assimp::ProgressHandler
        {
        public:
            AssimpProgressBridge(const ProgressCallback& callback, float scale, float& maxReported)
                : m_Callback(callback), m_Scale(scale), m_MaxReported(maxReported) {}

            bool Update(float percentage) override
            {
                if (!m_Callback) return true;
                if (percentage >= 0.0f && std::isfinite(percentage))
                {
                    const float mapped = std::clamp(percentage, 0.0f, 1.0f) * m_Scale;
                    if (mapped > m_MaxReported) m_MaxReported = mapped;
                }
                return m_Callback(m_MaxReported);
            }

        private:
            const ProgressCallback& m_Callback;
            float m_Scale = 0.6f;
            float& m_MaxReported;
        };

    static Result ConvertModel(const std::filesystem::path& path, const Options& options, bool writeCache,
        const ProgressCallback& onProgress)
    {
        float maxReported = 0.0f;
        const auto reportProgress = [&](float value) -> bool
        {
            if (!onProgress) return true;
            const float clamped = std::clamp(value, 0.0f, 1.0f);
            if (clamped > maxReported) maxReported = clamped;
            return onProgress(maxReported);
        };

        if (!std::isfinite(options.UniformScale) || options.UniformScale <= 0.0f)
            return Fail(Error::InvalidData, "Import scale must be finite and positive.");
        std::error_code ec;
        const auto sourcePath = std::filesystem::absolute(path, ec).lexically_normal();
        if (ec || path.empty() || !std::filesystem::is_regular_file(sourcePath, ec))
            return Fail(Error::InvalidPath, "Model file is missing or is not a regular file.");
        // ── 0. 모델 DDC 캐시 조회 (적중 시 Assimp 및 LOD 계산 100% 스킵) ──
        const auto ddcPath = GetModelDdcPath(sourcePath, options);
        if (!ddcPath.empty())
        {
            ModelData cachedModel;
            if (ReadModelData(ddcPath, cachedModel))
            {
                (void)reportProgress(1.0f);
                return { Error::None, {}, std::move(cachedModel) };
            }
        }
        if (!reportProgress(0.0f))
            return Fail(Error::ReadFailed, "Model conversion cancelled.");

        unsigned int flags = aiProcess_Triangulate | aiProcess_GenSmoothNormals |
            aiProcess_CalcTangentSpace | aiProcess_LimitBoneWeights;

        if (options.FlipUVs)
            flags |= aiProcess_FlipUVs;

        if (options.ConvertToLeftHanded)
            flags |= aiProcess_MakeLeftHanded;

        if (options.FlipWindingOrder)
            flags |= aiProcess_FlipWindingOrder;

        const auto utf8Path = sourcePath.u8string();
        const std::string filename(reinterpret_cast<const char*>(utf8Path.data()), utf8Path.size());

        Assimp::Importer importer;
        if (onProgress)
            importer.SetProgressHandler(new AssimpProgressBridge(onProgress, 0.60f, maxReported));

        std::string lowerExt = sourcePath.extension().string();
        for (char& ch : lowerExt) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));

        const aiScene* scene = nullptr;
        if (lowerExt == ".vrm")
        {
            // .vrm 파일은 내부가 표준 glTF 2.0 바이너리(.glb)이므로 "glb" 힌트로 메모리에서 로드한다.
            std::ifstream vrmFile(sourcePath, std::ios::binary | std::ios::ate);
            if (!vrmFile.is_open())
                return Fail(Error::ReadFailed, "Could not open VRM file.");
            const auto fileSize = vrmFile.tellg();
            if (fileSize <= 0)
                return Fail(Error::InvalidData, "VRM file is empty.");
            std::vector<char> vrmBytes(static_cast<std::size_t>(fileSize));
            vrmFile.seekg(0, std::ios::beg);
            vrmFile.read(vrmBytes.data(), fileSize);
            if (!vrmFile.good())
                return Fail(Error::ReadFailed, "Failed to read VRM file bytes.");
            scene = importer.ReadFileFromMemory(vrmBytes.data(), vrmBytes.size(), flags, "glb");
        }
        else
        {
            scene = importer.ReadFile(filename, flags);
        }
        importer.SetProgressHandler(nullptr);

        if (!scene)
            return Fail(Error::ReadFailed, importer.GetErrorString());

        if ((scene->mFlags & AI_SCENE_FLAGS_INCOMPLETE) || !scene->mRootNode)
            return Fail(Error::InvalidData, "Assimp returned an incomplete scene.");

        if (scene->mNumMeshes == 0 || !scene->mMeshes)
            return Fail(Error::InvalidData, "The model contains no meshes.");

        const bool isGltf = IsGltfSource(sourcePath);
        // Assimp mirrors Z for left-handed conversion. Turning glTF around Y preserves its +Z front.
        const bool gltfHeadingCorrection = options.ConvertToLeftHanded && isGltf;
        const bool flipHeading = options.FlipHeading != gltfHeadingCorrection;
        const aiVector3D axisSign(flipHeading ? -1.0f : 1.0f, options.FlipPitch ? -1.0f : 1.0f,
            flipHeading != options.FlipPitch ? -1.0f : 1.0f);
        aiMatrix4x4 orientation;
        aiMatrix4x4::Scaling(axisSign, orientation);

        ModelData model;
        model.SourcePath = sourcePath;
        model.MaterialCount = scene->mNumMaterials;
        model.Meshes.reserve(scene->mNumMeshes);

        // 1. 노드 계층 순회 및 구축 (부모 노드가 항상 자식 노드보다 앞 인덱스를 가짐)
        struct PendingNode
        {
            const aiNode* Source;
            std::int32_t ParentIndex;
        };

        std::vector<PendingNode> pending{ { scene->mRootNode, -1 } };
        std::unordered_set<const aiNode*> visited;

        while (!pending.empty())
        {
            const auto current = pending.back();
            pending.pop_back();

            if (!current.Source || !visited.insert(current.Source).second)
                return Fail(Error::InvalidData, "The node hierarchy contains an invalid or repeated node.");

            if (model.Nodes.size() >= static_cast<std::size_t>(std::numeric_limits<std::int32_t>::max()))
                return Fail(Error::LimitExceeded, "The model contains too many nodes.");

            const aiNode& source = *current.Source;

            if ((source.mNumMeshes > 0 && !source.mMeshes) ||
                (source.mNumChildren > 0 && !source.mChildren))
            {
                return Fail(Error::InvalidData, "A node contains an invalid reference array.");
            }

            NodeData node;
            node.Name = source.mName.C_Str();
            node.ParentIndex = current.ParentIndex;
            node.LocalTransform = CopyMatrixColumnMajor(orientation * source.mTransformation * orientation, options.UniformScale);
            if (!IsFinite(node.LocalTransform))
                return Fail(Error::InvalidData, "A node transform contains a non-finite value.");

            node.MeshIndices.reserve(source.mNumMeshes);

            for (unsigned int i = 0; i < source.mNumMeshes; ++i)
            {
                if (source.mMeshes[i] >= scene->mNumMeshes)
                    return Fail(Error::InvalidData, "A node references an invalid mesh index.");

                node.MeshIndices.push_back(source.mMeshes[i]);
            }

            const auto nodeIndex = static_cast<std::int32_t>(model.Nodes.size());
            model.Nodes.push_back(std::move(node));

            for (unsigned int i = source.mNumChildren; i > 0; --i)
                pending.push_back({ source.mChildren[i - 1], nodeIndex });
        }

        // 2. 스켈레톤(BoneData) 구축: 본이 하나라도 있거나 애니메이션이 있으면 노드 계층을 기반으로 본 테이블 생성
        std::unordered_map<std::string, std::array<float, 16>> boneOffsetMap;
        for (unsigned int meshIndex = 0; meshIndex < scene->mNumMeshes; ++meshIndex)
        {
            const aiMesh* source = scene->mMeshes[meshIndex];
            if (!source || !source->HasBones())
                continue;

            for (unsigned int boneIdx = 0; boneIdx < source->mNumBones; ++boneIdx)
            {
                const aiBone* bone = source->mBones[boneIdx];
                if (!bone)
                    continue;

                const std::string boneName = bone->mName.C_Str();
                if (!boneName.empty() && boneOffsetMap.find(boneName) == boneOffsetMap.end())
                {
                    const auto offsetMat = CopyMatrixColumnMajor(orientation * bone->mOffsetMatrix * orientation, options.UniformScale);
                    if (!IsFinite(offsetMat))
                        return Fail(Error::InvalidData, "A bone offset matrix contains a non-finite value.");
                    boneOffsetMap.emplace(boneName, offsetMat);
                }
            }
        }

        std::unordered_map<std::string, std::uint32_t> boneNameToIndex;
        if (!boneOffsetMap.empty()) // Node animation alone does not create a skin binding.
        {
            model.Bones.reserve(model.Nodes.size());
            for (std::size_t nodeIdx = 0; nodeIdx < model.Nodes.size(); ++nodeIdx)
            {
                const auto& node = model.Nodes[nodeIdx];
                BoneData bone;
                bone.Name = node.Name.empty() ? ("Bone_" + std::to_string(nodeIdx)) : node.Name;
                bone.ParentIndex = node.ParentIndex;
                // Keep the manual placement rotation out of the skeleton's bind pose.
                bone.LocalTransform = node.ParentIndex < 0
                    ? CopyMatrixColumnMajor(orientation * scene->mRootNode->mTransformation * orientation, options.UniformScale)
                    : node.LocalTransform;

                const auto offsetIt = boneOffsetMap.find(bone.Name);
                if (offsetIt != boneOffsetMap.end())
                    bone.OffsetMatrix = offsetIt->second;

                const auto boneIndex = static_cast<std::uint32_t>(model.Bones.size());
                boneNameToIndex.emplace(bone.Name, boneIndex);
                model.Bones.push_back(std::move(bone));
            }

            // 노드 계층에 없는 별도 본 이름이 메시에 존재할 경우 보강
            for (const auto& [boneName, offsetMat] : boneOffsetMap)
            {
                if (boneNameToIndex.find(boneName) == boneNameToIndex.end())
                {
                    BoneData bone;
                    bone.Name = boneName;
                    bone.ParentIndex = -1;
                    bone.OffsetMatrix = offsetMat;
                    const auto boneIndex = static_cast<std::uint32_t>(model.Bones.size());
                    boneNameToIndex.emplace(bone.Name, boneIndex);
                    model.Bones.push_back(std::move(bone));
                }
            }
        }

        // 3. 메시 및 정점 스키닝 가중치 추출
        if (!reportProgress(0.65f))
            return Fail(Error::ReadFailed, "Model conversion cancelled.");
        for (unsigned int meshIndex = 0; meshIndex < scene->mNumMeshes; ++meshIndex)
        {
            const aiMesh* source = scene->mMeshes[meshIndex];

            if (!source || !source->HasPositions() || !source->HasFaces() || !source->HasNormals())
                return Fail(Error::InvalidData, "A mesh is missing positions, faces, or normals.");

            if (source->mMaterialIndex >= scene->mNumMaterials)
                return Fail(Error::InvalidData, "A mesh references an invalid material index.");

            if (source->mNumFaces > std::numeric_limits<std::uint32_t>::max() / 3)
                return Fail(Error::LimitExceeded, "A mesh contains too many triangle indices.");

            MeshData mesh;
            mesh.Name = source->mName.C_Str();
            mesh.MaterialIndex = source->mMaterialIndex;
            mesh.HasSkinning = source->HasBones();
            mesh.Vertices.resize(source->mNumVertices);
            mesh.Indices.reserve(static_cast<std::size_t>(source->mNumFaces) * 3);

            for (unsigned int vertexIndex = 0; vertexIndex < source->mNumVertices; ++vertexIndex)
            {
                auto& vertex = mesh.Vertices[vertexIndex];
                vertex.Position = CopyVector(source->mVertices[vertexIndex], axisSign, options.UniformScale);
                vertex.Normal = CopyVector(source->mNormals[vertexIndex], axisSign);

                if (source->HasTextureCoords(0))
                {
                    const auto& uv = source->mTextureCoords[0][vertexIndex];
                    vertex.TexCoord = { static_cast<float>(uv.x), static_cast<float>(uv.y) };
                }
                vertex.TexCoord1 = vertex.TexCoord;
                if (source->HasTextureCoords(1))
                {
                    const auto& uv = source->mTextureCoords[1][vertexIndex];
                    vertex.TexCoord1 = { static_cast<float>(uv.x), static_cast<float>(uv.y) };
                }

                if (source->HasTangentsAndBitangents())
                {
                    vertex.Tangent = CopyVector(source->mTangents[vertexIndex], axisSign);
                    vertex.Bitangent = CopyVector(source->mBitangents[vertexIndex], axisSign);
                }

                if (source->HasVertexColors(0))
                {
                    const auto& color = source->mColors[0][vertexIndex];
                    vertex.Color = {
                        static_cast<float>(color.r), static_cast<float>(color.g),
                        static_cast<float>(color.b), static_cast<float>(color.a)
                    };
                }

                if (!IsFinite(vertex.Position) || !IsFinite(vertex.Normal) || !IsFinite(vertex.TexCoord) || !IsFinite(vertex.TexCoord1) ||
                    !IsFinite(vertex.Tangent) || !IsFinite(vertex.Bitangent) || !IsFinite(vertex.Color))
                {
                    return Fail(Error::InvalidData, "A vertex contains a non-finite value.");
                }

                if (vertexIndex == 0)
                    mesh.BoundsMin = mesh.BoundsMax = vertex.Position;

                for (std::size_t axis = 0; axis < 3; ++axis)
                {
                    mesh.BoundsMin[axis] = std::min(mesh.BoundsMin[axis], vertex.Position[axis]);
                    mesh.BoundsMax[axis] = std::max(mesh.BoundsMax[axis], vertex.Position[axis]);
                }
            }

            if (source->HasBones())
            {
                std::vector<std::uint32_t> influenceCounts(source->mNumVertices, 0);

                for (unsigned int boneIdx = 0; boneIdx < source->mNumBones; ++boneIdx)
                {
                    const aiBone* bone = source->mBones[boneIdx];
                    if (!bone)
                        continue;

                    const auto foundBone = boneNameToIndex.find(bone->mName.C_Str());
                    if (foundBone == boneNameToIndex.end())
                        continue;

                    const std::uint32_t targetBoneIndex = foundBone->second;
                    for (unsigned int weightIdx = 0; weightIdx < bone->mNumWeights; ++weightIdx)
                    {
                        const aiVertexWeight& vw = bone->mWeights[weightIdx];
                        if (vw.mVertexId >= source->mNumVertices || vw.mWeight <= 0.f)
                            continue;

                        auto& vertex = mesh.Vertices[vw.mVertexId];
                        auto& count = influenceCounts[vw.mVertexId];
                        if (count < 4)
                        {
                            vertex.BoneIndices[count] = targetBoneIndex;
                            vertex.BoneWeights[count] = static_cast<float>(vw.mWeight);
                            ++count;
                        }
                        else
                        {
                            // 이미 4개가 찬 경우 가장 작은 가중치보다 크면 교체
                            std::size_t minSlot = 0;
                            for (std::size_t slot = 1; slot < 4; ++slot)
                            {
                                if (vertex.BoneWeights[slot] < vertex.BoneWeights[minSlot])
                                    minSlot = slot;
                            }
                            if (static_cast<float>(vw.mWeight) > vertex.BoneWeights[minSlot])
                            {
                                vertex.BoneIndices[minSlot] = targetBoneIndex;
                                vertex.BoneWeights[minSlot] = static_cast<float>(vw.mWeight);
                            }
                        }
                    }
                }

                for (auto& vertex : mesh.Vertices)
                {
                    const float weightSum = vertex.BoneWeights[0] + vertex.BoneWeights[1] + vertex.BoneWeights[2] + vertex.BoneWeights[3];
                    if (weightSum > 0.f)
                    {
                        for (float& weight : vertex.BoneWeights)
                            weight /= weightSum;
                    }
                    else
                    {
                        vertex.BoneIndices = { 0, 0, 0, 0 };
                        vertex.BoneWeights = { 1.f, 0.f, 0.f, 0.f };
                    }
                }
            }

            if (source->mNumAnimMeshes > 0 && source->mAnimMeshes)
            {
                constexpr float kDeltaEpsSq = 1.0e-12f;
                mesh.MorphTargets.reserve(source->mNumAnimMeshes);
                for (unsigned int animIdx = 0; animIdx < source->mNumAnimMeshes; ++animIdx)
                {
                    const aiAnimMesh* animMesh = source->mAnimMeshes[animIdx];
                    if (!animMesh || animMesh->mNumVertices != source->mNumVertices)
                        return Fail(Error::InvalidData, "A morph target vertex count does not match its base mesh.");

                    MorphTargetData target{};
                    target.Name = animMesh->mName.C_Str();
                    if (target.Name.empty())
                        target.Name = "Morph_" + std::to_string(animIdx);

                    for (unsigned int v = 0; v < source->mNumVertices; ++v)
                    {
                        const auto& baseVert = mesh.Vertices[v];
                        std::array<float, 3> dPos{ 0.f, 0.f, 0.f };
                        std::array<float, 3> dNorm{ 0.f, 0.f, 0.f };
                        std::array<float, 3> dTan{ 0.f, 0.f, 0.f };

                        if (animMesh->HasPositions())
                        {
                            const auto p = CopyVector(animMesh->mVertices[v], axisSign, options.UniformScale);
                            if (!IsFinite(p))
                                return Fail(Error::InvalidData, "A morph target position contains a non-finite value.");
                            dPos = { p[0] - baseVert.Position[0], p[1] - baseVert.Position[1], p[2] - baseVert.Position[2] };
                        }
                        if (animMesh->HasNormals())
                        {
                            const auto n = CopyVector(animMesh->mNormals[v], axisSign);
                            if (IsFinite(n))
                                dNorm = { n[0] - baseVert.Normal[0], n[1] - baseVert.Normal[1], n[2] - baseVert.Normal[2] };
                        }
                        if (animMesh->HasTangentsAndBitangents())
                        {
                            const auto t = CopyVector(animMesh->mTangents[v], axisSign);
                            if (IsFinite(t))
                                dTan = { t[0] - baseVert.Tangent[0], t[1] - baseVert.Tangent[1], t[2] - baseVert.Tangent[2] };
                        }

                        const float posSq = dPos[0] * dPos[0] + dPos[1] * dPos[1] + dPos[2] * dPos[2];
                        const float normSq = dNorm[0] * dNorm[0] + dNorm[1] * dNorm[1] + dNorm[2] * dNorm[2];
                        const float tanSq = dTan[0] * dTan[0] + dTan[1] * dTan[1] + dTan[2] * dTan[2];
                        if (posSq > kDeltaEpsSq || normSq > kDeltaEpsSq || tanSq > kDeltaEpsSq)
                        {
                            target.Deltas.push_back({ v, dPos, dNorm, dTan });
                        }
                    }

                    mesh.MorphTargets.push_back(std::move(target));
                }
            }

            for (unsigned int faceIndex = 0; faceIndex < source->mNumFaces; ++faceIndex)
            {
                const auto& face = source->mFaces[faceIndex];

                if (face.mNumIndices != 3 || !face.mIndices)
                    return Fail(Error::UnsupportedFeature, "Only triangle meshes are supported.");

                for (unsigned int corner = 0; corner < 3; ++corner)
                {
                    if (face.mIndices[corner] >= source->mNumVertices)
                        return Fail(Error::InvalidData, "A face references an invalid vertex index.");

                    mesh.Indices.push_back(face.mIndices[corner]);
                }
            }

            GenerateMeshLODs(mesh, options);
            model.Meshes.push_back(std::move(mesh));

            const float meshRatio = static_cast<float>(meshIndex + 1) / static_cast<float>(scene->mNumMeshes);
            if (!reportProgress(0.65f + 0.25f * meshRatio))
                return Fail(Error::ReadFailed, "Model conversion cancelled.");
        }

        // 3-1. 머티리얼 및 텍스처(임베디드 포함) 정보 추출
        // Assimp glTF는 머티리얼 없는 메시용 기본 머티리얼을 끝에 덧붙인다. 어떤 메시도 쓰지 않는 끝쪽 머티리얼은 내보내지 않는다(앞 번호 유지).
        std::uint32_t usedMaterialCount = 0;
        for (const auto& mesh : model.Meshes)
            usedMaterialCount = (std::max)(usedMaterialCount, mesh.MaterialIndex + 1u);
        model.MaterialCount = usedMaterialCount;
        model.Materials.reserve(usedMaterialCount);
        bool hasExternalPbrImages = false;
        for (unsigned int matIdx = 0; matIdx < usedMaterialCount; ++matIdx)
        {
            const aiMaterial* srcMat = scene->mMaterials[matIdx];
            if (!srcMat) continue;
            MaterialData mat;
            aiString name;
            if (srcMat->Get(AI_MATKEY_NAME, name) == AI_SUCCESS)
                mat.Name = name.C_Str();
            if (mat.Name.empty())
                mat.Name = "Material_" + std::to_string(matIdx);
            aiColor4D baseColor(1.f, 1.f, 1.f, 1.f);
            if (srcMat->Get(AI_MATKEY_BASE_COLOR, baseColor) == AI_SUCCESS ||
                srcMat->Get(AI_MATKEY_COLOR_DIFFUSE, baseColor) == AI_SUCCESS)
            {
                mat.BaseColorFactor = { baseColor.r, baseColor.g, baseColor.b, baseColor.a };
            }
            float metallic = 0.f;
            if (srcMat->Get(AI_MATKEY_METALLIC_FACTOR, metallic) == AI_SUCCESS)
                mat.MetallicFactor = metallic;
            float roughness = 0.5f;
            if (srcMat->Get(AI_MATKEY_ROUGHNESS_FACTOR, roughness) == AI_SUCCESS)
                mat.RoughnessFactor = roughness;
            int twoSided = 0;
            if (srcMat->Get(AI_MATKEY_TWOSIDED, twoSided) == AI_SUCCESS && twoSided != 0)
                mat.DoubleSided = true;
            aiString alphaModeStr;
            if (srcMat->Get(AI_MATKEY_GLTF_ALPHAMODE, alphaModeStr) == AI_SUCCESS)
            {
                std::string mode = alphaModeStr.C_Str();
                for (char& ch : mode)
                    ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
                if (mode == "MASK")
                    mat.AlphaMode = MaterialAlphaMode::Mask;
                else if (mode == "BLEND")
                    mat.AlphaMode = MaterialAlphaMode::Blend;
            }
            else
            {
                float opacity = 1.f;
                if (srcMat->Get(AI_MATKEY_OPACITY, opacity) == AI_SUCCESS && std::isfinite(opacity) && opacity < 0.999f)
                {
                    mat.AlphaMode = MaterialAlphaMode::Blend;
                    if (mat.BaseColorFactor[3] >= 0.999f)
                        mat.BaseColorFactor[3] = std::clamp(opacity, 0.f, 1.f);
                }
                else if (mat.BaseColorFactor[3] < 0.999f)
                {
                    mat.AlphaMode = MaterialAlphaMode::Blend;
                }
            }
            float alphaCutoff = 0.5f;
            if (srcMat->Get(AI_MATKEY_GLTF_ALPHACUTOFF, alphaCutoff) == AI_SUCCESS && std::isfinite(alphaCutoff))
                mat.AlphaCutoff = std::clamp(alphaCutoff, 0.f, 1.f);
            auto extractTexture = [&](aiTextureType type, TextureBindingInfo& outInfo)
                {
                    if (srcMat->GetTextureCount(type) == 0) return;
                    aiString texPath;
                    if (srcMat->GetTexture(type, 0, &texPath) != AI_SUCCESS) return;
                    outInfo.Path = texPath.C_Str();
                    const aiTexture* embedded = scene->GetEmbeddedTexture(texPath.C_Str());
                    if (embedded)
                    {
                        outInfo.IsEmbedded = true;
                        // mHeight == 0 이면 PNG, JPG 등의 압축 포맷 바이너리입니다.
                        if (embedded->mHeight == 0 && embedded->mWidth > 0)
                        {
                            const auto* bytes = reinterpret_cast<const uint8_t*>(embedded->pcData);
                            outInfo.EmbeddedData.assign(bytes, bytes + embedded->mWidth);
                        }
                    }
                };
            // 슬롯별 텍스처 추출 (glTF 및 일반 모델 호환)
            extractTexture(aiTextureType_BASE_COLOR, mat.BaseColorTexture);
            if (mat.BaseColorTexture.Path.empty())
                extractTexture(aiTextureType_DIFFUSE, mat.BaseColorTexture);
            extractTexture(aiTextureType_NORMALS, mat.NormalTexture);
            if (mat.NormalTexture.Path.empty())
                extractTexture(aiTextureType_HEIGHT, mat.NormalTexture);
            if (isGltf)
            {
                extractTexture(aiTextureType_GLTF_METALLIC_ROUGHNESS, mat.MetallicRoughnessTexture);
                TextureBindingInfo occlusion;
                extractTexture(aiTextureType_LIGHTMAP, occlusion);
                float occlusionStrength = 1.0f;
                if (srcMat->Get(AI_MATKEY_GLTF_TEXTURE_STRENGTH(aiTextureType_LIGHTMAP, 0), occlusionStrength) != AI_SUCCESS)
                {
                    // Assimp 6.0.4 writes the strength under the texture file key.
                    srcMat->Get("$tex.file.strength", aiTextureType_LIGHTMAP, 0, occlusionStrength);
                }
                if (!std::isfinite(mat.RoughnessFactor) || !std::isfinite(mat.MetallicFactor) || !std::isfinite(occlusionStrength))
                    return Fail(Error::InvalidData, "A glTF material contains a non-finite PBR factor: " + mat.Name);

                const auto& mr = mat.MetallicRoughnessTexture;
                hasExternalPbrImages |= (!mr.Path.empty() && !mr.IsEmbedded) || (!occlusion.Path.empty() && !occlusion.IsEmbedded);
                if (!BuildGltfPbrTexture(mat, occlusion, sourcePath, occlusionStrength))
                    return Fail(Error::InvalidData, "Could not pack glTF PBR textures for material: " + mat.Name);
            }
            else
            {
                extractTexture(aiTextureType_UNKNOWN, mat.MetallicRoughnessTexture);
                if (mat.MetallicRoughnessTexture.Path.empty())
                    extractTexture(aiTextureType_METALNESS, mat.MetallicRoughnessTexture);
            }
            extractTexture(aiTextureType_EMISSIVE, mat.EmissiveTexture);
            model.Materials.push_back(std::move(mat));
        }

        // 4. 애니메이션 클립 및 채널(TrackData) 추출
        if (!reportProgress(0.95f))
            return Fail(Error::ReadFailed, "Model conversion cancelled.");
        model.Animations.reserve(scene->mNumAnimations);
        for (unsigned int animIdx = 0; animIdx < scene->mNumAnimations; ++animIdx)
        {
            const aiAnimation* srcAnim = scene->mAnimations[animIdx];
            if (!srcAnim)
                continue;

            AnimationData anim;
            anim.Name = srcAnim->mName.C_Str();
            if (anim.Name.empty())
                anim.Name = "Animation_" + std::to_string(animIdx);

            anim.Duration = static_cast<float>(srcAnim->mDuration);
            anim.TicksPerSecond = srcAnim->mTicksPerSecond > 0.0 ? static_cast<float>(srcAnim->mTicksPerSecond) : 25.f;
            anim.Tracks.reserve(srcAnim->mNumChannels);

            for (unsigned int chanIdx = 0; chanIdx < srcAnim->mNumChannels; ++chanIdx)
            {
                const aiNodeAnim* channel = srcAnim->mChannels[chanIdx];
                if (!channel)
                    continue;

                TrackData track;
                track.BoneName = channel->mNodeName.C_Str();
                if (track.BoneName.empty())
                    continue;

                track.PositionKeys.reserve(channel->mNumPositionKeys);
                for (unsigned int k = 0; k < channel->mNumPositionKeys; ++k)
                {
                    const auto& key = channel->mPositionKeys[k];
                    VectorKeyData vk{ static_cast<float>(key.mTime), CopyVector(key.mValue) };
                    if (!std::isfinite(vk.Time) || !IsFinite(vk.Value))
                        continue;

                    vk.Value = CopyVector(key.mValue, axisSign, options.UniformScale);
                    if (!IsFinite(vk.Value))
                        return Fail(Error::InvalidData, "A scaled animation position contains a non-finite value.");

                    track.PositionKeys.push_back(vk);
                }

                track.RotationKeys.reserve(channel->mNumRotationKeys);
                for (unsigned int k = 0; k < channel->mNumRotationKeys; ++k)
                {
                    const auto& key = channel->mRotationKeys[k];
                    QuatKeyData qk;
                    qk.Time = static_cast<float>(key.mTime);
                    qk.Value = {
                        static_cast<float>(key.mValue.x * axisSign.x), static_cast<float>(key.mValue.y * axisSign.y),
                        static_cast<float>(key.mValue.z * axisSign.z), static_cast<float>(key.mValue.w)
                    };
                    if (std::isfinite(qk.Time) && IsFinite(qk.Value))
                        track.RotationKeys.push_back(qk);
                }

                track.ScaleKeys.reserve(channel->mNumScalingKeys);
                for (unsigned int k = 0; k < channel->mNumScalingKeys; ++k)
                {
                    const auto& key = channel->mScalingKeys[k];
                    VectorKeyData sk{ static_cast<float>(key.mTime), CopyVector(key.mValue) };
                    if (std::isfinite(sk.Time) && IsFinite(sk.Value))
                        track.ScaleKeys.push_back(sk);
                }

                anim.Tracks.push_back(std::move(track));
            }

            if (srcAnim->mNumMorphMeshChannels > 0 && srcAnim->mMorphMeshChannels)
            {
                std::unordered_map<std::string, std::size_t> morphTrackByName;
                for (unsigned int chIdx = 0; chIdx < srcAnim->mNumMorphMeshChannels; ++chIdx)
                {
                    const aiMeshMorphAnim* morphChan = srcAnim->mMorphMeshChannels[chIdx];
                    if (!morphChan || !morphChan->mKeys || morphChan->mNumKeys == 0)
                        continue;

                    const std::string chanName = morphChan->mName.C_Str();
                    const MeshData* targetMesh = nullptr;
                    for (const auto& candidateMesh : model.Meshes)
                    {
                        if (!candidateMesh.MorphTargets.empty() && candidateMesh.Name == chanName)
                        {
                            targetMesh = &candidateMesh;
                            break;
                        }
                    }
                    if (!targetMesh)
                    {
                        for (const auto& candidateMesh : model.Meshes)
                        {
                            if (!candidateMesh.MorphTargets.empty())
                            {
                                targetMesh = &candidateMesh;
                                break;
                            }
                        }
                    }
                    if (!targetMesh)
                        continue;

                    for (unsigned int k = 0; k < morphChan->mNumKeys; ++k)
                    {
                        const aiMeshMorphKey& key = morphChan->mKeys[k];
                        const float keyTime = static_cast<float>(key.mTime);
                        if (!std::isfinite(keyTime) || !key.mValues || !key.mWeights)
                            continue;

                        for (unsigned int e = 0; e < key.mNumValuesAndWeights; ++e)
                        {
                            const unsigned int morphIdx = key.mValues[e];
                            const float weight = static_cast<float>(key.mWeights[e]);
                            if (morphIdx >= targetMesh->MorphTargets.size() || !std::isfinite(weight))
                                continue;

                            const std::string& morphName = targetMesh->MorphTargets[morphIdx].Name;
                            auto [it, inserted] = morphTrackByName.emplace(morphName, anim.MorphTracks.size());
                            if (inserted)
                            {
                                MorphTrackData mt{};
                                mt.TargetMorphName = morphName;
                                anim.MorphTracks.push_back(std::move(mt));
                            }
                            anim.MorphTracks[it->second].WeightKeys.push_back({ keyTime, weight });
                        }
                    }
                }
            }

            model.Animations.push_back(std::move(anim));
        }

        // ── DDC 캐시 저장 (원자적 쓰기) ──
        // The model cache key does not track changes to images referenced by the source file.
        if (writeCache && !ddcPath.empty() && !hasExternalPbrImages)
        {
            SaveModelToDdc(ddcPath, model);
        }
        (void)reportProgress(1.0f);
        return { Error::None, {}, std::move(model) };
    }

    Result ConvertStaticModel(const std::filesystem::path& path, const Options& options,
        const ProgressCallback& onProgress)
    {
        return ConvertModel(path, options, true, onProgress);
    }

    Result ConvertModelToSnapshot(const std::filesystem::path& sourcePath,
        const std::filesystem::path& snapshotPath, const Options& options,
        const ProgressCallback& onProgress)
    {
        auto result = ConvertModel(sourcePath, options, false, onProgress);
        if (result && !WriteModelData(snapshotPath, *result.Model))
            return Fail(Error::InternalError, "Could not write model worker snapshot.");
        return result;
    }

    Result ReadModelSnapshot(const std::filesystem::path& snapshotPath)
    {
        ModelData model;
        if (!ReadModelData(snapshotPath, model) || model.Meshes.empty() || model.Nodes.empty())
            return Fail(Error::InvalidData, "Could not read model worker snapshot.");
        return { Error::None, {}, std::move(model) };
    }
}
