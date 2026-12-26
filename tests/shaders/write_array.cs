IMAGE_FORMAT("rgba8") RWTexture2DArray<float4> g_Image : register(u0);

[numthreads(4, 4, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    g_Image[id] = float4(float2(id.xy) / 4.0f, float(id.z) / 8.0f, 1.0f);
}
