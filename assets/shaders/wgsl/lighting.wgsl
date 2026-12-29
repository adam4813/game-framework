// The scene lighting: a GGX, Smith and Schlick BRDF over the environment, the directional and the clustered lights,
// summed in linear light with no upper limit (the output step's tone curve brings it to the screen).
//
// Units: a light of intensity 1 makes a white, rough, non-metal surface facing it show as 1. So diffuse is the albedo,
// not divided by pi, and the specular lobe is multiplied by pi to match.
//
// Point and spot lights are clustered (ADR 0009): the view is split into screen tiles and depth slices, and a fragment
// evaluates only the lights its cluster lists. The CPU's BuildLightClusters (light_clusters.hpp) fills the tables.
#include "shadows.wgsl"

// The smoothest a surface is to the direct lights, which are points: any smoother and their highlights shrink below a
// pixel, too bright for the color target.
const kMinDirectRoughness = 0.089;
const kDielectricReflectance = 0.04; // what a non-metal reflects head on
// How far toward the camera a shadow is looked up with MSAA, in pixels.
const kShadowPixels = 0.5;

// A point of a surface, as every kind of light sees it. Directions are world space and unit length.
struct LitPoint {
	position: vec3f,
	shadow_position: vec3f, // where to look its shadows up (lit_point)
	geometric: vec3f, // the mesh's own normal, facing the camera's side: what a shadow lookup takes
	normal: vec3f,    // the shading normal, which a normal map bends
	view_dir: vec3f,  // toward the camera
	diffuse: vec3f,   // the share of light scattered: none for a metal
	specular: vec3f,  // the share reflected head on (F0): a metal's color
	roughness: f32,
	occlusion: f32,   // for indirect light only
	single_bounce: vec2f, // the environment_brdf entry: the reflected share is specular * x + y
	more_bounces: vec3f,  // what every reflection is multiplied by (lit_point)
}

// The way back along the ray through the pixel that shows `position`, unit length.
fn toward_camera(position: vec3f) -> vec3f {
	let m = frame.view_proj;
	let orthographic = all(vec3f(m[0].w, m[1].w, m[2].w) == vec3f(0.0));
	return select(normalize(frame.eye.xyz - position), -frame.forward.xyz, orthographic);
}

// With MSAA a pixel on a surface's edge is shaded at its center, which can lie on a part of the surface hidden behind the
// next one, in that one's shadow. Moved toward the camera, it is back on the visible side. A single sample is the center.
fn shadow_pixels() -> f32 {
	return select(0.0, kShadowPixels, frame.shadow.z > 1u);
}

// `pixel_size`: how far `position` moves from one pixel to the next, both ways added up.
fn lit_point(position: vec3f, pixel_size: f32, geometric: vec3f, s: SurfaceOut) -> LitPoint {
	let metallic = saturate(s.metallic);
	let roughness = saturate(s.roughness);
	let specular = mix(vec3f(kDielectricReflectance), s.albedo, metallic);
	let view_dir = normalize(frame.eye.xyz - position);

	let size = vec2f(textureDimensions(environment_brdf));
	let at = vec2f(saturate(dot(s.normal, view_dir)), roughness);
	// The table's first and last texels stand for exactly 0 and 1.
	let entry = textureSampleLevel(environment_brdf, engine_sampler, (at * (size - 1.0) + 0.5) / size, 0.0).xy;
	return LitPoint(
		position,
		position + toward_camera(position) * (shadow_pixels() * pixel_size),
		geometric,
		s.normal,
		view_dir,
		s.albedo * (1.0 - metallic),
		specular,
		roughness,
		s.occlusion,
		entry,
		// The BRDF and its table hold light that bounced once between a rough surface's bumps. This puts back what bounced
		// on, tinted once more, so a white metal keeps it all.
		1.0 + specular * (1.0 / (entry.x + entry.y) - 1.0),
	);
}

// The light of one source where it reaches a point.
struct ArrivingLight {
	to_light: vec3f, // unit length
	color: vec3f,    // with its intensity and attenuation
}

// What `p` sends to the camera of one light.
fn direct_light(p: LitPoint, light: ArrivingLight) -> vec3f {
	let n_dot_l = dot(p.normal, light.to_light);
	if (n_dot_l <= 0.0) {
		return vec3f(0.0);
	}
	let n_dot_v = max(dot(p.normal, p.view_dir), 0.0001);
	let between = light.to_light + p.view_dir;
	let half_dir = between * inverseSqrt(max(dot(between, between), 1e-8));
	let n_dot_h = saturate(dot(p.normal, half_dir));

	let roughness = max(p.roughness, kMinDirectRoughness);
	let a = roughness * roughness;
	let a2 = a * a;
	let spread = n_dot_h * n_dot_h * (a2 - 1.0) + 1.0;
	let distribution = a2 / (spread * spread); // GGX, times pi
	let visibility = 0.5
		/ (n_dot_l * sqrt(n_dot_v * n_dot_v * (1.0 - a2) + a2) + n_dot_v * sqrt(n_dot_l * n_dot_l * (1.0 - a2) + a2));
	let grazing = 1.0 - saturate(dot(p.view_dir, half_dir));
	let grazing2 = grazing * grazing;
	let fresnel = p.specular + (1.0 - p.specular) * (grazing2 * grazing2 * grazing);
	// Fades out a light behind the surface that a bent normal still faces. 1 wherever the two normals are the same.
	let in_front = saturate(4.0 * dot(p.geometric, light.to_light) / n_dot_l);
	return (p.diffuse + distribution * visibility * fresnel * p.more_bounces) * light.color * (n_dot_l * in_front);
}

fn sun_light() -> ArrivingLight {
	return ArrivingLight(-frame.sun_direction.xyz, frame.sun_color.rgb * frame.sun_color.a);
}

