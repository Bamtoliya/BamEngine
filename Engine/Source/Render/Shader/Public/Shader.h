#pragma once 

#include "AssetId.h"
#include "Resource.h"
#include "RHIShader.h"
#include "Types.h"
#include <vector>

STRUCT()
struct ENGINE_API ShaderBinaryHeader
{
	REFLECT_BODY()

	PROPERTY()
	EShaderType shaderType = { EShaderType::Unknown };
	PROPERTY()
	Engine::string entryPoint = { "main" };
	PROPERTY()
	Engine::wstring spirvPath = {};
	PROPERTY()
	Engine::wstring wgslPath = {};

	PROPERTY()
	Engine::uint32 numSamplers = { 0 };
	PROPERTY()
	Engine::uint32 numStorageTextures = { 0 };
	PROPERTY()
	Engine::uint32 numStorageBuffers = { 0 };
	PROPERTY()
	Engine::uint32 numUniformBuffers = { 0 };
};

struct ShaderDesc : public ResourceCreateDesc {
	EShaderType shaderType = { EShaderType::Unknown };
	Engine::string entryPoint = { "main" };
	Engine::wstring dxilPath = {};
	Engine::wstring spirvPath = {};
	Engine::wstring wgslPath = {};

	Engine::uint32 numSamplers = { 0 };
	Engine::uint32 numStorageTextures = { 0 };
	Engine::uint32 numStorageBuffers = { 0 };
	Engine::uint32 numUniformBuffers = { 0 };

	std::vector<ShaderResourceBindingInfo> uniformBuffers;
	std::vector<ShaderResourceBindingInfo> storageBuffers;
	std::vector<ShaderResourceBindingInfo> samplers;
	std::vector<ShaderResourceBindingInfo> storageTextures;
	std::vector<ShaderInterfaceVariableInfo> stageInputs;
	std::vector<ShaderInterfaceVariableInfo> stageOutputs;
};

BEGIN(Engine)
CLASS()
class ENGINE_API Shader final : public Resource
{
	REFLECT_CLASS()
	DECLARE_RESOURCE(Shader)
	using DESC = ShaderDesc;
#pragma region Constructor&Destructor
private:
	Shader() : Resource(EResourceType::Shader) {}
	virtual ~Shader() = default;
	EResult Initialize(void* arg = nullptr) override;
public:
	static Shader* Create(void* arg = nullptr);
	virtual void Free() override;
#pragma endregion

#pragma region RHI
public:
	RHIShader* GetRHIShader() const { return m_RHIShader; }
	EResult UpdateBytecode(const std::vector<uint8>& newBytecode);
#pragma endregion


#pragma region Bind
public:
	EResult Bind(uint32 slot) override { return EResult::NotImplemented; }
#pragma endregion

#pragma region Getter
public:
	bool IsGBufferVS() const { return m_IsGBufferVS; }
	bool IsGBufferPS() const { return m_IsGBufferPS; }
	bool IsDefaultPS() const { return m_IsDefaultPS; }
	bool IsSkinningShader() const { return m_IsSkinningShader; }

	EShaderType GetShaderType() const { return m_ShaderType; }
	const string& GetEntryPoint() const { return m_EntryPoint; }
	const wstring& GetDxilPath() const { return m_DxilPath; }
	const wstring& GetSpirvPath() const { return m_SpirvPath; }
	const wstring& GetWgslPath() const { return m_WgslPath; }
#if BAM_EDITOR
	bool PrepareFilePathRelocation(const std::vector<FilePathChange>& changes, std::vector<Utf8FilePathUpdate>&) override
	{
		return !PlatformPath::IsFilePathAffected(m_DxilPath, changes) &&
			!PlatformPath::IsFilePathAffected(m_SpirvPath, changes) &&
			!PlatformPath::IsFilePathAffected(m_WgslPath, changes);
	}
#endif

	uint32 GetNumSamplers() const { return m_NumSamplers; }
	uint32 GetNumStorageTextures() const { return m_NumStorageTextures; }
	uint32 GetNumStorageBuffers() const { return m_NumStorageBuffers; }
	uint32 GetNumUniformBuffers() const { return m_NumUniformBuffers; }

