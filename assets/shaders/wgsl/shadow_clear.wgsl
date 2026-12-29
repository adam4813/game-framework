// Clears one tile of the shadow atlas: a triangle over the whole viewport, at the depth of nothing (reversed, so 0).
// A pass's own clear takes the whole atlas, with the tiles that are kept. webgpu/shadow_clear.cpp draws it.
@vertex
fn vs_main(@builtin(vertex_index) index: u32) -> @builtin(position) vec4f {
	return vec4f(f32((index << 1u) & 2u) * 2.0 - 1.0, f32(index & 2u) * 2.0 - 1.0, 0.0, 1.0);
}
