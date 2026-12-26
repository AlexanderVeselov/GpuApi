Texture2D<float4> g_Textures[64] : register(t0);
SamplerState g_Sampler : register(s0, space1);
RWStructuredBuffer<float4> g_Output : register(u0, space2);

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    g_Output[id.x] = g_Textures[NonUniformResourceIndex(63 - id.x)].SampleLevel(g_Sampler, 0.5f, 0.0f);
}
