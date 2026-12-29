// A 3x3 tent blur of `image` around `uv`, its samples `radius` texels apart: how bloom.wgsl widens a mip into the next
// larger one, and output.wgsl the bloom over the picture. `linear` blends texels and clamps at the edges.
fn tent(image: texture_2d<f32>, linear: sampler, uv: vec2f, radius: f32) -> vec3f {
	let step = radius / vec2f(textureDimensions(image));
	var total = vec3f(0.0);
	for (var y = -1; y <= 1; y++) {
		for (var x = -1; x <= 1; x++) {
			let weight = f32((2 - abs(x)) * (2 - abs(y))) / 16.0;
			total += textureSampleLevel(image, linear, uv + vec2f(f32(x), f32(y)) * step, 0.0).rgb * weight;
		}
	}
	return total;
}
