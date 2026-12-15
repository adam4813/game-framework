// The surface shader contract (ADR 0013). A surface shader is one file holding one pure function,
//
//     fn surface(in: SurfaceIn) -> SurfaceOut
//
// that says what a point of a surface looks like. It reads only its inputs, its material and textures (textureSample
// and derivatives are allowed): no camera, fragment coordinate or scene. The engine compiles it into every pass and
// variant (shaders.json lists it and its flags). It may also declare
//
//     fn vertex_offset(in: VertexIn) -> vec3f
//
// a world-space offset of each vertex, from the same pure inputs; without one, vertices stay where they are.

struct SurfaceIn {
	position: vec3f, // world space
	normal: vec3f,   // world space, unit length, facing the side the camera sees
	uv0: vec2f,
	uv1: vec2f,      // (0, 0) until meshes carry a second set
	color: vec4f,    // the vertex color; its alpha is opacity
	time: f32,       // seconds
}

struct SurfaceOut {
	albedo: vec3f,
	alpha: f32,       // opacity
	coverage: f32,    // with ALPHA_MASK, below the material's cutoff drops the fragment: the texture's alpha, so the
	                  // vertex and material alpha stay plain opacity and a translucent cutout keeps its silhouette
	emissive: vec3f,  // added after lighting
	normal: vec3f,    // the shading normal, world space, unit length
	metallic: f32,    // unused until PBR (phase 3)
	roughness: f32,   // unused until PBR (phase 3)
	occlusion: f32,   // touches indirect light only
}

struct VertexIn {
	position: vec3f, // world space
	normal: vec3f,   // world space, unit length
	uv0: vec2f,
	uv1: vec2f,
	color: vec4f,
	time: f32,
}

// The default material: the albedo map times the material color times the vertex color, lit as it faces.
fn standard_surface(in: SurfaceIn) -> SurfaceOut {
	let texel = textureSample(tex_albedo, samp_albedo, in.uv0);
	var out: SurfaceOut;
	out.albedo = texel.rgb * material.color.rgb * in.color.rgb;
	out.alpha = texel.a * material.color.a * in.color.a;
	out.coverage = texel.a;
	out.emissive = vec3f(0.0);
	out.normal = in.normal;
	out.metallic = 0.0;
	out.roughness = 1.0;
	out.occlusion = 1.0;
	return out;
}

// The world-space shading normal for a tangent-space normal (a normal map's texel, unpacked to -1..1), with the
// tangent frame taken from the derivatives of position and uv0: no tangents needed.
fn perturb_normal(in: SurfaceIn, tangent_n: vec3f) -> vec3f {
	let dp1 = dpdx(in.position);
	let dp2 = dpdy(in.position);
	let duv1 = dpdx(in.uv0);
	let duv2 = dpdy(in.uv0);
	let dp2perp = cross(dp2, in.normal);
	let dp1perp = cross(in.normal, dp1);
	let t = dp2perp * duv1.x + dp1perp * duv2.x;
	let b = dp2perp * duv1.y + dp1perp * duv2.y;
	let scale = inverseSqrt(max(max(dot(t, t), dot(b, b)), 1e-20));
	return normalize(mat3x3f(t * scale, b * scale, in.normal) * tangent_n);
}
