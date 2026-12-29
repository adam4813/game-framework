// The scene lighting: Phong from the ambient, the directional and the clustered point lights, summed in linear light
// with no upper limit (the output step's tone curve brings it to the screen).
//
// Point lights are clustered (ADR 0009): the view is split into screen tiles and depth slices, and a fragment
// evaluates only the lights its cluster lists. The CPU's BuildLightClusters (light_clusters.hpp) fills the tables.
#include "shadows.wgsl"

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

// Diffuse plus specular of one light arriving from the unit direction `to_light`.
fn phong_term(normal: vec3f, view_dir: vec3f, to_light: vec3f) -> f32 {
	let diffuse = max(dot(normal, to_light), 0.0);
	let highlight = pow(max(dot(view_dir, reflect(-to_light, normal)), 0.0), frame.sun_shading.y);
	return diffuse + highlight * frame.sun_shading.x * diffuse;
}

fn point_lighting(position: vec3f, normal: vec3f, view_dir: vec3f, pixel: vec2f) -> vec3f {
	var total = vec3f(0.0);
	let entries = clusters[cluster_index(position, pixel)];
	for (var i = 0u; i < entries.y; i++) {
		let light = point_lights[cluster_lights[entries.x + i]];
		let to_light = light.position_range.xyz - position;
		let dist = length(to_light);
		if (dist >= light.position_range.w) {
			continue;
		}
		let falloff = light.falloff.xyz;
		var attenuation = 1.0 / (falloff.x + falloff.y * dist + falloff.z * dist * dist);
		// Takes the attenuation, which never reaches zero by itself, smoothly to zero at the light's range.
		let reach = dist / light.position_range.w;
		let fade = 1.0 - reach * reach * reach * reach;
		attenuation *= fade * fade;
		total += phong_term(normal, view_dir, to_light / max(dist, 0.0001)) * light.color.rgb * light.color.a
			* attenuation;
	}
	return total;
}

// Interleaved gradient noise (Jimenez): from 0 up to 1, spread evenly over any few neighboring pixels.
fn pixel_dither(pixel: vec2f) -> f32 {
	return fract(52.9829189 * fract(dot(pixel, vec2f(0.06711056, 0.00583715))));
}

// The light arriving at a world-space point from the ambient, directional and point lights. `normal` is the shading
// normal and `geometric` the surface's own, both unit length and facing the camera's side of the surface.
fn scene_lighting(position: vec3f, normal: vec3f, geometric: vec3f, pixel: vec2f) -> vec3f {
	let view_dir = normalize(frame.eye.xyz - position);
	let shadow = sun_shadow(position, geometric, pixel_dither(pixel));
	var lighting = frame.ambient.rgb * frame.ambient.a;
	lighting += phong_term(normal, view_dir, -frame.sun_direction.xyz) * frame.sun_color.rgb * frame.sun_color.a
		* shadow.lit;
	if (frame.cluster_grid.w > 0u) {
		lighting += point_lighting(position, normal, view_dir, pixel);
	}
	if (frame.shadow.y == 1u) {
		lighting *= cascade_tint(shadow);
	}
	return lighting;
}
