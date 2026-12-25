// Stage 4 Step 1 (Q6-A): Visibility Buffer Pixel Shader writing 32-bit packed [valid|instance|meshlet|tri] ID.
struct PS_INPUT
{
    float4 Position : SV_POSITION;
    nointerpolation uint PackedVisId : TEXCOORD0;
};

uint main(PS_INPUT input) : SV_TARGET0
{
    return input.PackedVisId;
}
