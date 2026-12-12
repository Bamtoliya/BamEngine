#pragma once

#include <functional>
#include <utility>

namespace Editor::Detail
{
    // Draw에서 기록한 결과는 다음 Update에서 한 번만 전달한다.
    class SceneLoadCompletion
    {
    public:
        bool IsPending() const { return static_cast<bool>(m_Callback); }

        void Defer(std::function<void(bool)> callback, bool opened)
        {
            m_Callback = std::move(callback);
            m_Opened = opened;
        }

        void Dispatch()
        {
            if (!m_Callback)
                return;
            auto callback = std::exchange(m_Callback, nullptr);
            callback(m_Opened);
        }

        void Reset() { m_Callback = {}; }

    private:
        std::function<void(bool)> m_Callback;
        bool m_Opened = false;
    };
}
