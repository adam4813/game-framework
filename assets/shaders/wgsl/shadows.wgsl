// The shadow lookups. They take a world position and nothing of the fragment (no pixel, no derivatives), so a compute
// pass can ask too.

// How far a lookup moves off the surface along its normal, in texels, at a grazing light: with the maps' slope bias,
// about as far as the filter reaches, so a slope doesn't shadow itself.
const kNormalOffset = 2.5;
// The same for a tile of the atlas, whose texels are far larger in a wide cone: the least that, with the slope bias,
// spans the filter's reach, so shadows start near their caster's foot.
const kTileNormalOffset = 1.75;
// Texels the filter reaches from its center. A map keeps as many to spare around what it covers (shadow_views.cpp).
const kFilterReach = 3.0;
// The band along a map's edge that is dithered into the next map, as a share of the map's half width.
const kCascadeBand = 0.1;

struct ShadowLookup {
	covered: bool, // whether a shadow map holds the position; without one it counts as lit
	lit: f32,      // how much of the light reaches it: 0 in shadow, 1 in the open
	layer: u32,    // the map it was read from
}

// Castaño's optimized PCF: nine bilinear comparison taps that weigh 5x5 texels as a tent would. The taps' texel
// coordinates and weights are the product of three along x and three along y, for a lookup at `texel`. Which texture
// to sample is the caller's: WGSL has no function over both a texture and a texture array.
struct PcfTaps {
	x: vec3f,
	y: vec3f,
	weight_x: vec3f, // each axis adds up to 1
	weight_y: vec3f,
}

fn pcf_taps(texel: vec2f) -> PcfTaps {
	let nearest = floor(texel + 0.5);
	let s = texel + 0.5 - nearest;
	let weight_x = vec3f(4.0 - 3.0 * s.x, 7.0, 1.0 + 3.0 * s.x);
	let weight_y = vec3f(4.0 - 3.0 * s.y, 7.0, 1.0 + 3.0 * s.y);
	let first = vec3f(-2.5, -0.5, 1.5);
	return PcfTaps(
		nearest.x + first + vec3f(3.0 - 2.0 * s.x, 3.0 + s.x, s.x) / weight_x,
		nearest.y + first + vec3f(3.0 - 2.0 * s.y, 3.0 + s.y, s.y) / weight_y,
		weight_x / 12.0,
		weight_y / 12.0,
	);
}

// How much of the light reaches `depth` at `uv` of one cascade.
fn cascade_lit(layer: u32, uv: vec2f, depth: f32) -> f32 {
	let size = vec2f(textureDimensions(shadow_cascades));
	let taps = pcf_taps(uv * size);
	var lit = 0.0;
	for (var y = 0; y < 3; y++) {
		for (var x = 0; x < 3; x++) {
			let at = vec2f(taps.x[x], taps.y[y]) / size;
			lit += taps.weight_x[x] * taps.weight_y[y]
				* textureSampleCompareLevel(shadow_cascades, shadow_sampler, at, layer, depth);
		}
	}
	return lit;
}

// The directional light's shadow at a world-space point of a surface facing `normal` (unit length, of the geometry, not
// a normal map's), from the first of its maps that holds the point. `dither`, from 0 up to 1, decides how far into a
// map's edge band the next map takes over: vary it from pixel to pixel to blend the two, or pass 0 for a hard switch.
fn sun_shadow(position: vec3f, normal: vec3f, dither: f32) -> ShadowLookup {
	let filter_border = 2.0 * kFilterReach / f32(textureDimensions(shadow_cascades).x);
	let grazing = length(cross(normal, frame.sun_direction.xyz));
	var found = ShadowLookup(false, 1.0, 0u);
	var at = vec3f(0.0);
	for (var layer = 0u; layer < frame.shadow.x; layer++) {
		let map = shadow_maps[layer];
		let clip = (map.view_proj * vec4f(position + normal * (kNormalOffset * grazing * map.texel), 1.0)).xyz;
		// From the map's nearest edge or its far end, in its half widths. A point past the near plane (depth above 1)
		// is nearer the light than every caster: held, and lit.
		let inside = min(1.0 - filter_border - max(abs(clip.x), abs(clip.y)), clip.z * map.depth);
		if (inside < 0.0) {
			continue;
		}
		found.covered = true;
		found.layer = layer;
		at = vec3f(clip.xy * vec2f(0.5, -0.5) + 0.5, clip.z);
		if (inside >= dither * kCascadeBand) {
			break;
		}
	}
	if (found.covered) {
		found.lit = cascade_lit(found.layer, at.xy, at.z);
	}
	return found;
}