// A point or spot light as it reaches `position`: black past its range and outside its cone.
fn point_light(light: PointLight, position: vec3f) -> ArrivingLight {
	let offset = light.position_range.xyz - position;
	let dist = length(offset);
	let falloff = light.falloff.xyz;
	let attenuation = 1.0 / (falloff.x + falloff.y * dist + falloff.z * dist * dist);
	// Takes the attenuation, which never reaches zero by itself, smoothly to zero at the light's range.
	let reach = min(dist / light.position_range.w, 1.0);
	let fade = 1.0 - reach * reach * reach * reach;
	let to_light = offset / max(dist, 0.0001);
	let cone = saturate(light.falloff.w - dot(to_light, light.cone.xyz) * light.cone.w); // 1 for a point light
	return ArrivingLight(to_light, light.color.rgb * (light.color.a * attenuation * fade * fade * (cone * cone)));
}

// The cluster of a world-space point drawn at `pixel` (the fragment's position in the target).
fn cluster_index(position: vec3f, pixel: vec2f) -> u32 {
	let grid = frame.cluster_grid.xyz;
	let depth = max(dot(position - frame.eye.xyz, frame.forward.xyz), 0.0001);
	// Tiles count up from the view's bottom edge; pixels count down from its top.
	let local = vec2f(pixel.x - frame.viewport.x, frame.viewport.w - (pixel.y - frame.viewport.y));
	let tile = vec2i(floor(local * vec2f(grid.xy) / frame.viewport.zw));
	let slice = i32(floor(log(depth) * frame.cluster_slice.x + frame.cluster_slice.y));
	let cell = clamp(vec3i(tile, slice), vec3i(0), vec3i(grid) - 1);
	return u32(cell.x) + grid.x * (u32(cell.y) + grid.y * u32(cell.z));
}

// The direct light of every point and spot light `pixel`'s cluster lists.
fn clustered_lights(p: LitPoint, pixel: vec2f) -> vec3f {
	var total = vec3f(0.0);
	let entries = clusters[cluster_index(p.position, pixel)];
	for (var i = 0u; i < entries.y; i++) {
		let light = point_lights[cluster_lights[entries.x + i]];
		if (distance(light.position_range.xyz, p.position) < light.position_range.w) {
			var arriving = point_light(light, p.position);
			// Black outside a spot light's cone, which is all its map holds.
			if (light.shadow.y > 0u && any(arriving.color > vec3f(0.0))) {
				arriving.color *= light_shadow(light, p.shadow_position, p.geometric).lit;
			}
			total += direct_light(p, arriving);
		}
	}
	return total;
}

// The environment's light a white surface facing `n` scatters, at intensity 1. The CPU's DiffuseLight
// (render/environment_light.hpp) is the same sum: change both together.
fn environment_diffuse(n: vec3f) -> vec3f {
	let sh = &frame.environment_diffuse;
	let sum = (*sh)[0].rgb
		+ (*sh)[1].rgb * n.x + (*sh)[2].rgb * n.y + (*sh)[3].rgb * n.z
		+ (*sh)[4].rgb * (n.x * n.y) + (*sh)[5].rgb * (n.y * n.z) + (*sh)[6].rgb * (n.z * n.x)
		+ (*sh)[7].rgb * (3.0 * n.y * n.y - 1.0) + (*sh)[8].rgb * (n.x * n.x - n.z * n.z);
	return max(sum, vec3f(0.0));
}

// The light from all around that `p` scatters.
fn indirect_diffuse(p: LitPoint) -> vec3f {
	return p.diffuse * environment_diffuse(p.normal) * (frame.environment.x * p.occlusion);
}

// The share of a light from everywhere that `p` reflects to the camera.
fn environment_reflectance(p: LitPoint) -> vec3f {
	return (p.specular * p.single_bounce.x + p.single_bounce.y) * p.more_bounces;
}

// The environment's light that `p` reflects, `reflectance` of it.
fn indirect_specular(p: LitPoint, reflectance: vec3f) -> vec3f {
	var toward = reflect(-p.view_dir, p.normal);
	// Off a bent normal it can point into the surface: slide it out along the mesh's own normal.
	toward += p.geometric * max(0.001 - dot(toward, p.geometric), 0.0);
	let mip = p.roughness * f32(textureNumLevels(environment_specular) - 1u);
	let light = textureSampleLevel(environment_specular, engine_sampler, toward, mip).rgb;
	return reflectance * light * (frame.environment.x * p.occlusion);
}

// The environment's light: what isn't reflected is left to scatter, so a surface never sends back more than reaches it.
fn indirect_light(p: LitPoint) -> vec3f {
	let reflectance = environment_reflectance(p);
	return indirect_diffuse(p) * (1.0 - reflectance) + indirect_specular(p, reflectance);
}

// Interleaved gradient noise (Jimenez): from 0 up to 1, spread evenly over any few neighboring pixels.
fn pixel_dither(pixel: vec2f) -> f32 {
	return fract(52.9829189 * fract(dot(pixel, vec2f(0.06711056, 0.00583715))));
}

// What `p`, drawn at `pixel`, sends to the camera of all the light reaching it.
fn scene_lighting(p: LitPoint, pixel: vec2f) -> vec3f {
	let shadow = sun_shadow(p.shadow_position, p.geometric, pixel_dither(pixel));
	var direct = direct_light(p, sun_light()) * shadow.lit;
	if (frame.cluster_grid.w > 0u) {
		direct += clustered_lights(p, pixel);
	}
	var total = direct + indirect_light(p);
	if (frame.shadow.y == 1u) {
		total *= cascade_tint(shadow);
	}
	return total;
}
