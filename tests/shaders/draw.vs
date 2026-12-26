cbuffer Transform : register(b0)
{
    float4 g_OffsetScale;
};

struct Input
{
    float3 position : POSITION0;
    float4 color : COLOR0;
};

struct Output
{
    float4 position : SV_Position;
    float4 color : TEXCOORD0;
    float instance : TEXCOORD1;
};

Output main(Input input, uint instance_id : SV_InstanceID)
{
    Output output;
    float2 position = input.position.xy * g_OffsetScale.z + g_OffsetScale.xy + float2(0.5f * instance_id, 0.0f);
    float w = g_OffsetScale.w;
    output.position = float4(position * w, input.position.z * w, w);
    output.color = input.color;
    output.instance = float(instance_id);
    return output;
}
