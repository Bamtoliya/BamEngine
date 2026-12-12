#pragma once

#include "MissingResourceRecovery.h"
#include "SceneLoadCompletion.h"
#include <filesystem>
#include <functional>
#include <memory>

namespace Editor
{
	struct SceneLoadState;

	class EditorSceneLoader final
	{
	public:
		EditorSceneLoader();
		~EditorSceneLoader();

		bool Begin(const std::filesystem::path& path, std::function<void(bool)> onFinished = {});
		bool IsLoading() const { return m_SceneLoadState != nullptr || m_SceneCompletion.IsPending(); }
		void DispatchCompletion() { m_SceneCompletion.Dispatch(); }
		void Draw();
		void Shutdown();

		MissingResourceRecovery& Recovery() { return m_Recovery; }

	private:
		void UpdateSceneLoad();
		void FinalizeScene(SceneLoadState& state);
		void FailSceneLoad();
		void FinishSceneLoad(bool opened);
		void DrawSceneLoadingModal();

		std::unique_ptr<SceneLoadState> m_SceneLoadState;
		Detail::SceneLoadCompletion m_SceneCompletion;
		MissingResourceRecovery m_Recovery;
	};
}
