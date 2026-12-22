#include "BroadcastOutput.h"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <d3d11.h>
#include <d3d11on12.h>
#include <d3d12.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include "DirectX12RHI.h"
#include "DirectX12Texture.h"
#include "Renderer.h"
#include "RHI.h"
#include "RHITexture.h"
#endif

#include <algorithm>
#include <climits>
#include <cstring>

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
		(void)frameIndex;
		if (!m_Stats.active) return false;
		if (sourceTexture)
		{
			m_Stats.width = sourceTexture->GetWidth();
			m_Stats.height = sourceTexture->GetHeight();
		}
		++m_Stats.framesSubmitted;
		m_Stats.lastTimestampSeconds = timestampSeconds;
		return true;
	}

	void WindowBroadcastOutput::Shutdown()
	{
		m_Stats.active = false;
	}

#if defined(BAM_ENABLE_SPOUT2) && BAM_ENABLE_SPOUT2 && defined(_WIN32)
	namespace
	{
		// Spout 2.007 표준 SharedTextureInfo 바이너리 레이아웃 (280 바이트 고정, obs-spout2-plugin / SpoutDX / SpoutGL 호환)
		struct SpoutSharedTextureInfo
		{
			uint32 shareHandle = 0u;
			uint32 width = 0u;
			uint32 height = 0u;
			uint32 format = 0u; // DXGI_FORMAT
			uint32 usage = 0u;
			uint8 description[256] = {};
			uint32 partnerId = 0u;
		};
		static_assert(sizeof(SpoutSharedTextureInfo) == 280u, "SpoutSharedTextureInfo must match 280-byte Spout 2.007 ABI");

		constexpr uint32 kSpoutSenderNameLen = 256u;
		constexpr uint32 kDefaultMaxSpoutSenders = 64u;

		uint32 QuerySpoutMaxSenders()
		{
			HKEY hKey = nullptr;
			DWORD maxSenders = kDefaultMaxSpoutSenders;
			if (RegOpenKeyExA(HKEY_CURRENT_USER, "Software\\Leading Edge\\Spout", 0, KEY_READ, &hKey) == ERROR_SUCCESS)
			{
				DWORD type = REG_DWORD;
				DWORD value = 0;
				DWORD cb = sizeof(DWORD);
				if (RegQueryValueExA(hKey, "MaxSenders", nullptr, &type, reinterpret_cast<LPBYTE>(&value), &cb) == ERROR_SUCCESS &&
					type == REG_DWORD && value >= 1u && value <= 1024u)
				{
					maxSenders = value;
				}
				RegCloseKey(hKey);
			}
			return maxSenders;
		}

		DXGI_FORMAT ResolveShareableDxgiFormat(DXGI_FORMAT srcFmt)
		{
			switch (srcFmt)
			{
			case DXGI_FORMAT_R8G8B8A8_TYPELESS:
			case DXGI_FORMAT_R8G8B8A8_UNORM:
			case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
				return DXGI_FORMAT_R8G8B8A8_UNORM;
			case DXGI_FORMAT_B8G8R8A8_TYPELESS:
			case DXGI_FORMAT_B8G8R8A8_UNORM:
			case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
				return DXGI_FORMAT_B8G8R8A8_UNORM;
			case DXGI_FORMAT_R16G16B16A16_TYPELESS:
			case DXGI_FORMAT_R16G16B16A16_FLOAT:
				return DXGI_FORMAT_R16G16B16A16_FLOAT;
			case DXGI_FORMAT_R10G10B10A2_TYPELESS:
			case DXGI_FORMAT_R10G10B10A2_UNORM:
				return DXGI_FORMAT_R10G10B10A2_UNORM;
			default:
				return DXGI_FORMAT_R8G8B8A8_UNORM;
			}
		}

		uint32 HandleToSpoutUint32(HANDLE h)
		{
			// Windows 커널/DXGI 레거시 공유 핸들은 하위 32비트에 유효하며 Spout2 ABI는 uint32_t로 저장한다.
			return static_cast<uint32>(reinterpret_cast< uintptr_t >(h) & 0xFFFFFFFFu);
		}
	}
