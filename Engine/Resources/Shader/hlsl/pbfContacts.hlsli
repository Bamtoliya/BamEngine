#ifndef PBF_CONTACTS_HLSLI
#define PBF_CONTACTS_HLSLI

// ActiveParticleFluidView.ContactOffsetBytes가 0이면 유효한 테이블이 없다.
// 헤더 xy는 사용 슬롯 수와 누락 건수다. 빈 슬롯이 섞여 있으므로 전체 용량을 순회한다.
uint PbfContactAddress(uint header, uint slot)
{
    return header + 16u + slot * 64u;
}

struct PbfSurfaceContact
{
    uint Owner;
    uint Count;
    float3 WorldPoint;
    float Radius;
    float3 WorldNormal;
    float VolumeSeconds;
    float3 RelativeTangent;
    float NormalImpulse;
};

// Finalize UAV 배리어 이후 같은 스텝에서 사용한다. 표면 이력은 이 버퍼를 소유하지 않는다.
bool LoadPbfSurfaceContact(RWByteAddressBuffer grid, uint header, uint slot, out PbfSurfaceContact contact)
{
    contact = (PbfSurfaceContact)0;
    if (header == 0u)
        return false;
    if (slot >= grid.Load(header + 8u))
        return false;

    uint addr = PbfContactAddress(header, slot);
    uint4 meta = grid.Load4(addr);
    if (meta.x == 0u || meta.z == 0u)
        return false;
    float4 pointRadius = asfloat(grid.Load4(addr + 16u));
    float4 normalDose = asfloat(grid.Load4(addr + 32u));
    uint4 motion = grid.Load4(addr + 48u);
    contact.Owner = meta.y;
    contact.Count = meta.z;
    contact.WorldPoint = pointRadius.xyz;
    contact.Radius = pointRadius.w;
    contact.WorldNormal = normalDose.xyz;
    contact.VolumeSeconds = normalDose.w * float(meta.z);
    contact.RelativeTangent = float3(asint(motion.xyz)) / (128.0f * float(meta.z));
    contact.NormalImpulse = float(meta.w) * asfloat(motion.w);
    return true;
}

#endif
