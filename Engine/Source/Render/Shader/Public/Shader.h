#pragma once 

#include "AssetId.h"
#include "Resource.h"
#include "RHIShader.h"

STRUCT()
struct ENGINE_API ShaderBinaryHeader
{
	REFLECT_BODY()

	PROPERTY()
	EShaderType shaderType = { EShaderType::Unknown };
	PROPERTY()
	string entryPoint = { "main" };
	PROPERTY()
	wstring spirvPath = {};
	PROPERTY()
	wstring wgslPath = {};

	PROPERTY()
	uint32 numSamplers = { 0 };
	PROPERTY()
	uint32 numStorageTextures = { 0 };
	PROPERTY()
	uint32 numStorageBuffers = { 0 };
	PROPERTY()
	uint32 numUniformBuffers = { 0 };
};

struct ShaderDesc : public ResourceCreateDesc {
	EShaderType shaderType = { EShaderType::Unknown };
	string entryPoint = { "main" };
	wstring dxilPath = {};
	wstring spirvPath = {};
	wstring wgslPath = {};

	uint32 numSamplers = { 0 };
	uint32 numStorageTextures = { 0 };
	uint32 numStorageBuffers = { 0 };
	uint32 numUniformBuffers = { 0 };

	vector<ShaderResourceBindingInfo> uniformBuffers;
	vector<ShaderResourceBindingInfo> storageBuffers;
	vector<ShaderResourceBindingInfo> samplers;
	vector<ShaderResourceBindingInfo> storageTextures;
	vector<ShaderInterfaceVariableInfo> stageInputs;
	vector<ShaderInterfaceVariableInfo> stageOutputs;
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
	EResult UpdateBytecode(const vector<uint8>& newBytecode);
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
	bool PrepareFilePathRelocation(const vector<FilePathChange>& changes, vector<Utf8FilePathUpdate>&) override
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

	const vector<ShaderResourceBindingInfo>& GetUniformBuffers() const { return m_UniformBuffers; }
	const vector<ShaderResourceBindingInfo>& GetStorageBuffers() const { return m_StorageBuffers; }
	const vector<ShaderResourceBindingInfo>& GetSamplers() const { return m_Samplers; }
	const vector<ShaderResourceBindingInfo>& GetStorageTextures() const { return m_StorageTextures; }
	const vector<ShaderInterfaceVariableInfo>& GetStageInputs() const { return m_StageInputs; }
	const vector<ShaderInterfaceVariableInfo>& GetStageOutputs() const { return m_StageOutputs; }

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
	vector<ShaderBinaryPathIdentity> m_ShaderBinaryPathIdentities;
	vector<ShaderBinaryPathIdentity> m_PendingShaderBinaryPathIdentities;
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

	vector<ShaderResourceBindingInfo> m_UniformBuffers = {};
	vector<ShaderResourceBindingInfo> m_StorageBuffers = {};
	vector<ShaderResourceBindingInfo> m_Samplers = {};
	vector<ShaderResourceBindingInfo> m_StorageTextures = {};
	vector<ShaderInterfaceVariableInfo> m_StageInputs = {};
	vector<ShaderInterfaceVariableInfo> m_StageOutputs = {};

	bool m_IsGBufferVS = false;
	bool m_IsGBufferPS = false;
	bool m_IsDefaultPS = false;
	bool m_IsSkinningShader = false;

#pragma endregion

};
END