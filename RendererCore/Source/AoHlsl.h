#pragma once

// Screen-space ambient occlusion's compute shaders in HLSL for DirectX 11 and 12 (compiled at run time as cs_5_0, like
// ShaderSources.h): the same two passes as RendererCore/Shaders/ao.comp (see AoSettings in Backend.h and
// docs/game/renderer.md), kept in step with it. Compiled with AO_MULTISAMPLED 1 when the depth buffer has several
// samples a pixel (MSAA; the first is read). The blur writes straight into the result texture (RGBA).
namespace KeeperForge2::Render::Shaders {
	inline constexpr const char* AoHlsl = R"(
// AoSettings in Backend.h (64 bytes).
cbuffer AoSettings : register(b0) {
	uint2 aoSize;
	float2 aoFrameSize;
	float2 aoCenter;
	float aoFocal;
	float aoDepthA;
	float aoDepthB;
	uint aoDepthMode;
	float aoRadius;
	float aoStrength;
	uint aoDirections;
	uint aoSteps;
	uint aoPass;
	float aoMostPixels;
};
#if AO_MULTISAMPLED
Texture2DMS<float> aoDepth : register(t0);
float AoDepthAt(int2 p) { return aoDepth.Load(p, 0); }
#else
Texture2D<float> aoDepth : register(t0);
float AoDepthAt(int2 p) { return aoDepth.Load(int3(p, 0)); }
#endif
RWStructuredBuffer<float2> aoRaw : register(u0);
RWTexture2D<unorm float4> aoResult : register(u1);

static const float AoPi = 3.14159265;
// Depth this far or more: nothing was drawn there (the depth buffer is cleared to 1).
static const float AoNothing = 0.99999;

float AoDistance(float z) {
	float v = aoDepthA * z + aoDepthB;
	return aoDepthMode == 0 ? 1.0 / max(v, 1e-6) : v;
}
// The camera-space point at a full-size pixel (clamped into the frame); empty where nothing was drawn.
float3 AoPoint(float2 pixel, out bool empty) {
	int2 p = clamp(int2(floor(pixel)), int2(0, 0), int2(aoFrameSize) - 1);
	float z = AoDepthAt(p);
	empty = z >= AoNothing;
	float w = AoDistance(z);
	return float3((float2(p) - aoCenter) * w / aoFocal, w);
}

// The occlusion of one result pixel (GTAO): for a few slices through the view, the highest horizon each way within the
// radius, and the cosine-weighted share of the half circle above the surface they leave open.
[numthreads(8, 8, 1)]
void AoMain(uint3 id : SV_DispatchThreadID) {
	if (id.x >= aoSize.x || id.y >= aoSize.y) return;
	uint index = id.y * aoSize.x + id.x;
	float2 pixel = float2(id.xy) * 2.0;
	bool empty;
	float3 here = AoPoint(pixel, empty);
	if (empty || here.z <= 0.0) {
		aoRaw[index] = float2(1.0, 0.0);
		return;
	}
	// The surface's normal from the nearer neighbour each way (so an edge does not bend it), turned toward the camera.
	bool unused;
	float3 right = AoPoint(pixel + float2(1.0, 0.0), unused) - here;
	float3 left = here - AoPoint(pixel - float2(1.0, 0.0), unused);
	float3 below = AoPoint(pixel + float2(0.0, 1.0), unused) - here;
	float3 above = here - AoPoint(pixel - float2(0.0, 1.0), unused);
	float3 across = abs(right.z) < abs(left.z) ? right : left;
	float3 down = abs(below.z) < abs(above.z) ? below : above;
	float3 normal = normalize(cross(down, across));
	float3 view = normalize(-here);
	if (dot(normal, view) < 0.0) normal = -normal;
	float radiusPixels = min(aoRadius * aoFocal / here.z, aoMostPixels);
	if (radiusPixels < 1.0) {
		aoRaw[index] = float2(1.0, here.z);
		return;
	}
	// A fixed pattern per pixel (no change from frame to frame, so nothing crawls); the blur evens it out.
	float noise = frac(52.9829189 * frac(0.06711056 * pixel.x + 0.00583715 * pixel.y));
	float jitter = frac(noise * 7.13 + 0.37);
	uint directions = max(aoDirections, 1u);
	uint steps = max(aoSteps, 1u);
	float radius2 = aoRadius * aoRadius;
	float visibility = 0.0;
	[loop]
	for (uint d = 0; d < directions; ++d) {
		float angle = (float(d) + noise) * AoPi / float(directions);
		float2 direction = float2(cos(angle), sin(angle));
		float3 slice = float3(direction, 0.0);
		float3 orthogonal = slice - view * dot(slice, view);
		float3 axis = normalize(cross(orthogonal, view));
		float3 projected = normal - axis * dot(normal, axis);
		float projectedLength = length(projected);
		if (projectedLength < 1e-4) {
			visibility += 1.0;
			continue;
		}
		float cosN = saturate(dot(projected, view) / projectedLength);
		float n = sign(dot(orthogonal, projected)) * acos(cosN);
		float best0 = -1.0;
		float best1 = -1.0;
		[loop]
		for (uint s = 0; s < steps; ++s) {
			float t = (float(s) + jitter) / float(steps);
			float reach = max(t * t * radiusPixels, 1.0);
			bool empty0;
			bool empty1;
			float3 other0 = AoPoint(pixel - direction * reach, empty0) - here;
			float3 other1 = AoPoint(pixel + direction * reach, empty1) - here;
			if (!empty0) {
				float length2 = dot(other0, other0);
				float cosH = dot(other0, view) * rsqrt(max(length2, 1e-8));
				best0 = max(best0, lerp(-1.0, cosH, saturate(1.0 - length2 / radius2)));
			}
			if (!empty1) {
				float length2 = dot(other1, other1);
				float cosH = dot(other1, view) * rsqrt(max(length2, 1e-8));
				best1 = max(best1, lerp(-1.0, cosH, saturate(1.0 - length2 / radius2)));
			}
		}
		float h0 = -acos(clamp(best0, -1.0, 1.0));
		float h1 = acos(clamp(best1, -1.0, 1.0));
		h0 = n + max(h0 - n, -AoPi * 0.5);
		h1 = n + min(h1 - n, AoPi * 0.5);
		float arc0 = -cos(2.0 * h0 - n) + cosN + 2.0 * h0 * sin(n);
		float arc1 = -cos(2.0 * h1 - n) + cosN + 2.0 * h1 * sin(n);
		visibility += projectedLength * 0.25 * (arc0 + arc1);
	}
	aoRaw[index] = float2(saturate(visibility / float(directions)), here.z);
}

// A 5x5 blur that only mixes pixels at nearly the same distance (2%), so edges stay sharp; then the strength, into the
// texture (gray).
[numthreads(8, 8, 1)]
void AoBlurMain(uint3 id : SV_DispatchThreadID) {
	if (id.x >= aoSize.x || id.y >= aoSize.y) return;
	int2 size = int2(aoSize);
	int2 at = int2(id.xy);
	float2 here = aoRaw[id.y * aoSize.x + id.x];
	float open = here.x;
	if (here.y > 0.0) {
		float sum = 0.0;
		float weights = 0.0;
		for (int dy = -2; dy <= 2; ++dy) {
			for (int dx = -2; dx <= 2; ++dx) {
				int2 other = clamp(at + int2(dx, dy), int2(0, 0), size - 1);
				float2 value = aoRaw[other.y * aoSize.x + other.x];
				if (value.y <= 0.0) continue;
				float weight = exp(-float(dx * dx + dy * dy) / 4.5) * exp(-abs(value.y - here.y) / (here.y * 0.02 + 1e-6));
				sum += value.x * weight;
				weights += weight;
			}
		}
		if (weights > 0.0) open = sum / weights;
	}
	float shown = saturate(1.0 - aoStrength * (1.0 - open));
	aoResult[id.xy] = float4(shown, shown, shown, 1.0);
}
)";
}
