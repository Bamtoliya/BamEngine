#pragma once

#include "RecoveryManager.h"
#include <archive/JsonArchive.h>
#include <sstream>

namespace Editor::RecoveryFiles
{
	// 정상 종료 시 실행 잠금과 아직 결정하지 않은 복구 후보를 구분한다.
	inline std::filesystem::path PendingMarker(const std::filesystem::path& lockPath)
	{
		return lockPath.parent_path() / "Recovery.pending";
	}

	inline bool ShouldCheck(const std::filesystem::path& lockPath)
	{
		std::error_code ec;
		return std::filesystem::exists(lockPath, ec) || std::filesystem::exists(PendingMarker(lockPath), ec);
	}

	inline std::error_code EndSession(const std::filesystem::path& lockPath, bool pending)
	{
		std::error_code ec;
		if (pending)
		{
			// 이동에 실패하면 기존 잠금을 남겨 다음 실행에서도 복구 후보를 찾는다.
			std::filesystem::rename(lockPath, PendingMarker(lockPath), ec);
			return ec;
		}

		std::filesystem::remove(PendingMarker(lockPath), ec);
		if (!ec)
			std::filesystem::remove(lockPath, ec);
		return ec;
	}

	// 기존 줄 단위 메타데이터 형식을 유지하고 씬 저장이 성공한 뒤에만 교체한다.
	inline bool Save(const archive::JsonArchive& writer, const RecoverySnapshotInfo& info,
		const std::filesystem::path& metadataPath)
	{
		if (!writer.SaveToFile(info.SnapshotFilePath))
			return false;

		std::ostringstream metadata;
		metadata << "{\n";
		metadata << "  \"SnapshotFilePath\": \"" << info.SnapshotFilePath.generic_string() << "\",\n";
		metadata << "  \"OriginalScenePath\": \"" << info.OriginalScenePath.generic_string() << "\",\n";
		metadata << "  \"SceneName\": \"" << info.SceneName << "\",\n";
		metadata << "  \"Timestamp\": \"" << info.Timestamp << "\",\n";
		metadata << "  \"SaveReason\": \"" << info.SaveReason << "\"\n";
		metadata << "}\n";
		return metadata.good() && archive::IArchive::SaveEncodedToFile(metadataPath, metadata.str());
	}
}
