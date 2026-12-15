#ifdef BAM_ENABLE_QT_EDITOR

#include "QtDx12ViewportWidget.h"

#include "Renderer.h"
#include "RHI.h"

#include <QFocusEvent>
#include <QKeyEvent>
#include <QKeySequence>
#include <QMouseEvent>
#include <QResizeEvent>
#include <QShowEvent>
#include <QStringList>
#include <QTimer>

#include <algorithm>
#include <chrono>
#include <cmath>

namespace Editor
{
    namespace
    {
        std::int64_t NowMilliseconds()
        {
            const auto now = std::chrono::steady_clock::now().time_since_epoch();
            return std::chrono::duration_cast<std::chrono::milliseconds>(now).count();
        }
    }

    QtDx12ViewportWidget::QtDx12ViewportWidget(QWidget* parent)
        : QWidget(parent)
    {
        setAttribute(Qt::WA_NativeWindow, true);
        setAttribute(Qt::WA_PaintOnScreen, true);
        setAttribute(Qt::WA_NoSystemBackground, true);
        setAttribute(Qt::WA_OpaquePaintEvent, true);
        setFocusPolicy(Qt::StrongFocus);
        setMouseTracking(true);
        setMinimumSize(320, 200);

        m_FrameTimer = new QTimer(this);
        m_FrameTimer->setTimerType(Qt::PreciseTimer);
        m_FrameTimer->setInterval(16);
        QObject::connect(m_FrameTimer, &QTimer::timeout, this, [this]() { RenderFrame(); });
    }

    QtDx12ViewportWidget::~QtDx12ViewportWidget()
    {
        ShutdownRenderer();
    }

    void QtDx12ViewportWidget::SetStatsCallback(StatsCallback callback)
    {
        m_StatsCallback = std::move(callback);
        EmitStats();
    }

    void QtDx12ViewportWidget::SetFrameTickCallback(FrameTickCallback callback)
    {
        m_FrameTickCallback = std::move(callback);
    }

    void QtDx12ViewportWidget::ResetCamera()
    {
        m_CameraYawDeg = 0.0f;
        m_CameraPitchDeg = 0.0f;
        m_StatusNote = QStringLiteral("Camera reset via ShortcutManager.");
        EmitStats();
    }

    void QtDx12ViewportWidget::FocusCamera()
    {
        m_CameraYawDeg = 45.0f;
        m_CameraPitchDeg = -20.0f;
        m_StatusNote = QStringLiteral("Camera focused via ShortcutManager.");
        EmitStats();
    }

    void QtDx12ViewportWidget::ComputePixelSize(std::uint32_t& outWidth, std::uint32_t& outHeight) const
    {
        const double dpr = std::max(1.0, devicePixelRatioF());
        outWidth = static_cast<std::uint32_t>(std::max<long>(1L, std::lround(width() * dpr)));
        outHeight = static_cast<std::uint32_t>(std::max<long>(1L, std::lround(height() * dpr)));
    }

    bool QtDx12ViewportWidget::EnsureRendererInitialized()
    {
        if (m_RendererInitialized)
            return true;
        if (m_RendererFailed)
            return false;

        const WId nativeId = winId();
        if (nativeId == 0)
        {
            m_StatusNote = QStringLiteral("Native HWND not ready.");
            EmitStats();
            return false;
        }

        std::uint32_t pixelW = 0;
        std::uint32_t pixelH = 0;
        ComputePixelSize(pixelW, pixelH);

        RHIDesc rhiDesc{};
        rhiDesc.windowHandle = reinterpret_cast<void*>(nativeId);
        rhiDesc.width = pixelW;
        rhiDesc.height = pixelH;
        rhiDesc.isVSync = true;

        Engine::RendererDesc rendererDesc{};
        rendererDesc.rhiType = Engine::ERHIType::DirectX12;
        rendererDesc.rhiDesc = &rhiDesc;

        if (!Engine::Renderer::IsCreated())
        {
            if (Engine::Renderer::Create(&rendererDesc) == nullptr || Engine::Renderer::Get().GetRHI() == nullptr)
            {
                m_RendererFailed = true;
                m_StatusNote = QStringLiteral("DirectX12RHI initialization failed.");
                EmitStats();
                return false;
            }
        }

        m_RendererInitialized = true;
        m_LastPixelWidth = pixelW;
        m_LastPixelHeight = pixelH;
        m_PendingPixelWidth = pixelW;
        m_PendingPixelHeight = pixelH;
        m_ResizePending = false;
        m_LastTickMs = NowMilliseconds();
        m_StatusNote = QStringLiteral("DX12 SwapChain active on Qt child HWND");
        m_FrameTimer->start();
        EmitStats();
        return true;
    }

