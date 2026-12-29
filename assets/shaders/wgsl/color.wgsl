// Color math shared by every pass. Colors are linear unless named srgb. The CPU's copies are core/srgb.hpp and
// render/tone_curve.hpp, which say what the curve does: change them together.

// An sRGB-encoded color (0..1), such as a texel of a shader's own color texture, as linear light.
fn srgb_to_linear(srgb: vec3f) -> vec3f {
	return select(pow((srgb + 0.055) / 1.055, vec3f(2.4)), srgb / 12.92, srgb <= vec3f(0.04045));
}

fn linear_to_srgb(color: vec3f) -> vec3f {
	return select(1.055 * pow(color, vec3f(1.0 / 2.4)) - 0.055, color * 12.92, color <= vec3f(0.0031308));
}

const kToneMapKnee = 0.76;
const kToneMapRoom = 1.0 - kToneMapKnee;
const kToneMapWhite = 0.997;
// The brightest a pass writes: past what the color target's half floats hold is infinity, which the curve can't map.
// assets::kBrightestLight is the same limit for an image's light: change them together.
const kBrightest = 65000.0;

fn tone_map(color: vec3f, desaturation: f32) -> vec3f {
	let peak = max(color.r, max(color.g, color.b));
	if (peak < kToneMapKnee) {
		return color;
	}
	let shown = 1.0 - kToneMapRoom * kToneMapRoom / (peak + kToneMapRoom - kToneMapKnee);
	let toward_white = 1.0 - 1.0 / (desaturation * (peak - shown) + 1.0);
	return mix(color * (shown / peak), vec3f(shown), toward_white);
}

// What to write so that `shown` (0..1) reaches the screen unchanged under `exposure` (a scale) at desaturation 0.
fn inverse_tone_map(shown: vec3f, exposure: f32) -> vec3f {
	let color = clamp(shown, vec3f(0.0), vec3f(kToneMapWhite));
	let peak = max(color.r, max(color.g, color.b));
	if (peak < kToneMapKnee) {
		return color / exposure;
	}
	let light = kToneMapRoom * kToneMapRoom / (1.0 - peak) + kToneMapKnee - kToneMapRoom;
	return color * (light / (peak * exposure));
}