// How much of the light reaches `depth` at `uv` of one tile of the atlas. No tap reads past the tile's edge, where the
// next light's depth begins.
fn tile_lit(tile: vec4f, uv: vec2f, depth: f32) -> f32 {
	let size = vec2f(textureDimensions(shadow_atlas));
	let taps = pcf_taps(tile.xy + uv * tile.z);
	let first = tile.xy + 0.5;
	let last = tile.xy + tile.z - 0.5;
	var lit = 0.0;
	for (var y = 0; y < 3; y++) {
		for (var x = 0; x < 3; x++) {
			let at = clamp(vec2f(taps.x[x], taps.y[y]), first, last) / size;
			lit += taps.weight_x[x] * taps.weight_y[y]
				* textureSampleCompareLevel(shadow_atlas, shadow_sampler, at, depth);
		}
	}
	return lit;
}

// The shadow in the atlas's map shadow_maps[index] at a world-space point of a surface facing `normal` (as sun_shadow's).
fn local_shadow(index: u32, position: vec3f, normal: vec3f) -> ShadowLookup {
	let map = shadow_maps[index];
	let m = map.view_proj;
	// The matrix's last row: the way the map looks, and how far along it a point is. Texels grow with that distance.
	let ahead = vec4f(m[0].w, m[1].w, m[2].w, m[3].w);
	let texel = map.texel * max(dot(ahead, vec4f(position, 1.0)), 0.0);
	let grazing = length(cross(normal, ahead.xyz));
	let clip = m * vec4f(position + normal * (kTileNormalOffset * grazing * texel), 1.0);
	if (clip.w <= 0.0 || max(abs(clip.x), abs(clip.y)) > clip.w) {
		return ShadowLookup(false, 1.0, index);
	}
	let at = clip.xyz / clip.w;
	return ShadowLookup(true, tile_lit(map.tile, at.xy * vec2f(0.5, -0.5) + 0.5, at.z), index);
}

// The cube face a direction goes through: +X, -X, +Y, -Y, +Z, -Z (render::PointShadowView).
fn cube_face(direction: vec3f) -> u32 {
	let size = abs(direction);
	if (size.x >= size.y && size.x >= size.z) {
		return select(0u, 1u, direction.x < 0.0);
	}
	if (size.y >= size.z) {
		return select(2u, 3u, direction.y < 0.0);
	}
	return select(4u, 5u, direction.z < 0.0);
}

// The shadow of `light`, which has maps, at a world-space point of a surface facing `normal` (as sun_shadow's). A point
// light's face is picked before the lookup moves the point: the face's border holds wherever that and the filter reach.
fn light_shadow(light: PointLight, position: vec3f, normal: vec3f) -> ShadowLookup {
	var index = light.shadow.x;
	if (light.shadow.y > 1u) {
		index += cube_face(position - light.position_range.xyz);
	}
	return local_shadow(index, position, normal);
}

// The tint that shows which cascade a lookup read (render::CascadeColor).
fn cascade_tint(shadow: ShadowLookup) -> vec3f {
	const colors = array(vec3f(1.0, 0.35, 0.35), vec3f(0.35, 1.0, 0.35), vec3f(0.35, 0.5, 1.0), vec3f(1.0, 0.9, 0.3));
	if (!shadow.covered) {
		return vec3f(1.0);
	}
	return colors[shadow.layer % 4u];
}