    void QtDx12ViewportWidget::ShutdownRenderer()
    {
        if (m_FrameTimer)
            m_FrameTimer->stop();

        if (m_RightMouseCaptured)
        {
            releaseMouse();
            unsetCursor();
            m_RightMouseCaptured = false;
        }

        if (m_RendererInitialized)
        {
            if (Engine::Renderer::IsCreated())
                Engine::Renderer::Destroy();
            m_RendererInitialized = false;
            m_StatusNote = QStringLiteral("DX12 Renderer shut down cleanly.");
            EmitStats();
        }
    }

    void QtDx12ViewportWidget::showEvent(QShowEvent* event)
    {
        QWidget::showEvent(event);
        EnsureRendererInitialized();
    }

    void QtDx12ViewportWidget::resizeEvent(QResizeEvent* event)
    {
        QWidget::resizeEvent(event);
        // 드래그 중 resizeEvent마다 동기 WaitForGPU+ResizeBuffers를 호출하면 UI 스레드가 밀리므로
        // 목표 크기만 기록하고 다음 프레임 경계에서 1회로 병합(coalesce) 처리한다.
        ComputePixelSize(m_PendingPixelWidth, m_PendingPixelHeight);
        m_ResizePending = (m_PendingPixelWidth != m_LastPixelWidth || m_PendingPixelHeight != m_LastPixelHeight);
    }

    void QtDx12ViewportWidget::paintEvent(QPaintEvent* /*event*/)
    {
        // QTimer 프레임 루프가 렌더링을 단일 주관하므로 paintEvent에서의 중복 Present 블로킹을 방지한다.
    }

    void QtDx12ViewportWidget::SyncSwapChainSize()
    {
        if (!m_RendererInitialized || !m_ResizePending || !Engine::Renderer::IsCreated())
            return;

        Engine::RHI* rhi = Engine::Renderer::Get().GetRHI();
        if (!rhi)
            return;

        m_ResizePending = false;
        const std::uint32_t pixelW = m_PendingPixelWidth;
        const std::uint32_t pixelH = m_PendingPixelHeight;
        if (pixelW == m_LastPixelWidth && pixelH == m_LastPixelHeight)
            return;

        if (rhi->Resize(pixelW, pixelH) == Engine::EResult::Success)
        {
            m_LastPixelWidth = pixelW;
            m_LastPixelHeight = pixelH;
            m_StatusNote = QStringLiteral("SwapChain resized cleanly.");
        }
        else
        {
            m_StatusNote = QStringLiteral("SwapChain resize failed.");
        }
        EmitStats();
    }

    void QtDx12ViewportWidget::RenderFrame()
    {
        if (!m_RendererInitialized || !Engine::Renderer::IsCreated())
            return;

        Engine::RHI* rhi = Engine::Renderer::Get().GetRHI();
        if (!rhi)
            return;

        const std::int64_t nowMs = NowMilliseconds();
        const double dt = m_LastTickMs > 0 ? std::clamp((nowMs - m_LastTickMs) * 0.001, 0.0001, 0.25) : 0.016;
        m_LastTickMs = nowMs;
        m_ElapsedSeconds += static_cast<float>(dt);

        if (m_FrameTickCallback)
            m_FrameTickCallback(static_cast<float>(dt));

        ++m_FrameCount;
        m_FpsAccumulatorSec += dt;
        if (m_FpsAccumulatorSec >= 0.25)
        {
            m_CurrentFps = static_cast<double>(m_FrameCount) / m_FpsAccumulatorSec;
            m_FrameCount = 0;
            m_FpsAccumulatorSec = 0.0;
            EmitStats();
        }

        SyncSwapChainSize();

        if (rhi->BeginFrame() != Engine::EResult::Success)
            return;

        Engine::RHITexture* backBuffer = rhi->GetBackBuffer();
        if (backBuffer)
        {
            Engine::RHI::RHIResourceBarrier rtBarrier{};
            rtBarrier.texture = backBuffer;
            rtBarrier.targetState = Engine::RHI::ERHIResourceState::RenderTarget;
            rhi->ResourceBarriers(&rtBarrier, 1);

            rhi->BindRenderTarget(backBuffer, nullptr);
            // Yaw/Pitch 및 시간 변화를 배경색에 반영해 60fps 렌더 루프와 카메라 입력 반응을 즉시 시각화한다.
            const float yawNorm = 0.5f + 0.5f * std::sin(m_CameraYawDeg * 0.01745329f + m_ElapsedSeconds * 0.6f);
            const float pitchNorm = std::clamp((m_CameraPitchDeg + 89.0f) / 178.0f, 0.0f, 1.0f);
            const Engine::vec4 clearColor(
                0.10f + 0.14f * yawNorm,
                0.14f + 0.16f * pitchNorm,
                0.22f + 0.18f * (1.0f - yawNorm),
                1.0f);
            rhi->ClearRenderTarget(backBuffer, clearColor);
        }

        rhi->EndFrame();
    }

