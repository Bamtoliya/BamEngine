#pragma once

#include "Texture.h"
#include "ResourceHandle.h"
#include "Rect.h"
#include "Types.h"
#include <vector>

struct SpriteCreateDesc : public ResourceCreateDesc
{
	Engine::ResourceHandle<Engine::Texture> texture;
	Engine::wstring texturePath = L"";
	Engine::Rect region = { 0.f, 0.f, 0.f, 0.f };
	Engine::vec2 pivot = { 0.5f, 0.5f };
	Engine::vec4 border = { 0.f, 0.f, 0.f, 0.f }; // Left, Right, Top, Bottom (9-Slice용)
	Engine::f32 pixelPerUnit = DEFAULT_PPU;
};

BEGIN(Engine)

CLASS()
class ENGINE_API Sprite final : public Resource
{
	REFLECT_CLASS()
	DECLARE_RESOURCE(Sprite)
	using DESC = SpriteCreateDesc;
#pragma region Constructor&Destructor
private:
	Sprite() : Resource(EResourceType::Sprite) {}
	virtual ~Sprite() = default;
	EResult Initialize(void* arg = nullptr) override;
public:
	static Sprite* Create(void* arg = nullptr);
	virtual void Free() override;
#pragma endregion


#pragma region Bind
public:
	EResult Bind(uint32 slot) override;
#pragma endregion

#pragma region MyRegion
public:
	vec4 GetUVTransform();
	f32 GetPixelPerUnit() const { return m_PixelPerUnit; }
	void SetPixelPerUnit(f32 ppu) { m_PixelPerUnit = ppu; IncreaseVersion(); }
	bool TryGetQuadMatrix(mat4& matrix) const;
#pragma endregion

#pragma region Region Management
public:
	Rect GetRegion() const { return m_Region; }
	EResult SetRegion(const Rect& region);
	vec4 GetRegionUV() const { return vec4(m_Region); }
#pragma endregion

#pragma region Pivot Management
public:
	vec2 GetPivot() const { return m_Pivot; }
	EResult SetPivot(const vec2& pivot);
#pragma endregion

#pragma region Border Management
public:
	vec4 GetBorder() const { return m_Border; }
	EResult SetBorder(const vec4& border);
#pragma endregion

#pragma region Texture Management
public:
	Texture* GetTexture() { return m_Texture.Get(); }
	const ResourceHandle<Texture>& GetTextureHandle() const { return m_Texture; }
	EResult SetTexture(ResourceHandle<Texture> texture);
#pragma endregion

#pragma region Dependencies
public:
	bool CollectResourceDependencies(std::vector<Handle>& out) const override
	{
		const Handle texture = m_Texture.GetRawHandle();

		if (texture.IsValid())
			out.push_back(texture);

		return true;
	}
#pragma endregion


#pragma region Member Variable
private:
	PROPERTY(READONLY)
	ResourceHandle<Texture> m_Texture;

	PROPERTY(READONLY)
	Rect m_Region = { 0.f, 0.f, 0.f, 0.f };

	PROPERTY(DEFAULT(vec2(0.5f, 0.5f)))
	vec2 m_Pivot = { 0.5f, 0.5f };

	PROPERTY(DEFAULT(vec4(0.f, 0.f, 0.f, 0.f)))
	vec4 m_Border = { 0.f, 0.f, 0.f, 0.f }; // Left, Right, Top, Bottom (픽셀 인셋)

	PROPERTY(DEFAULT(100.f))
	f32 m_PixelPerUnit = { DEFAULT_PPU };

#pragma endregion
};
END
