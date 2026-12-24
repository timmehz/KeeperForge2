#version 450
// The CRT effect, the same as CrtHlsl in RendererCore/Source/ShaderSources.h (see there for what it does).
// input0 is the finished frame read linearly. metrics = 1/width, 1/height, width, height; params = scanlines down the
// picture, curvature, aperture grille strength, scanline darkness (MakeCrtConstants in Backend.h).
layout(push_constant) uniform PostConstants {
	vec4 metrics;
	vec4 params;
} post;
layout(set = 0, binding = 0) uniform sampler2D input0;
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 color;

vec2 CrtCurve(vec2 at) {
	vec2 c = at * 2.0 - 1.0;
	c *= 1.0 + post.params.y * (c.yx * c.yx);
	return c * 0.5 + 0.5;
}

void main() {
	vec2 at = CrtCurve(uv);
	if (any(lessThan(at, vec2(0.0))) || any(greaterThan(at, vec2(1.0)))) {
		color = vec4(0.0, 0.0, 0.0, 1.0);
		return;
	}
	vec2 side = vec2(post.metrics.x, 0.0);
	vec3 c = textureLod(input0, at, 0.0).rgb * 0.5;
	c += textureLod(input0, at - side, 0.0).rgb * 0.25;
	c += textureLod(input0, at + side, 0.0).rgb * 0.25;
	float scanline = (at.y * post.metrics.w - 0.5) * post.params.x * post.metrics.y;
	float scan = 1.0 - post.params.w * (0.5 - 0.5 * cos(6.28318531 * scanline));
	int column = int(gl_FragCoord.x) % 3;
	float dim = 1.0 - post.params.z;
	vec3 grille = vec3(column == 0 ? 1.0 : dim, column == 1 ? 1.0 : dim, column == 2 ? 1.0 : dim);
	c *= scan * grille * (1.0 + post.params.w * 0.5 + post.params.z * 0.6);
	vec2 edge = at * (1.0 - at);
	c *= pow(clamp(edge.x * edge.y * 15.0, 0.0, 1.0), 0.2);
	color = vec4(clamp(c, 0.0, 1.0), 1.0);
}
