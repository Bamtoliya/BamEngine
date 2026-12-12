#pragma once

#include "ResourceReference.h"
#include <string>
#include <vector>

namespace Editor
{
	class MissingResourceRecovery final
	{
	public:
		void Show(const std::string& sceneName, std::vector<Engine::MissingResourceEntry>&& entries);
		void Clear();
		bool HasEntries() const { return !m_Items.empty(); }
		std::size_t UnresolvedCount() const;
		bool Open();
		void Draw();

	private:
		struct Item
		{
			Engine::MissingResourceEntry Entry;
			bool Resolved = false;
		};
		std::vector<Item> m_Items;
		std::string m_SceneName;
		bool m_OpenRequested = false;
		bool m_IsOpen = false;
	};
}
