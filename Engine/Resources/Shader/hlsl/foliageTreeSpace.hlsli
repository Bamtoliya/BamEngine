#ifndef BAM_FOLIAGE_TREE_SPACE_HLSLI
#define BAM_FOLIAGE_TREE_SPACE_HLSLI

cbuffer FoliageMeshDrawData : register(b0, space2)
{
    float3 graphObjectBoundsMin;
    float graphObjectBoundsPad0;
    float3 graphObjectBoundsMax;
    float graphObjectBoundsPad1;
    float4x4 foliagePartToModel;
    float4x4 foliageNormalToModel;
    float4 foliageModelShape;
};

#endif
