// The skinning pass (render phase 2, #149 section 7): one compute dispatch per skinned model whose pose moved, run once
// a Frame before every view. It writes each vertex's posed position and normal, in model space, into the model's
// region of the pooled posed-vertex buffer: `vertex_count` positions from float `out_base`, then as many normals. The
// draws bind those two runs in place of the mesh's own position and normal streams and keep its uv0 and color0, so
// they use the one rigid vertex layout. The Renderer's own pipeline layout: this group only, never the surface groups.

// One model's dispatch, picked by dynamic offset.
struct Skin {
	vertex_count: u32,
	joint_offset: u32, // the model's first joint in `palette`
	joint_count: u32,  // its joints (at least 1), for both `palette` and `inverse_binds`
	out_base: u32,     // its region's first float in `posed`
}
@group(0) @binding(0) var<uniform> skin: Skin;
// The mesh's bind-pose streams, uploaded once with it. vec3s are read as floats: a storage vec3 is padded to 16 bytes.
@group(0) @binding(1) var<storage, read> positions: array<f32>;
@group(0) @binding(2) var<storage, read> normals: array<f32>;
@group(0) @binding(3) var<storage, read> joints: array<u32>; // four u16 joint indices a vertex, two to a u32
@group(0) @binding(4) var<storage, read> weights: array<vec4f>;
@group(0) @binding(5) var<storage, read> inverse_binds: array<mat4x4f>; // model space to each joint's bind space
// The Frame's joint matrices (RenderFrame::joint_matrices): each joint's model-space affine matrix as three rows.
@group(0) @binding(6) var<storage, read> palette: array<vec4f>;
@group(0) @binding(7) var<storage, read_write> posed: array<f32>;

const kWorkgroupSize: u32 = 64u; // the Renderer dispatches ceil(vertex_count / 64) workgroups

// Joint `j`'s skinning matrix: from the bind pose to where the joint's pose puts it, in model space.
fn joint_matrix(j: u32) -> mat4x4f {
	let joint = min(j, skin.joint_count - 1u);
	let row = (skin.joint_offset + joint) * 3u;
	let pose = transpose(mat4x4f(palette[row], palette[row + 1u], palette[row + 2u], vec4f(0.0, 0.0, 0.0, 1.0)));
	return pose * inverse_binds[joint];
}

fn bind_position(v: u32) -> vec3f {
	return vec3f(positions[v * 3u], positions[v * 3u + 1u], positions[v * 3u + 2u]);
}

fn bind_normal(v: u32) -> vec3f {
	return vec3f(normals[v * 3u], normals[v * 3u + 1u], normals[v * 3u + 2u]);
}

fn write_vec3(at: u32, value: vec3f) {
	posed[at] = value.x;
	posed[at + 1u] = value.y;
	posed[at + 2u] = value.z;
}

@compute @workgroup_size(kWorkgroupSize)
fn cs_main(@builtin(global_invocation_id) id: vec3u) {
	let v = id.x;
	if (v >= skin.vertex_count) {
		return;
	}
	var position = bind_position(v);
	var normal = bind_normal(v);
	let packed = vec2u(joints[v * 2u], joints[v * 2u + 1u]);
	let indices = vec4u(packed.x & 0xFFFFu, packed.x >> 16u, packed.y & 0xFFFFu, packed.y >> 16u);
	let weight = weights[v];
	let total = weight.x + weight.y + weight.z + weight.w;
	// A vertex no joint weighs on (a static node's, in a skinned file) stays where the bind pose put it.
	if (total > 0.0) {
		var m = mat4x4f();
		for (var k = 0u; k < 4u; k++) {
			if (weight[k] > 0.0) {
				m += joint_matrix(indices[k]) * weight[k];
			}
		}
		m *= 1.0 / total;
		position = (m * vec4f(position, 1.0)).xyz;
		// Through the blended matrix itself, not its inverse transpose: exact for rotation and uniform scale, which
		// joints carry; a joint scaled unevenly skews its normals a little.
		let turned = (m * vec4f(normal, 0.0)).xyz;
		normal = select(normal, normalize(turned), dot(turned, turned) > 0.0);
	}
	write_vec3(skin.out_base + v * 3u, position);
	write_vec3(skin.out_base + (skin.vertex_count + v) * 3u, normal);
}
