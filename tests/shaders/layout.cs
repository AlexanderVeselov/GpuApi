// Root constants, a constant buffer and structured buffers with DirectX packing, and reads out of bounds.
struct Constants
{
    float scale;
    uint offset;
};
ROOT_CONSTANTS ConstantBuffer<Constants> g_RootConstants : register(b0, space1);

cbuffer Params : register(b0)
{
    float3 g_Bias;
    float g_Factor;
    float2 g_Pair;
    uint g_Count;
};

struct Item
{
    float3 position;
    float2 uv;
};
StructuredBuffer<Item> g_Items : register(t1);
RWStructuredBuffer<float4> g_Output : register(u2);

[numthreads(1, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    // The last group reads past the end of the buffer, which returns zeros.
    Item item = g_Items[id.x + g_RootConstants.offset];
    g_Output[id.x * 2] = float4(item.position * g_RootConstants.scale + g_Bias, item.uv.x);
    g_Output[id.x * 2 + 1] = float4(item.uv.y * g_Factor, g_Pair, float(g_Count));
}
