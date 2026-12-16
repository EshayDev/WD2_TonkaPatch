#pragma once

namespace hooks::dlss {
    // Disrupt Viewport layout from 189.2. The depth buffer is reverse-Z. Moving
    // meshes write current minus previous UV, static geometry needs reprojection.
    constexpr char prepare_source[] = R"(
Texture2D<float4> scene : register(t0);
Texture2D<float> depth : register(t1);
Texture2D<float2> velocity : register(t2);
RWTexture2D<float4> colorOut : register(u0);
RWTexture2D<float> depthOut : register(u1);
RWTexture2D<float2> motionOut : register(u2);
cbuffer Viewport : register(b0) {
    float4 data[188];
};
cbuffer Temporal : register(b1) {
    float2 size;
};
[numthreads(8,8,1)]
void prepare(uint3 id : SV_DispatchThreadID) {
    uint2 p = id.xy;
    if (any(p >= size)) return;
    float d = depth[p];
    float2 uv = (p + .5) / size;
    float4 clip = float4(uv * float2(2,-2) + float2(-1,1), d, 1);
    float4 view = mul(float4x4(data[9],data[10],data[11],data[12]),clip);
    float4 world = float4(dot(data[17],view),dot(data[18],view),dot(data[19],view),view.w);
    float3 prev = float3(dot(data[20],world),dot(data[21],world),dot(data[23],world));
    float2 oldUV = prev.xy / max(prev.z, .0001) * float2(.5,-.5) + .5;
    float2 v = velocity[p];
    float2 motion = any(v != 0) ? -v : oldUV - uv;
    // The engine applies the same jitter to the current and previous views.
    motionOut[p] = clamp(motion, -1, 1) * size;
    depthOut[p] = d;
    colorOut[p] = scene[p];
}
)";

    // Match the game's final PostFxSimple gamma, brightness and contrast draw.
    constexpr char output_source[] = R"(
Texture2D<float4> result : register(t0);
cbuffer PostFxSimple : register(b0) { float4 unused[3]; float3 gamma; };
float4 vertex(uint n : SV_VertexID) : SV_Position {
    // Clockwise winding for the default D3D11 rasterizer.
    return float4(n == 2 ? 3 : -1, n == 1 ? 3 : -1, 0, 1);
}
float4 pixel(float4 position : SV_Position) : SV_Target {
    float4 c = result[uint2(position.xy)];
    return float4(pow(abs(c.rgb),gamma.x) * gamma.y + gamma.z, c.a);
}
)";
}
