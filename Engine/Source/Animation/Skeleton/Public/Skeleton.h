#pragma once

#include "Bone.h"
#include "Resource.h"
#include <span>
#include <unordered_map>
#include <vector>

struct SkeletonCreateDesc : public ResourceCreateDesc
{
	std::vector<Bone> Bones;
};

BEGIN(Engine)

CLASS()
class ENGINE_API Skeleton : public Resource
{
	REFLECT_CLASS()
	DECLARE_RESOURCE(Skeleton)
#pragma region Constructor&Destructor
private:
	using DESC = SkeletonCreateDesc;
	Skeleton() : Resource(EResourceType::Skeleton) {}
	virtual ~Skeleton() = default;
	EResult Initialize(void* arg = nullptr) override;
public:
	static Skeleton* Create(void* arg = nullptr);
	virtual void Free() override;
#pragma endregion

#pragma region Getter
public:
	const std::vector<Bone>& GetBones() const { return m_Bones; }
	[[nodiscard]] static uint64 ComputeSkinBindingSignature(std::span<const Bone> bones);
	[[nodiscard]] uint64 GetSkinBindingSignature() const { return ComputeSkinBindingSignature(m_Bones); }
	const std::unordered_map<wstring, uint32>& GetBoneMap() const { return m_BoneMap; }
	uint32 GetBoneIndex(const wstring& boneName) const;
	wstring GetBoneName(uint32 boneIndex) const;
protected:
	EResult OnPostLoad() override;
#pragma endregion


#pragma region Member Variable
private:
	PROPERTY(CATEGORY("CATEGORY_BONES"))
	std::vector<Bone> m_Bones;

	PROPERTY(CATEGORY("CATEGORY_BONES"))
	std::unordered_map<wstring, uint32> m_BoneMap;
#pragma endregion
};
END