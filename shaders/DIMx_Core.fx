#include "ReShade.fxh"

uniform bool DIMx_UpscalerEnabled < hidden = true; > = true;
uniform float DIMx_Sharpness < hidden = true; > = 0.35;
uniform int DIMx_GpuTier < hidden = true; > = 4;
uniform float DIMx_EffectStrength < hidden = true; > = 1.0;

float3 DIMx_UpscalerPass(float4 pos : SV_Position, float2 texcoord : TEXCOORD) : SV_Target
{
    float3 center = tex2D(ReShade::BackBuffer, texcoord).rgb;
    if (!DIMx_UpscalerEnabled || DIMx_Sharpness <= 0.001)
        return center;

    float2 px = BUFFER_PIXEL_SIZE;
    float3 n = tex2D(ReShade::BackBuffer, texcoord + float2(0.0, -px.y)).rgb;
    float3 s = tex2D(ReShade::BackBuffer, texcoord + float2(0.0,  px.y)).rgb;
    float3 e = tex2D(ReShade::BackBuffer, texcoord + float2( px.x, 0.0)).rgb;
    float3 w = tex2D(ReShade::BackBuffer, texcoord + float2(-px.x, 0.0)).rgb;

    float3 min_rgb = min(center, min(min(n, s), min(e, w)));
    float3 max_rgb = max(center, max(max(n, s), max(e, w)));
    float3 amp = saturate(min(min_rgb, 1.0 - max_rgb) / max(max_rgb, 1e-5));
    float peak = -1.0 / lerp(8.0, 5.0, saturate(DIMx_Sharpness));
    float3 weight = sqrt(amp) * peak;

    float3 result = (center + (n + s + e + w) * weight) / (1.0 + 4.0 * weight);
    return saturate(lerp(center, result, saturate(DIMx_EffectStrength)));
}

technique DIMx_Upscaler < enabled = true; hidden = true; >
{
    pass
    {
        VertexShader = PostProcessVS;
        PixelShader = DIMx_UpscalerPass;
    }
}
