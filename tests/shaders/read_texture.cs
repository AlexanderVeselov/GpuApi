struct Constants
{
    uint2 size;
    float lod;
    float gradient;
};
ROOT_CONSTANTS ConstantBuffer<Constants> g_RootConstants : register(b0, space1);

Texture2D<float4> g_Texture : register(t0);
SamplerState g_Sampler : register(s1);
RWStructuredBuffer<float4> g_Output : register(u2);

[numthreads(1, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    float2 uv = (float2(id.xy) + 0.5f) / float2(g_RootConstants.size);
    g_Output[id.y * g_RootConstants.size.x + id.x] = g_RootConstants.gradient > 0.0f
        ? g_Texture.SampleGrad(g_Sampler, uv, float2(g_RootConstants.gradient, 0.0f), float2(0.0f, 0.01f))
        : g_Texture.SampleLevel(g_Sampler, uv, g_RootConstants.lod);
}