#endif

	struct Spout2BroadcastOutput::Impl
	{
#if defined(BAM_ENABLE_SPOUT2) && BAM_ENABLE_SPOUT2 && defined(_WIN32)
		Microsoft::WRL::ComPtr<ID3D12Device> d3d12Device;
		Microsoft::WRL::ComPtr<ID3D12CommandQueue> d3d12Queue;
		Microsoft::WRL::ComPtr<ID3D11Device> d3d11Device;
		Microsoft::WRL::ComPtr<ID3D11DeviceContext> d3d11Context;
		Microsoft::WRL::ComPtr<ID3D11On12Device> d3d11On12Device;
		Microsoft::WRL::ComPtr<ID3D11Texture2D> sharedDx11Texture;
		Microsoft::WRL::ComPtr<ID3D11Resource> wrappedSrc11;

		ID3D12Resource* cachedSrc12 = nullptr;
		D3D12_RESOURCE_STATES cachedSrcState = D3D12_RESOURCE_STATE_COMMON;
		DXGI_FORMAT sharedFormat = DXGI_FORMAT_B8G8R8A8_UNORM;
		HANDLE sharedHandle = nullptr;

		HANDLE senderInfoMap = nullptr;
		void* senderInfoView = nullptr;
		HANDLE senderNamesMap = nullptr;
		HANDLE activeSenderMap = nullptr;
		HANDLE accessMutex = nullptr;
		HANDLE frameSemaphore = nullptr;
		std::string registeredName;

		bool ResolveOrInitD3D11On12(void* explicitDev12, void* explicitQueue12, std::string& outError)
		{
			if (d3d11On12Device && d3d11Device && d3d11Context)
				return true;

			ID3D12Device* rawDev12 = static_cast<ID3D12Device*>(explicitDev12);
			ID3D12CommandQueue* rawQueue12 = static_cast<ID3D12CommandQueue*>(explicitQueue12);
			if ((!rawDev12 || !rawQueue12) && Renderer::IsCreated() && Renderer::Get().GetRHIType() == ERHIType::DirectX12)
			{
				if (auto* dx12Rhi = dynamic_cast<DirectX12RHI*>(Renderer::Get().GetRHI()))
				{
					if (!rawDev12) rawDev12 = static_cast<ID3D12Device*>(dx12Rhi->GetNativeRHI());
					if (!rawQueue12) rawQueue12 = dx12Rhi->GetCommandQueue();
				}
			}

			if (!rawDev12 || !rawQueue12)
			{
				outError = "Spout2DX12 requires an active DirectX 12 device and command queue.";
				return false;
			}

			d3d12Device = rawDev12;
			d3d12Queue = rawQueue12;

			IUnknown* queues[] = { rawQueue12 };
			D3D_FEATURE_LEVEL featureLevels[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0 };
			const HRESULT hr = D3D11On12CreateDevice(
				rawDev12,
				D3D11_CREATE_DEVICE_BGRA_SUPPORT,
				featureLevels,
				static_cast<UINT>(_countof(featureLevels)),
				queues,
				1u,
				0u,
				&d3d11Device,
				&d3d11Context,
				nullptr);
			if (FAILED(hr) || !d3d11Device || !d3d11Context)
			{
				outError = "D3D11On12CreateDevice failed for Spout2DX12 interop.";
				return false;
			}
			if (FAILED(d3d11Device.As(&d3d11On12Device)) || !d3d11On12Device)
			{
				outError = "Failed to query ID3D11On12Device interface.";
				return false;
			}
			return true;
		}

		bool EnsureSharedTextureAndIpc(const std::string& senderName, uint32 width, uint32 height, DXGI_FORMAT format, std::string& outError)
		{
			if (width == 0u || height == 0u || senderName.empty())
			{
				outError = "Invalid Spout2 sender dimensions or empty name.";
				return false;
			}

			const DXGI_FORMAT targetFmt = ResolveShareableDxgiFormat(format);
			bool needNewTexture = !sharedDx11Texture || (sharedFormat != targetFmt);
			if (!needNewTexture)
			{
				D3D11_TEXTURE2D_DESC curDesc{};
				sharedDx11Texture->GetDesc(&curDesc);
				if (curDesc.Width != width || curDesc.Height != height)
					needNewTexture = true;
			}

			if (needNewTexture)
			{
				sharedDx11Texture.Reset();
				sharedHandle = nullptr;

				D3D11_TEXTURE2D_DESC texDesc{};
				texDesc.Width = width;
				texDesc.Height = height;
				texDesc.MipLevels = 1u;
				texDesc.ArraySize = 1u;
				texDesc.Format = targetFmt;
				texDesc.SampleDesc.Count = 1u;
				texDesc.SampleDesc.Quality = 0u;
				texDesc.Usage = D3D11_USAGE_DEFAULT;
				texDesc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
				texDesc.MiscFlags = D3D11_RESOURCE_MISC_SHARED;

				if (FAILED(d3d11Device->CreateTexture2D(&texDesc, nullptr, &sharedDx11Texture)) || !sharedDx11Texture)
				{
					outError = "Failed to create D3D11_RESOURCE_MISC_SHARED texture for Spout2.";
					return false;
				}

				Microsoft::WRL::ComPtr<IDXGIResource> dxgiRes;
				if (FAILED(sharedDx11Texture.As(&dxgiRes)) || FAILED(dxgiRes->GetSharedHandle(&sharedHandle)) || !sharedHandle)
				{
					outError = "IDXGIResource::GetSharedHandle failed for Spout2 shared texture.";
					sharedDx11Texture.Reset();
					return false;
				}
				sharedFormat = targetFmt;
			}

			if (!accessMutex)
			{
				const std::string mutexName = senderName + "_SpoutAccessMutex";
				accessMutex = CreateMutexA(nullptr, FALSE, mutexName.c_str());
			}
			if (!frameSemaphore)
			{
				const std::string semName = senderName + "_Count_Semaphore";
				frameSemaphore = CreateSemaphoreA(nullptr, 0, LONG_MAX, semName.c_str());
			}

			// 1. 개별 송신자 280바이트 SharedTextureInfo 공유 메모리 기록
			if (!senderInfoMap)
			{
				senderInfoMap = CreateFileMappingA(
					INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
					static_cast<DWORD>(sizeof(SpoutSharedTextureInfo)), senderName.c_str());
				if (!senderInfoMap)
				{
					outError = "CreateFileMappingA failed for Spout2 sender info.";
					return false;
				}
				senderInfoView = MapViewOfFile(senderInfoMap, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(SpoutSharedTextureInfo));
				if (!senderInfoView)
				{
					outError = "MapViewOfFile failed for Spout2 sender info.";
					return false;
				}
			}

			SpoutSharedTextureInfo info{};
			info.shareHandle = HandleToSpoutUint32(sharedHandle);
			info.width = width;
			info.height = height;
			info.format = static_cast<uint32>(sharedFormat);
			info.usage = 0u;
			info.partnerId = 0u;
			char exePath[MAX_PATH] = {};
			if (GetModuleFileNameA(nullptr, exePath, MAX_PATH) > 0)
				std::strncpy(reinterpret_cast<char*>(info.description), exePath, sizeof(info.description) - 1u);
			else
				std::strncpy(reinterpret_cast<char*>(info.description), "BamEngine Spout2DX12", sizeof(info.description) - 1u);
			std::memcpy(senderInfoView, &info, sizeof(SpoutSharedTextureInfo));

			// 2. 전역 "SpoutSenderNames" 및 "ActiveSenderName" 레지스트리 등록 (프로세스 수명 동안 핸들 유지)
			if (registeredName != senderName)
			{
				RegisterSenderInGlobalMap(senderName);
				registeredName = senderName;
			}
			return true;
		}

		void RegisterSenderInGlobalMap(const std::string& senderName)
		{
			const uint32 maxSenders = QuerySpoutMaxSenders();
			const DWORD mapBytes = maxSenders * kSpoutSenderNameLen;

			HANDLE namesMutex = CreateMutexA(nullptr, FALSE, "SpoutSenderNames_mutex");
			if (namesMutex) WaitForSingleObject(namesMutex, 100);

			if (!senderNamesMap)
				senderNamesMap = CreateFileMappingA(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, mapBytes, "SpoutSenderNames");
			if (senderNamesMap)
			{
				if (char* buf = static_cast<char*>(MapViewOfFile(senderNamesMap, FILE_MAP_ALL_ACCESS, 0, 0, mapBytes)))
				{
					bool exists = false;
					int emptySlot = -1;
					for (uint32 i = 0u; i < maxSenders; ++i)
					{
						char* slot = buf + (static_cast<std::size_t>(i) * kSpoutSenderNameLen);
						if (slot[0] == '\0')
						{
							if (emptySlot < 0) emptySlot = static_cast<int>(i);
							break;
						}
						if (std::strncmp(slot, senderName.c_str(), kSpoutSenderNameLen - 1u) == 0)
						{
							exists = true;
							break;
						}
					}
					if (!exists && emptySlot >= 0)
					{
						char* slot = buf + (static_cast<std::size_t>(emptySlot) * kSpoutSenderNameLen);
						std::memset(slot, 0, kSpoutSenderNameLen);
						std::strncpy(slot, senderName.c_str(), kSpoutSenderNameLen - 1u);
						if (static_cast<uint32>(emptySlot + 1) < maxSenders)
							buf[static_cast<std::size_t>(emptySlot + 1) * kSpoutSenderNameLen] = '\0';
					}
					UnmapViewOfFile(buf);
				}
			}

			if (namesMutex)
			{
				ReleaseMutex(namesMutex);
				CloseHandle(namesMutex);
			}

			HANDLE activeMutex = CreateMutexA(nullptr, FALSE, "ActiveSenderName_mutex");
			if (activeMutex) WaitForSingleObject(activeMutex, 100);
			if (!activeSenderMap)
				activeSenderMap = CreateFileMappingA(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, kSpoutSenderNameLen, "ActiveSenderName");
			if (activeSenderMap)
			{
				if (char* activeBuf = static_cast<char*>(MapViewOfFile(activeSenderMap, FILE_MAP_ALL_ACCESS, 0, 0, kSpoutSenderNameLen)))
				{
					if (activeBuf[0] == '\0')
					{
						std::memset(activeBuf, 0, kSpoutSenderNameLen);
						std::strncpy(activeBuf, senderName.c_str(), kSpoutSenderNameLen - 1u);
					}
					UnmapViewOfFile(activeBuf);
				}
			}
			if (activeMutex)
			{
				ReleaseMutex(activeMutex);
				CloseHandle(activeMutex);
			}
		}

		void UnregisterSenderFromGlobalMap()
		{
			if (registeredName.empty()) return;

			const uint32 maxSenders = QuerySpoutMaxSenders();
			const DWORD mapBytes = maxSenders * kSpoutSenderNameLen;

			HANDLE namesMutex = CreateMutexA(nullptr, FALSE, "SpoutSenderNames_mutex");
			if (namesMutex) WaitForSingleObject(namesMutex, 100);

			if (senderNamesMap)
			{
				if (char* buf = static_cast<char*>(MapViewOfFile(senderNamesMap, FILE_MAP_ALL_ACCESS, 0, 0, mapBytes)))
				{
					std::vector<std::string> remaining;
					for (uint32 i = 0u; i < maxSenders; ++i)
					{
						const char* slot = buf + (static_cast<std::size_t>(i) * kSpoutSenderNameLen);
						if (slot[0] == '\0') break;
						if (std::strncmp(slot, registeredName.c_str(), kSpoutSenderNameLen - 1u) != 0)
							remaining.emplace_back(slot);
					}
					std::memset(buf, 0, mapBytes);
					for (std::size_t i = 0u; i < remaining.size() && i < maxSenders; ++i)
						std::strncpy(buf + (i * kSpoutSenderNameLen), remaining[i].c_str(), kSpoutSenderNameLen - 1u);
					UnmapViewOfFile(buf);
				}
			}

			if (namesMutex)
			{
				ReleaseMutex(namesMutex);
				CloseHandle(namesMutex);
			}

			HANDLE activeMutex = CreateMutexA(nullptr, FALSE, "ActiveSenderName_mutex");
			if (activeMutex) WaitForSingleObject(activeMutex, 100);
			if (activeSenderMap)
			{
				if (char* activeBuf = static_cast<char*>(MapViewOfFile(activeSenderMap, FILE_MAP_ALL_ACCESS, 0, 0, kSpoutSenderNameLen)))
				{
					if (std::strncmp(activeBuf, registeredName.c_str(), kSpoutSenderNameLen - 1u) == 0)
						std::memset(activeBuf, 0, kSpoutSenderNameLen);
					UnmapViewOfFile(activeBuf);
				}
			}
			if (activeMutex)
			{
				ReleaseMutex(activeMutex);
				CloseHandle(activeMutex);
			}

			registeredName.clear();
		}

		void Cleanup()
		{
			UnregisterSenderFromGlobalMap();

			if (senderInfoView) { UnmapViewOfFile(senderInfoView); senderInfoView = nullptr; }
			if (senderInfoMap) { CloseHandle(senderInfoMap); senderInfoMap = nullptr; }
			if (senderNamesMap) { CloseHandle(senderNamesMap); senderNamesMap = nullptr; }
			if (activeSenderMap) { CloseHandle(activeSenderMap); activeSenderMap = nullptr; }
			if (frameSemaphore) { CloseHandle(frameSemaphore); frameSemaphore = nullptr; }
			if (accessMutex) { CloseHandle(accessMutex); accessMutex = nullptr; }

			wrappedSrc11.Reset();
			sharedDx11Texture.Reset();
			if (d3d11Context) d3d11Context->Flush();
			d3d11On12Device.Reset();
			d3d11Context.Reset();
			d3d11Device.Reset();
			d3d12Queue.Reset();
			d3d12Device.Reset();
			cachedSrc12 = nullptr;
			cachedSrcState = D3D12_RESOURCE_STATE_COMMON;
			sharedHandle = nullptr;
		}
#endif
	};

	Spout2BroadcastOutput::Spout2BroadcastOutput()
		: m_Impl(std::make_unique<Impl>())
	{
	}

	Spout2BroadcastOutput::~Spout2BroadcastOutput()
	{
		Shutdown();
	}

	bool Spout2BroadcastOutput::IsBackendAvailable()
	{
#if defined(BAM_ENABLE_SPOUT2) && BAM_ENABLE_SPOUT2 && defined(_WIN32)
		return true;
#else
		return false;
#endif
	}

	void* Spout2BroadcastOutput::GetSharedTextureHandle() const
	{
#if defined(BAM_ENABLE_SPOUT2) && BAM_ENABLE_SPOUT2 && defined(_WIN32)
		return m_Impl ? m_Impl->sharedHandle : nullptr;
#else
		return nullptr;
#endif
	}

	bool Spout2BroadcastOutput::Initialize(const BroadcastOutputDesc& desc, std::string& outError)
	{
		Shutdown();
		outError.clear();
		m_Desc = desc;
		m_Stats = {};
#if defined(BAM_ENABLE_SPOUT2) && BAM_ENABLE_SPOUT2 && defined(_WIN32)
		if (desc.senderName.empty() || desc.senderName.size() >= 256u || desc.width == 0u || desc.height == 0u)
		{
			outError = "Spout2 senderName (1..255 chars), width, and height must be valid.";
			return false;
		}

		// 디바이스가 이미 생성되어 있거나 명시적으로 주입되었으면 즉시 공유 텍스처와 Spout2 공유 메모리를 연다.
		if (desc.nativeD3D12Device || Renderer::IsCreated())
		{
			if (!m_Impl->ResolveOrInitD3D11On12(desc.nativeD3D12Device, desc.nativeD3D12CommandQueue, outError))
				return false;
			if (!m_Impl->EnsureSharedTextureAndIpc(desc.senderName, desc.width, desc.height, DXGI_FORMAT_R8G8B8A8_UNORM, outError))
			{
				m_Impl->Cleanup();
				return false;
			}
			m_Stats.dxgiFormat = static_cast<uint32>(m_Impl->sharedFormat);
			m_Stats.sharedHandleValue = HandleToSpoutUint32(m_Impl->sharedHandle);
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

	bool Spout2BroadcastOutput::SubmitNativeD3D12Resource(void* d3d12Resource, uint32 resourceState, uint64 frameIndex, f64 timestampSeconds)
	{
		(void)frameIndex;
		if (!m_Stats.active || !m_Impl)
			return false;
#if defined(BAM_ENABLE_SPOUT2) && BAM_ENABLE_SPOUT2 && defined(_WIN32)
		auto* srcRes = static_cast<ID3D12Resource*>(d3d12Resource);
		if (!srcRes)
		{
			++m_Stats.framesDropped;
			return false;
		}

		std::string err;
		if (!m_Impl->ResolveOrInitD3D11On12(m_Desc.nativeD3D12Device, m_Desc.nativeD3D12CommandQueue, err))
		{
			++m_Stats.framesDropped;
			return false;
		}

		const D3D12_RESOURCE_DESC srcDesc = srcRes->GetDesc();
		if (srcDesc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D || srcDesc.Width == 0u || srcDesc.Height == 0u)
		{
			++m_Stats.framesDropped;
			return false;
		}

		const uint32 w = static_cast<uint32>(srcDesc.Width);
		const uint32 h = static_cast<uint32>(srcDesc.Height);
		if (!m_Impl->EnsureSharedTextureAndIpc(m_Desc.senderName, w, h, srcDesc.Format, err))
		{
			++m_Stats.framesDropped;
			return false;
		}

		const auto dx12State = static_cast<D3D12_RESOURCE_STATES>(resourceState);
		if (!m_Impl->wrappedSrc11 || m_Impl->cachedSrc12 != srcRes || m_Impl->cachedSrcState != dx12State)
		{
			m_Impl->wrappedSrc11.Reset();
			D3D11_RESOURCE_FLAGS flags11{};
			if (FAILED(m_Impl->d3d11On12Device->CreateWrappedResource(
				srcRes, &flags11, dx12State, dx12State, IID_PPV_ARGS(&m_Impl->wrappedSrc11))) || !m_Impl->wrappedSrc11)
			{
				++m_Stats.framesDropped;
				return false;
			}
			m_Impl->cachedSrc12 = srcRes;
			m_Impl->cachedSrcState = dx12State;
		}

		bool locked = false;
		if (m_Impl->accessMutex)
		{
			const DWORD waitRes = WaitForSingleObject(m_Impl->accessMutex, 16u);
			locked = (waitRes == WAIT_OBJECT_0 || waitRes == WAIT_ABANDONED);
			if (!locked)
			{
				// 수신기가 뮤텍스를 길게 잡고 있으면 메인 렌더링을 블로킹하지 않고 프레임을 드롭한다.
				++m_Stats.framesDropped;
				return false;
			}
		}

		ID3D11Resource* wrappedArr[] = { m_Impl->wrappedSrc11.Get() };
		m_Impl->d3d11On12Device->AcquireWrappedResources(wrappedArr, 1u);
		m_Impl->d3d11Context->CopyResource(m_Impl->sharedDx11Texture.Get(), m_Impl->wrappedSrc11.Get());
		m_Impl->d3d11On12Device->ReleaseWrappedResources(wrappedArr, 1u);
		m_Impl->d3d11Context->Flush();

		if (locked && m_Impl->accessMutex)
			ReleaseMutex(m_Impl->accessMutex);
		if (m_Impl->frameSemaphore)
			ReleaseSemaphore(m_Impl->frameSemaphore, 1, nullptr);

		m_Stats.width = w;
		m_Stats.height = h;
		m_Stats.dxgiFormat = static_cast<uint32>(m_Impl->sharedFormat);
		m_Stats.sharedHandleValue = HandleToSpoutUint32(m_Impl->sharedHandle);
		++m_Stats.framesSubmitted;
		m_Stats.lastTimestampSeconds = timestampSeconds;
		return true;
#else
		(void)d3d12Resource;
		(void)resourceState;
		(void)timestampSeconds;
		++m_Stats.framesDropped;
		return false;
#endif
	}

	bool Spout2BroadcastOutput::SubmitFrame(RHITexture* sourceTexture, uint64 frameIndex, f64 timestampSeconds)
	{
		if (!m_Stats.active) return false;
		if (!sourceTexture)
		{
			++m_Stats.framesDropped;
			return false;
		}
#if defined(BAM_ENABLE_SPOUT2) && BAM_ENABLE_SPOUT2 && defined(_WIN32)
		auto* dxTex = dynamic_cast<DirectX12Texture*>(sourceTexture);
		if (!dxTex || (Renderer::IsCreated() && Renderer::Get().GetRHIType() != ERHIType::DirectX12))
		{
			++m_Stats.framesDropped;
			return false;
		}
		return SubmitNativeD3D12Resource(
			dxTex->GetNativeHandle(),
			static_cast<uint32>(dxTex->GetCurrentState()),
			frameIndex,
			timestampSeconds);
#else
		(void)frameIndex;
		(void)timestampSeconds;
		++m_Stats.framesDropped;
		return false;
#endif
	}

	void Spout2BroadcastOutput::Shutdown()
	{
#if defined(BAM_ENABLE_SPOUT2) && BAM_ENABLE_SPOUT2 && defined(_WIN32)
		if (m_Impl)
			m_Impl->Cleanup();
#endif
		m_Stats.active = false;
		m_Stats.sharedHandleValue = 0u;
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
