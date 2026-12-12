#include "ResourcePicker.h"
#include "MaterialInterface.h"
#include "Mesh.h"
#include "Model.h"
#include "PlatformPath.h"
#include <cmath>

namespace Editor::Detail
{
	ResourceFieldThumbnail GetResourceFieldThumbnail(Engine::Resource* resource)
	{
		ResourceFieldThumbnail result;
		if (resource == nullptr) return result;

		if (auto* texture = dynamic_cast<Engine::Texture*>(resource))
		{
			auto* rhiTex = texture->GetRHITexture();
			if (rhiTex != nullptr &&
				rhiTex->GetDimension() == Engine::ETextureDimension::Texture2D &&
				rhiTex->GetArraySize() == 1)
			{
				result.Texture = rhiTex;
			}
			else
			{
				const auto& path = resource->GetPath().empty() ? resource->GetKey() : resource->GetPath();
				if (!path.empty())
					result = GetResourcePickerThumbnail(Engine::PlatformPath::ResolveUri(path));
			}
		}
		else if (auto* sprite = dynamic_cast<Engine::Sprite*>(resource))
		{
			auto* texture = sprite->GetTexture();
			result.Texture = texture != nullptr ? texture->GetRHITexture() : nullptr;

			const auto uv = sprite->GetUVTransform();
			if (!std::isfinite(uv.x) || !std::isfinite(uv.y) ||
				!std::isfinite(uv.z) || !std::isfinite(uv.w) || uv.z <= 0.0f || uv.w <= 0.0f)
				return {};

			result.UV0 = ImVec2(uv.x, uv.y);
			result.UV1 = ImVec2(uv.x + uv.z, uv.y + uv.w);
		}
		else if (dynamic_cast<Engine::MaterialInterface*>(resource) != nullptr ||
			dynamic_cast<Engine::Model*>(resource) != nullptr ||
			dynamic_cast<Engine::Mesh*>(resource) != nullptr)
		{
			const auto& path = resource->GetPath().empty() ? resource->GetKey() : resource->GetPath();
			if (!path.empty())
				result = GetResourcePickerThumbnail(Engine::PlatformPath::ResolveUri(path));
		}

		if (result.Texture != nullptr &&
			(result.Texture->GetDimension() != Engine::ETextureDimension::Texture2D ||
				result.Texture->GetArraySize() != 1))
			return {};

		return result;
	}
}
