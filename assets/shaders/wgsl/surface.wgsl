// The surface shader contract (ADR 0013). A surface shader is one file holding one pure function,
//
//     fn surface(in: SurfaceIn) -> SurfaceOut
//
// that says what a point of a surface looks like. It reads only its inputs, its material and textures (textureSample
// and derivatives are allowed): no camera, fragment coordinate or scene. The engine compiles it into every pass and
// variant. shaders.json lists it with its flags (WGSL consts), its own textures (read as tex_<name> with
// samp_<name>) and params (read as material.<name>); the engine generates their bindings. standard_surface(in), the
// default material, is in material.wgsl (unless the entry turns "pbr_maps" off). It may also declare
//
//     fn vertex_offset(in: VertexIn) -> vec3f
//
// a world-space offset of each vertex, from the same pure inputs; without one, vertices stay where they are.
//
// Colors are linear: the albedo map, the material and vertex colors, and params of type color arrive converted. A texture
// of the shader's own arrives as stored, since it may hold data: pass a color one through srgb_to_linear.
#include "color.wgsl"

struct SurfaceIn {
	position: vec3f, // world space
	normal: vec3f,   // world space, unit length, facing the side the camera sees
	tangent: vec4f,  // world space, the way uv0's x grows on the front face; w: the bitangent's sign, 0 for no tangent
	front_facing: bool, // false on the back of a double-sided surface
	uv0: vec2f,
	uv1: vec2f,      // (0, 0) until meshes carry a second set
	color: vec4f,    // the vertex color, linear; its alpha is opacity
	time: f32,       // seconds
}

struct SurfaceOut {
	albedo: vec3f,
	alpha: f32,       // opacity
	coverage: f32,    // with ALPHA_MASK, below the material's cutoff drops the fragment: the texture's alpha, so the
	                  // vertex and material alpha stay plain opacity and a translucent cutout keeps its silhouette
	emissive: vec3f,  // added after lighting, to an unlit surface too; can be brighter than 1
	normal: vec3f,    // the shading normal, world space, unit length
	metallic: f32,    // 0 to 1: a metal scatters no light and reflects in its albedo
	roughness: f32,   // 0 (mirror) to 1, as glTF's: the square root of GGX's alpha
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

// The world-space shading normal, unit length, for a tangent-space normal of any length (a normal map's texel, unpacked
// to -1..1), as glTF's maps have it: x along uv0's x, y up the image (against uv0's y). The tangent frame is the mesh's
// tangent, or taken from the derivatives of position and uv0 where it has none. A bump is a dent seen from behind.
fn perturb_normal(in: SurfaceIn, tangent_n: vec3f) -> vec3f {
	// Derivatives come before any branch: WGSL takes them only where every fragment does.
	let along_x = cross(in.normal, dpdy(in.position)); // pixels count downward, so this points right
	let along_y = cross(in.normal, dpdx(in.position));
	let duv_x = dpdx(in.uv0);
	let duv_y = dpdy(in.uv0);
	let side = select(-1.0, 1.0, in.front_facing);
	var t = along_x * duv_x.x - along_y * duv_y.x;
	var b = along_y * duv_y.y - along_x * duv_x.y;
	let scale = inverseSqrt(max(max(dot(t, t), dot(b, b)), 1e-20));
	t *= scale;
	b *= scale;
	if (in.tangent.w != 0.0) {
		t = in.tangent.xyz;
		b = cross(in.normal * side, t) * sign(in.tangent.w);
	}
	return normalize(mat3x3f(t * side, b * side, in.normal) * tangent_n);
}
