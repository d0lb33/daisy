cbuffer Frame : register(b1) { float4 colour; row_major float4x4 turn; float scale = 2.5; int count; float2 pair[3]; };
RWStructuredBuffer<uint> values : register(u0);
struct V { float4 p : SV_Position; float2 uv : TEXCOORD1; };

V vertex(uint id : SV_VertexID) { V v; v.uv = float2(id & 1, id >> 1) * 2; v.p = float4(v.uv.x * 2 - 1, 1 - v.uv.y * 2, 0, 1); return v; }
float4 pixel(V v) : SV_Target0 { return v.uv.x < 0.5 ? colour : mul(turn, colour) * scale; }
float4 unused(V v) : SV_Target0 { return colour.wzyx * v.uv.x; }
[numthreads(4, 1, 1)] void compute(uint3 id : SV_DispatchThreadID) { uint n = 0; for (uint i = 0; i <= id.x; i++) n += i * count; values[id.x] = n; }
