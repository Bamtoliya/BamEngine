#pragma once

#include "EditorPanelPluginApi.h"
#include "PluginModule.h"
#include <memory>

namespace Editor
{
    class PluginLifecycleSession final
    {
    public:
        static bool Replace(std::shared_ptr<PluginLifecycleSession>& current, PluginModule& candidate,
            const PluginLifecycleApiV1& api)
        {
            auto next = std::make_shared<PluginLifecycleSession>();
            if (api.Startup && !api.Startup())
                return false;

            next->m_Module.Swap(candidate);
            next->m_Shutdown = api.Shutdown;
            current.swap(next);
            return true;
        }

        ~PluginLifecycleSession()
        {
            // The callback belongs to the DLL held by m_Module.
            if (m_Shutdown)
                m_Shutdown();
        }

    private:
        PluginModule m_Module;
        void (*m_Shutdown)() = nullptr;
    };
}
