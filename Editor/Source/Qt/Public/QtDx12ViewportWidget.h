#pragma once

#ifdef BAM_ENABLE_QT_EDITOR

#include <QWidget>
#include <QPoint>
#include <QSet>
#include <QString>
#include <cstdint>
#include <functional>

class QTimer;

namespace Engine
{
    class RHI;
}

namespace Editor
{
    struct QtViewportStats
    {
        bool RendererActive = false;
        std::uint32_t PixelWidth = 0;
        std::uint32_t PixelHeight = 0;
        double DpiScale = 1.0;
        double Fps = 0.0;
        float CameraYawDeg = 0.0f;
        float CameraPitchDeg = 0.0f;
        bool RightMouseCaptured = false;
        QString ActiveKeys;
        QString StatusNote;
    };

    // Q1 스파이크용 네이티브 Win32 자식 HWND DX12 뷰포트 위젯 (AUTOMOC OFF / Q_OBJECT 미사용)
    class QtDx12ViewportWidget final : public QWidget
    {
    public:
        using StatsCallback = std::function<void(const QtViewportStats&)>;
        using FrameTickCallback = std::function<void(float)>;

        explicit QtDx12ViewportWidget(QWidget* parent = nullptr);
        ~QtDx12ViewportWidget() override;

        void SetStatsCallback(StatsCallback callback);
        void SetFrameTickCallback(FrameTickCallback callback);
        void ResetCamera();
        void FocusCamera();
        bool EnsureRendererInitialized();
        void ShutdownRenderer();
        [[nodiscard]] bool IsRendererActive() const noexcept { return m_RendererInitialized; }

        QPaintEngine* paintEngine() const override { return nullptr; }

    protected:
        void showEvent(QShowEvent* event) override;
        void resizeEvent(QResizeEvent* event) override;
        void paintEvent(QPaintEvent* event) override;
        void mousePressEvent(QMouseEvent* event) override;
        void mouseMoveEvent(QMouseEvent* event) override;
        void mouseReleaseEvent(QMouseEvent* event) override;
        void keyPressEvent(QKeyEvent* event) override;
        void keyReleaseEvent(QKeyEvent* event) override;
        void focusOutEvent(QFocusEvent* event) override;

    private:
        void RenderFrame();
        void SyncSwapChainSize();
        void EmitStats();
        QString FormatActiveKeys() const;
        void ComputePixelSize(std::uint32_t& outWidth, std::uint32_t& outHeight) const;

    private:
        QTimer* m_FrameTimer = nullptr;
        bool m_RendererInitialized = false;
        bool m_RendererFailed = false;
        std::uint32_t m_LastPixelWidth = 0;
        std::uint32_t m_LastPixelHeight = 0;
        std::uint32_t m_PendingPixelWidth = 0;
        std::uint32_t m_PendingPixelHeight = 0;
        bool m_ResizePending = false;

        bool m_RightMouseCaptured = false;
        QPoint m_LastMousePos;
        float m_CameraYawDeg = 0.0f;
        float m_CameraPitchDeg = 0.0f;
        float m_ElapsedSeconds = 0.0f;

        std::uint64_t m_FrameCount = 0;
        double m_FpsAccumulatorSec = 0.0;
        double m_CurrentFps = 0.0;
        std::int64_t m_LastTickMs = 0;

        QSet<int> m_PressedKeys;
        QString m_StatusNote;
        StatsCallback m_StatsCallback;
        FrameTickCallback m_FrameTickCallback;
    };
}

#endif // BAM_ENABLE_QT_EDITOR
