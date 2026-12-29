// The environment filter: draws the Environment into a cube map, then blurs it into the mip chain indirect_specular()
// reads, a mip per roughness. webgpu/environment_filter.cpp runs a step per mip, one bind group a step, as one triangle
// into each face; the instance index is the face.

struct Step {
	sky: vec4f, // rgb, linear, as horizon and ground
	horizon: vec4f,
	ground: vec4f,
	size: f32,        // a side of the mip drawn, in texels
	roughness: f32,   // fs_filter: the surface roughness the mip is for
	source_size: f32, // fs_filter: a side of the source's first mip, in texels
	rotation: f32,    // fs_source: the image's, in radians
	has_image: u32,   // fs_source: 1 to draw `image` rather than the gradient
}
@group(0) @binding(0) var<uniform> params: Step;
@group(0) @binding(1) var source: texture_cube<f32>;
@group(0) @binding(2) var source_sampler: sampler; // blends texels and mips, wraps across
@group(0) @binding(3) var image: texture_2d<f32>;

const kPi = 3.14159265;
const kSamples = 64u;

struct Varyings {
	@builtin(position) clip: vec4f,
	@location(0) @interpolate(flat) face: u32,
}

@vertex
fn vs_main(@builtin(vertex_index) index: u32, @builtin(instance_index) face: u32) -> Varyings {
	let corner = vec2f(f32((index << 1u) & 2u), f32(index & 2u)); // (0, 0), (2, 0), (0, 2)
	return Varyings(vec4f(corner * 2.0 - 1.0, 0.0, 1.0), face);
}

// The direction the texel being drawn looks in.
fn texel_direction(in: Varyings) -> vec3f {
	let p = in.clip.xy / params.size * 2.0 - 1.0;
	var faces = array<vec3f, 6>(
		vec3f(1.0, -p.y, -p.x),
		vec3f(-1.0, -p.y, p.x),
		vec3f(p.x, 1.0, p.y),
		vec3f(p.x, -1.0, -p.y),
		vec3f(p.x, -p.y, 1.0),
		vec3f(-p.x, -p.y, -1.0),
	);
	return normalize(faces[in.face]);
}

// The gradient render/environment_light.hpp defines.
fn gradient(direction: vec3f) -> vec3f {
	let end = select(params.ground.rgb, params.sky.rgb, direction.y >= 0.0);
	return mix(params.horizon.rgb, end, abs(direction.y));
}

// The equirectangular image, turned, as render/environment_image.hpp lays it out.
fn image_light(direction: vec3f) -> vec3f {
	let turn = atan2(direction.x, -direction.z) + params.rotation;
	let down = acos(clamp(direction.y, -1.0, 1.0));
	// The sampler wraps, which mustn't blend the poles' rows with each other.
	let half_row = 0.5 / f32(textureDimensions(image).y);
	let uv = vec2f(turn / (2.0 * kPi) + 0.5, clamp(down / kPi, half_row, 1.0 - half_row));
	return textureSampleLevel(image, source_sampler, uv, 0.0).rgb;
}

@fragment
fn fs_source(in: Varyings) -> @location(0) vec4f {
	let direction = texel_direction(in);
	if (params.has_image != 0u) {
		return vec4f(image_light(direction), 1.0);
	}
	return vec4f(gradient(direction), 1.0);
}

// Averages 4 texels of the mip before, which `source` is: a texel's center is the corner they share.
@fragment
fn fs_downsample(in: Varyings) -> @location(0) vec4f {
	return textureSampleLevel(source, source_sampler, texel_direction(in), 0.0);
}

// Point `i` of kSamples spread evenly over the unit square (Hammersley).
fn spread_point(i: u32) -> vec2f {
	return (vec2f(f32(i), f32(reverseBits(i)) * 2.3283064365386963e-10 * f32(kSamples)) + 0.5) / f32(kSamples);
}

// What a surface of `params.roughness` reflects when seen head on, which stands in for every view (the split-sum
// approximation): the source around the direction, by the GGX distribution.
@fragment
fn fs_filter(in: Varyings) -> @location(0) vec4f {
	let n = texel_direction(in);
	if (params.roughness == 0.0) {
		return textureSampleLevel(source, source_sampler, n, 0.0);
	}
	let t = normalize(cross(select(vec3f(0.0, 1.0, 0.0), vec3f(1.0, 0.0, 0.0), abs(n.y) > 0.9), n));
	let b = cross(n, t);
	let a = params.roughness * params.roughness;
	let a2 = a * a;
	var total = vec3f(0.0);
	var weight = 0.0;
	for (var i = 0u; i < kSamples; i++) {
		let point = spread_point(i);
		let cos2 = (1.0 - point.y) / (1.0 + (a2 - 1.0) * point.y);
		let n_dot_l = 2.0 * cos2 - 1.0; // the half vector is as far from the view as from the light
		if (n_dot_l <= 0.0) {
			continue;
		}
		let across = 2.0 * sqrt(cos2 * (1.0 - cos2));
		let angle = 2.0 * kPi * point.x;
		let light = t * (across * cos(angle)) + b * (across * sin(angle)) + n * n_dot_l;
		// Each sample reads the mip whose texels cover its share of the sphere, so 64 of them leave no speckles.
		let spread = cos2 * (a2 - 1.0) + 1.0;
		let distribution = a2 / (kPi * spread * spread);
		let texels = 6.0 * params.source_size * params.source_size / (kPi * f32(kSamples) * distribution);
		let mip = max(0.5 * log2(texels) + 1.0, 0.0);
		total += textureSampleLevel(source, source_sampler, light, mip).rgb * n_dot_l;
		weight += n_dot_l;
	}
	return vec4f(total / weight, 1.0);
}
