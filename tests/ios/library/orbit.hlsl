cbuffer Frame : register(b0) { float4 ship, star; float4 score; };     // place and size of each; how many stars, the time, the shape of the screen
struct V { float4 p : SV_Position; float2 uv : TEXCOORD0; };
V vertex(uint id : SV_VertexID) { V v; v.uv = float2(id & 1, id >> 1) * 2; v.p = float4(v.uv.x * 2 - 1, 1 - v.uv.y * 2, 0, 1); return v; }
float disc(float2 at, float2 centre, float size) { return saturate((size - length(at - centre)) * 300); }
float4 pixel(V v) : SV_Target0 {
    float2 p = float2((v.uv.x * 2 - 1) * score.z, 1 - v.uv.y * 2);
    float d = length(p);
    float3 c = lerp(float3(.03, .02, .10), float3(.16, .05, .26), v.uv.y);
    c += float3(.5, .3, .9) * saturate(1 - abs(d - .62) * 220) * .7;                    // the path
    float3 ball = lerp(float3(.98, .55, .30), float3(.55, .12, .30), saturate(length(p - float2(-.12, .14)) * 2.4));
    c = lerp(c, ball, disc(p, 0, .30));
    c = lerp(c, float3(1, .88, .35), disc(p, star.xy, star.z * (1 + .25 * sin(score.y * 5))));
    c = lerp(c, float3(.55, .95, 1), disc(p, ship.xy, ship.z));
    for (int i = 0; i < 20; i++) if (i < score.x) c = lerp(c, float3(1, .88, .35), disc(p, float2(-score.z + .12 + i * .09, .88), .03));
    return float4(c, 1);
}
