// The 3D lines step (RenderFrame::lines): world-space segments in the first view, depth-tested and writing depth, so a
// line is hidden wherever drawn geometry is nearer and a translucent surface in front blends over it. Drawn as a line
// list, one pixel wide, in its vertex color, which the tone curve leaves as authored. Only group 0 is bound.
#include "bindings.wgsl"
#include "color.wgsl"

struct LineVertex {
	@location(0) position: vec3f,
	@location(1) color: vec4f, // sRGB-encoded
}

struct LineOutput {
	@builtin(position) clip: vec4f,
	@location(0) color: vec4f,
}

@vertex
fn vs_main(vertex: LineVertex) -> LineOutput {
	var out: LineOutput;
	out.clip = frame.view_proj * vec4f(vertex.position, 1.0);
	out.color = vec4f(inverse_tone_map(srgb_to_linear(vertex.color.rgb), frame.exposure.x), vertex.color.a);
	return out;
}

@fragment
fn fs_main(in: LineOutput) -> @location(0) vec4f {
	return in.color;
}
