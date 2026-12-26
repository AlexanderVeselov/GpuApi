TextureCube<float4> g_Texture : register(t0);
SamplerState g_Sampler : register(s1);
RWStructuredBuffer<float4> g_Output : register(u2);

[numthreads(6, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    float3 direction = float3(0.1f, 0.2f, 0.3f);
    direction[id.x / 2] = (id.x & 1) ? -1.0f : 1.0f;
    g_Output[id.x] = g_Texture.SampleLevel(g_Sampler, direction, 0.0f);
}
