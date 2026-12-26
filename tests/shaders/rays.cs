RaytracingAccelerationStructure g_Scene : register(t0);
RWStructuredBuffer<float4> g_Output : register(u1);

RayDesc MakeRay(float3 origin, float3 direction)
{
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = direction;
    ray.TMin = 0.0f;
    ray.TMax = 100.0f;
    return ray;
}

void Trace(uint index, uint flags, float3 origin, float3 direction, uint mask)
{
    RayQuery<RAY_FLAG_NONE> query;
    query.TraceRayInline(g_Scene, flags, mask, MakeRay(origin, direction));
    while (query.Proceed())
    {
    }
    g_Output[index] = query.CommittedStatus() != COMMITTED_TRIANGLE_HIT ? -1.0f
        : float4(query.CommittedRayT(), query.CommittedInstanceID(), query.CommittedPrimitiveIndex(),
            query.CommittedTriangleFrontFace() ? 1.0f : 0.0f);
}

[numthreads(1, 1, 1)]
void main()
{
    uint index = 0;
    for (int x = 0; x < 2; ++x)
    {
        for (int side = -1; side <= 1; side += 2)
        {
            float3 origin = float3(x * 10.0f + 0.2f, 0.2f, side * 5.0f);
            float3 direction = float3(0.0f, 0.0f, -side);
            Trace(index++, RAY_FLAG_FORCE_OPAQUE, origin, direction, 0xff);
            Trace(index++, RAY_FLAG_CULL_BACK_FACING_TRIANGLES, origin, direction, 0xff);
            Trace(index++, RAY_FLAG_CULL_FRONT_FACING_TRIANGLES, origin, direction, 0xff);
            Trace(index++, RAY_FLAG_FORCE_OPAQUE, origin, direction, 0x2);
        }
    }
}
