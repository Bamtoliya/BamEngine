#pragma once

#include "SpriteImporter.h"
#include "ResourceManager.h"
#include "Sprite.h"

using namespace Editor;

EResult SpriteImporter::Import(const filesystem::path& sourcePath, const filesystem::path& destDir, void* arg)
{
	wstring extension = sourcePath.extension().wstring();
	std::transform(extension.begin(), extension.end(), extension.begin(), ::towlower);

	if (extension != L".bamtex")
	{
		return EResult::InvalidArgument;
	}

	filesystem::path outputPath = destDir.empty() ? sourcePath.parent_path() : destDir;
	outputPath.replace_extension(L".bamsprite");

	SpriteCreateDesc desc;
	desc.texturePath = sourcePath.wstring();
	desc.Path = outputPath.wstring();
	desc.Key = outputPath.wstring();

	Engine::Sprite* sprite = Engine::Sprite::Create(&desc);
	if (!sprite) return EResult::Fail;

	EResult result = ResourceManager::Get().SaveToBinaryFile(sprite, outputPath.wstring());
	ResourceManager::DestroyUnregisteredResource(sprite); // 저장 후 임시 Sprite 객체 해제

	return result;
}