	const std::vector<ShaderResourceBindingInfo>& GetUniformBuffers() const { return m_UniformBuffers; }
	const std::vector<ShaderResourceBindingInfo>& GetStorageBuffers() const { return m_StorageBuffers; }
	const std::vector<ShaderResourceBindingInfo>& GetSamplers() const { return m_Samplers; }
	const std::vector<ShaderResourceBindingInfo>& GetStorageTextures() const { return m_StorageTextures; }
	const std::vector<ShaderInterfaceVariableInfo>& GetStageInputs() const { return m_StageInputs; }
	const std::vector<ShaderInterfaceVariableInfo>& GetStageOutputs() const { return m_StageOutputs; }

	const ShaderResourceBindingInfo* FindUniformBuffer(uint32 set, uint32 binding) const;
	const ShaderResourceBindingInfo* FindUniformBuffer(const string& name) const;
	const ShaderResourceBindingInfo* FindStorageBuffer(uint32 set, uint32 binding) const;
	const ShaderResourceBindingInfo* FindStorageBuffer(const string& name) const;
	const ShaderResourceBindingInfo* FindSampler(uint32 set, uint32 binding) const;
	const ShaderResourceBindingInfo* FindSampler(const string& name) const;
	const ShaderResourceBindingInfo* FindStorageTexture(uint32 set, uint32 binding) const;
	const ShaderResourceBindingInfo* FindStorageTexture(const string& name) const;
	const ShaderInterfaceVariableInfo* FindStageInput(uint32 location) const;
	const ShaderInterfaceVariableInfo* FindStageInput(const string& name) const;
	const ShaderInterfaceVariableInfo* FindStageOutput(uint32 location) const;
	const ShaderInterfaceVariableInfo* FindStageOutput(const string& name) const;
	const ShaderResourceBindingInfo* FindResource(uint32 set, uint32 binding) const;
	const ShaderResourceBindingInfo* FindResource(uint32 location) const;
	const ShaderResourceBindingInfo* FindResource(const string& name) const;
	const ShaderReflectionInfo& GetReflection() const;
	RHIShaderDesc BuildRHIShaderDesc() const;
	[[nodiscard]] archive::ArchiveResult WriteArchive(archive::IArchive& ar) const override;
	[[nodiscard]] archive::ArchiveResult ReadArchive(const archive::IArchive& ar) override;
protected:
	void OnKeyChanged() noexcept override
	{
		UpdateKeyFlags();
	}
	EResult OnPostLoad() override;
#pragma endregion

#pragma region MyRegion
private:
	void ResolveLegacyBinaryPaths();
	void UpdateKeyFlags() noexcept;
#pragma endregion


#pragma region Member Variables
private:
	PROPERTY(READONLY)
	EShaderType m_ShaderType = { EShaderType::Unknown };
	PROPERTY(READONLY)
	wstring m_DxilPath = {};
	PROPERTY(READONLY)
	wstring m_SpirvPath = {};
	PROPERTY(READONLY)
	wstring m_WgslPath = {};
	struct ShaderBinaryPathIdentity
	{
		std::string FieldPath;
		wstring AssetPath;
		AssetId Id;
	};
	std::vector<ShaderBinaryPathIdentity> m_ShaderBinaryPathIdentities;
	std::vector<ShaderBinaryPathIdentity> m_PendingShaderBinaryPathIdentities;
	bool m_HasPendingShaderBinaryPathIdentities = false;
	PROPERTY()
	string m_EntryPoint = "main";

	PROPERTY()
	uint32 m_NumSamplers = 0;
	PROPERTY()
	uint32 m_NumStorageTextures = 0;
	PROPERTY()
	uint32 m_NumStorageBuffers = 0;
	PROPERTY()
	uint32 m_NumUniformBuffers = 0;

	PROPERTY(NOSERIALIZE)
	RHIShader* m_RHIShader = { nullptr };

	std::vector<ShaderResourceBindingInfo> m_UniformBuffers = {};
	std::vector<ShaderResourceBindingInfo> m_StorageBuffers = {};
	std::vector<ShaderResourceBindingInfo> m_Samplers = {};
	std::vector<ShaderResourceBindingInfo> m_StorageTextures = {};
	mutable bool m_ReflectionLoaded = false;
	mutable ShaderReflectionInfo m_Reflection = {};
	std::vector<ShaderInterfaceVariableInfo> m_StageInputs = {};
	std::vector<ShaderInterfaceVariableInfo> m_StageOutputs = {};

	bool m_IsGBufferVS = false;
	bool m_IsGBufferPS = false;
	bool m_IsDefaultPS = false;
	bool m_IsSkinningShader = false;

#pragma endregion

};
END
