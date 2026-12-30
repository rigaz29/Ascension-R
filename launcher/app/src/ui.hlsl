// egui's triangles: positions in points, colours and textures as the screen has them (gamma), alpha multiplied in.
cbuffer Screen : register(b0) { float2 points; float2 unused; };
Texture2D image : register(t0);
SamplerState how : register(s0);
struct Corner { float4 at : SV_Position; float2 uv : UV; float4 color : COLOR; };

Corner vs(float2 at : POSITION, float2 uv : UV, float4 color : COLOR)
{
    Corner c;
    c.at = float4(at.x / points.x * 2 - 1, 1 - at.y / points.y * 2, 0, 1);
    c.uv = uv;
    c.color = color;
    return c;
}
float4 ps(Corner c) : SV_Target { return c.color * image.Sample(how, c.uv); }