    void QtDx12ViewportWidget::mousePressEvent(QMouseEvent* event)
    {
        setFocus(Qt::MouseFocusReason);
        if (event->button() == Qt::RightButton)
        {
            m_RightMouseCaptured = true;
            m_LastMousePos = event->globalPosition().toPoint();
            grabMouse(Qt::BlankCursor);
            EmitStats();
            event->accept();
            return;
        }
        QWidget::mousePressEvent(event);
    }

    void QtDx12ViewportWidget::mouseMoveEvent(QMouseEvent* event)
    {
        if (m_RightMouseCaptured)
        {
            const QPoint currentGlobal = event->globalPosition().toPoint();
            const QPoint delta = currentGlobal - m_LastMousePos;
            m_LastMousePos = currentGlobal;

            m_CameraYawDeg = std::fmod(m_CameraYawDeg + static_cast<float>(delta.x()) * 0.25f, 360.0f);
            m_CameraPitchDeg = std::clamp(m_CameraPitchDeg - static_cast<float>(delta.y()) * 0.25f, -89.0f, 89.0f);
            EmitStats();
            event->accept();
            return;
        }
        QWidget::mouseMoveEvent(event);
    }

    void QtDx12ViewportWidget::mouseReleaseEvent(QMouseEvent* event)
    {
        if (event->button() == Qt::RightButton && m_RightMouseCaptured)
        {
            m_RightMouseCaptured = false;
            releaseMouse();
            unsetCursor();
            EmitStats();
            event->accept();
            return;
        }
        QWidget::mouseReleaseEvent(event);
    }

    void QtDx12ViewportWidget::keyPressEvent(QKeyEvent* event)
    {
        if (!event->isAutoRepeat())
        {
            m_PressedKeys.insert(event->key());
            EmitStats();
        }
        event->accept();
    }

    void QtDx12ViewportWidget::keyReleaseEvent(QKeyEvent* event)
    {
        if (!event->isAutoRepeat())
        {
            m_PressedKeys.remove(event->key());
            EmitStats();
        }
        event->accept();
    }

    void QtDx12ViewportWidget::focusOutEvent(QFocusEvent* event)
    {
        m_PressedKeys.clear();
        if (m_RightMouseCaptured)
        {
            m_RightMouseCaptured = false;
            releaseMouse();
            unsetCursor();
        }
        EmitStats();
        QWidget::focusOutEvent(event);
    }

    QString QtDx12ViewportWidget::FormatActiveKeys() const
    {
        if (m_PressedKeys.isEmpty())
            return QStringLiteral("-");

        QStringList labels;
        for (const int key : m_PressedKeys)
        {
            const QKeySequence seq(key);
            const QString text = seq.toString(QKeySequence::NativeText);
            if (!text.isEmpty())
                labels.push_back(text);
        }
        labels.sort();
        return labels.isEmpty() ? QStringLiteral("-") : labels.join(QStringLiteral("+"));
    }

    void QtDx12ViewportWidget::EmitStats()
    {
        if (!m_StatsCallback)
            return;

        QtViewportStats stats;
        stats.RendererActive = m_RendererInitialized;
        stats.PixelWidth = m_LastPixelWidth;
        stats.PixelHeight = m_LastPixelHeight;
        stats.DpiScale = devicePixelRatioF();
        stats.Fps = m_CurrentFps;
        stats.CameraYawDeg = m_CameraYawDeg;
        stats.CameraPitchDeg = m_CameraPitchDeg;
        stats.RightMouseCaptured = m_RightMouseCaptured;
        stats.ActiveKeys = FormatActiveKeys();
        stats.StatusNote = m_StatusNote;
        m_StatsCallback(stats);
    }
}

#endif // BAM_ENABLE_QT_EDITOR
