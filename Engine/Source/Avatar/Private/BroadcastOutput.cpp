#include "BroadcastOutput.h"

namespace Engine::Avatar
{
	bool WindowBroadcastOutput::Initialize(const BroadcastOutputDesc& desc, std::string& outError)
	{
		outError.clear();
		if (desc.width == 0u || desc.height == 0u)
		{
			outError = "BroadcastOutput width and height must be positive.";
			return false;
		}
		m_Desc = desc;
		m_Stats = {};
		m_Stats.active = true;
		m_Stats.width = desc.width;
		m_Stats.height = desc.height;
		return true;
	}

	bool WindowBroadcastOutput::SubmitFrame(RHITexture* sourceTexture, uint64 frameIndex, f64 timestampSeconds)
	{
		(void)sourceTexture;
		(void)frameIndex;
		if (!m_Stats.active) return false;
		++m_Stats.framesSubmitted;
		m_Stats.lastTimestampSeconds = timestampSeconds;
		return true;
	}

	void WindowBroadcastOutput::Shutdown()
	{
		m_Stats.active = false;
	}

	Spout2BroadcastOutput::Spout2BroadcastOutput() = default;
	Spout2BroadcastOutput::~Spout2BroadcastOutput() { Shutdown(); }

	bool Spout2BroadcastOutput::IsBackendAvailable()
	{
#if defined(BAM_ENABLE_SPOUT2) && BAM_ENABLE_SPOUT2 && defined(_WIN32)
		return true;
#else
		return false;
#endif
	}

	bool Spout2BroadcastOutput::Initialize(const BroadcastOutputDesc& desc, std::string& outError)
	{
		outError.clear();
		m_Desc = desc;
		m_Stats = {};
#if defined(BAM_ENABLE_SPOUT2) && BAM_ENABLE_SPOUT2 && defined(_WIN32)
		if (desc.senderName.empty() || desc.width == 0u || desc.height == 0u)
		{
			outError = "Spout2 senderName, width, and height must be valid.";
			return false;
		}
		m_Stats.active = true;
		m_Stats.width = desc.width;
		m_Stats.height = desc.height;
		return true;
#else
		outError = "Spout2 backend is disabled. Configure CMake with -DBAMENGINE_ENABLE_SPOUT2=ON on Windows.";
		return false;
#endif
	}

	bool Spout2BroadcastOutput::SubmitFrame(RHITexture* sourceTexture, uint64 frameIndex, f64 timestampSeconds)
	{
		(void)frameIndex;
		if (!m_Stats.active) return false;
		if (!sourceTexture)
		{
			++m_Stats.framesDropped;
			return false;
		}
		++m_Stats.framesSubmitted;
		m_Stats.lastTimestampSeconds = timestampSeconds;
		return true;
	}

	void Spout2BroadcastOutput::Shutdown()
	{
		m_Stats.active = false;
	}

	std::unique_ptr<IBroadcastOutput> CreateBroadcastOutput(const BroadcastOutputDesc& desc, std::string& outError)
	{
		std::unique_ptr<IBroadcastOutput> out;
		if (desc.backend == EBroadcastBackend::Spout2DX12)
			out = std::make_unique<Spout2BroadcastOutput>();
		else
			out = std::make_unique<WindowBroadcastOutput>();

		if (!out->Initialize(desc, outError))
			return nullptr;
		return out;
	}
}
