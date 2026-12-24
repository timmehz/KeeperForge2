#pragma once

// Bloom's compute shaders in HLSL for DirectX 11 and 12 (compiled at run time as cs_5_0, like ShaderSources.h): the
// same three passes as RendererCore/Shaders/bloom.comp (see BloomSettings in Backend.h and docs/game/renderer.md), kept
// in step with it. Here the last pass writes straight into the result texture (RGBA), as neither DirectX copies a
// buffer into a texture the way Vulkan does.
namespace KeeperForge2::Render::Shaders {
	inline constexpr const char* BloomHlsl = R"(
// BloomSettings in Backend.h (48 bytes).
cbuffer BloomSettings : register(b0) {
	uint2 bloomSize;
	float2 bloomFrameSize;
	float bloomThreshold;
	float bloomKnee;
	float bloomStrength;
	float bloomRadius;
	uint bloomPass;
	uint3 bloomUnused;
};
Texture2D<float4> bloomFrame : register(t0);
SamplerState bloomSampler : register(s0);
RWStructuredBuffer<float4> bloomBright : register(u0);
RWStructuredBuffer<float4> bloomBlurred : register(u1);
RWTexture2D<unorm float4> bloomResult : register(u2);

static const int BloomMostReach = 16;

// The bright parts: the 4x4 frame pixels under this result pixel (four linear reads), kept by how far the brightest
// channel is over the threshold, softly around it (the knee).
[numthreads(8, 8, 1)]
void BrightMain(uint3 id : SV_DispatchThreadID) {
	if (id.x >= bloomSize.x || id.y >= bloomSize.y) return;
	float2 cell = 1.0 / float2(bloomSize);
	float2 middle = (float2(id.xy) + 0.5) * cell;
	float2 quarter = cell * 0.25;
	float3 color = bloomFrame.SampleLevel(bloomSampler, middle + float2(-quarter.x, -quarter.y), 0).rgb;
	color += bloomFrame.SampleLevel(bloomSampler, middle + float2(quarter.x, -quarter.y), 0).rgb;
	color += bloomFrame.SampleLevel(bloomSampler, middle + float2(-quarter.x, quarter.y), 0).rgb;
	color += bloomFrame.SampleLevel(bloomSampler, middle + float2(quarter.x, quarter.y), 0).rgb;
	color *= 0.25;
	float brightest = max(color.r, max(color.g, color.b));
	float knee = max(bloomKnee, 1e-4);
	float soft = clamp(brightest - bloomThreshold + knee, 0.0, 2.0 * knee);
	soft = soft * soft / (4.0 * knee);
	float share = max(soft, brightest - bloomThreshold) / max(brightest, 1e-4);
	bloomBright[id.y * bloomSize.x + id.x] = float4(color * saturate(share), 1.0);
}

float BloomWeight(int offset, float sigma) {
	return exp(-float(offset * offset) / (2.0 * sigma * sigma));
}

// A Gaussian blur across.
[numthreads(8, 8, 1)]
void BlurAcrossMain(uint3 id : SV_DispatchThreadID) {
	if (id.x >= bloomSize.x || id.y >= bloomSize.y) return;
	float sigma = max(bloomRadius, 0.5);
	int reach = min((int)ceil(sigma * 2.5), BloomMostReach);
	float3 sum = 0.0;
	float weights = 0.0;
	[loop]
	for (int offset = -reach; offset <= reach; ++offset) {
		int x = clamp((int)id.x + offset, 0, (int)bloomSize.x - 1);
		float weight = BloomWeight(offset, sigma);
		sum += bloomBright[id.y * bloomSize.x + x].rgb * weight;
		weights += weight;
	}
	bloomBlurred[id.y * bloomSize.x + id.x] = float4(sum / weights, 1.0);
}

// A Gaussian blur down, scaled by the strength, into the texture.
[numthreads(8, 8, 1)]
void BlurDownMain(uint3 id : SV_DispatchThreadID) {
	if (id.x >= bloomSize.x || id.y >= bloomSize.y) return;
	float sigma = max(bloomRadius, 0.5);
	int reach = min((int)ceil(sigma * 2.5), BloomMostReach);
	float3 sum = 0.0;
	float weights = 0.0;
	[loop]
	for (int offset = -reach; offset <= reach; ++offset) {
		int y = clamp((int)id.y + offset, 0, (int)bloomSize.y - 1);
		float weight = BloomWeight(offset, sigma);
		sum += bloomBlurred[y * bloomSize.x + id.x].rgb * weight;
		weights += weight;
	}
	bloomResult[id.xy] = float4(saturate(sum / weights * bloomStrength), 1.0);
}
)";
}
