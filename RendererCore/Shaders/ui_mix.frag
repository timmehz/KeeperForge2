#version 450
// ui_anti_aliasing: the same as UiMixHlsl in RendererCore/Source/ShaderSources.h (see there for what it does). Drawn with
// post.vert. input0 = the sharp frame, input1 = the smoothed one, input2 = the frame with only the 3D world drawn.
// metrics = 1/width, 1/height, width, height; params = how much the 2D parts are smoothed, 1 when input2 holds a world.
layout(push_constant) uniform PostConstants {
	vec4 metrics;
	vec4 params;
} post;
layout(set = 0, binding = 0) uniform sampler2D input0;
layout(set = 0, binding = 1) uniform sampler2D input1;
layout(set = 0, binding = 2) uniform sampler2D input2;
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 result;

const ivec2 Around[5] = ivec2[5](ivec2(0, 0), ivec2(-1, 0), ivec2(1, 0), ivec2(0, -1), ivec2(0, 1));

void main() {
	ivec2 at = ivec2(gl_FragCoord.xy);
	ivec2 last = ivec2(post.metrics.zw) - 1;
	vec4 crisp = texelFetch(input0, at, 0);
	vec4 soft = texelFetch(input1, at, 0);
	if (post.params.y > 0.5) {
		float most = 0.0;
		for (int i = 0; i < 5; ++i) {
			ivec2 place = clamp(at + Around[i], ivec2(0), last);
			vec3 change = abs(texelFetch(input0, place, 0).rgb - texelFetch(input2, place, 0).rgb);
			most = max(most, max(change.r, max(change.g, change.b)));
		}
		if (most < 0.002) {
			result = soft;
			return;
		}
	}
	result = mix(crisp, soft, post.params.x);
}
