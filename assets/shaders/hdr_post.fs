// PROTOTYPE (render-pipeline map, ticket "HDR look"): throwaway, never merged.
// Every post pass of the HDR prototype in one fragment shader, chosen by `pass`, over raylib's default vertex stage.
// Passes read by gl_FragCoord, so render-texture flips never matter.
#include "hdr_curves.glsl"

uniform int pass; // 0 clear, 1 resolve, 2 log luma, 3 adapt, 4 bloom down, 5 bloom up, 6 tone map
uniform vec2 targetSize;
uniform sampler2D src;   // the pass's input
uniform sampler2D bloom; // tone map: the bloom chain's top mip

uniform vec4 clearColor;  // 0
uniform int resolveMode;  // 1: 0 box (hardware MSAA), 1 Karis (luma-weighted)
uniform float lumaLod;    // 3: the 1x1 mip of the luma texture
uniform int exposureMode; // 3: 0 manual, 1 auto
uniform float manualEv, evComp, minEv, maxEv, adaptRate, dt;
uniform vec2 srcTexel;    // 4, 5
uniform int firstDown;    // 4: Karis-average the 13 taps, and threshold in that mode
uniform int bloomMode;    // 4, 6: 0 off, 1 threshold + add, 2 energy-conserving mix
uniform float threshold, knee, bloomStrength, bloomRadius, bloomMips;
uniform int splitCurve;   // 6: -1 off, else the right half's curve
uniform int sceneScale;   // 6: 2 when src is the 2x supersampled target (reference resolve)
uniform int viewMode;     // 6: 0 image, 1 bloom only, 2 false-color exposed luminance

out vec4 finalColor;

vec3 Tap(vec2 uv) { return texture(src, uv).rgb; }

vec3 FalseColor(float l) {
	// Stops around middle gray: blue under -2, green at 0, yellow at +2, red at +3 (clips with clamp), magenta past +5.
	float ev = log2(max(l, 1e-6) / 0.18);
	if (ev < -4.0) return vec3(0.0, 0.0, 0.25);
	if (ev < -2.0) return vec3(0.0, 0.2, 0.8);
	if (ev < -0.5) return vec3(0.1, 0.5, 0.6);
	if (ev < 0.5) return vec3(0.2, 0.8, 0.2);
	if (ev < 2.0) return vec3(0.6, 0.8, 0.2);
	if (ev < 2.5) return vec3(1.0, 0.9, 0.1);
	if (ev < 5.0) return vec3(1.0, 0.2, 0.1);
	return vec3(1.0, 0.0, 1.0);
}

vec3 Shade(vec3 c, vec3 b, int curve, float e) {
	if (bloomMode == 1) c += b * bloomStrength;
	if (bloomMode == 2) c = mix(c, b, bloomStrength);
	if (viewMode == 1) c = b;
	if (viewMode == 2) return FalseColor(HdrLuma(c * e));
	return HdrEncode(ToneMap(c * e, curve));
}

void main() {
	vec2 uv = gl_FragCoord.xy / targetSize;
	if (pass == 0) {
		finalColor = vec4(HdrUnlit(HdrLinearize(clearColor.rgb)), 1.0);
	} else if (pass == 1) {
		ivec2 p = ivec2(gl_FragCoord.xy) * 2;
		float e = HdrExposure();
		vec3 sum = vec3(0.0);
		float wsum = 0.0;
		for (int i = 0; i < 4; ++i) {
			vec3 c = texelFetch(src, p + ivec2(i & 1, i >> 1), 0).rgb;
			float w = resolveMode == 1 ? 1.0 / (1.0 + HdrLuma(c * e)) : 1.0;
			sum += c * w;
			wsum += w;
		}
		finalColor = vec4(sum / wsum, 1.0);
	} else if (pass == 2) {
		finalColor = vec4(log2(max(HdrLuma(Tap(uv)), 1e-4)), 0.0, 0.0, 1.0);
	} else if (pass == 3) {
		float target;
		if (exposureMode == 0) {
			target = manualEv;
		} else {
			float avgLog = textureLod(src, vec2(0.5), lumaLod).r;
			target = clamp(log2(0.18) - avgLog, minEv, maxEv) + evComp;
		}
		float prev = log2(max(texelFetch(hdrExposure, ivec2(0), 0).r, 1e-6));
		float k = exposureMode == 0 ? 1.0 : 1.0 - exp(-dt * adaptRate);
		finalColor = vec4(exp2(mix(prev, target, k)), 0.0, 0.0, 1.0);
	} else if (pass == 4) {
		float x = srcTexel.x, y = srcTexel.y;
		vec3 a = Tap(uv + vec2(-2.0 * x, 2.0 * y)), b = Tap(uv + vec2(0.0, 2.0 * y)), c = Tap(uv + vec2(2.0 * x, 2.0 * y));
		vec3 d = Tap(uv + vec2(-2.0 * x, 0.0)), e = Tap(uv), f = Tap(uv + vec2(2.0 * x, 0.0));
		vec3 g = Tap(uv + vec2(-2.0 * x, -2.0 * y)), h = Tap(uv + vec2(0.0, -2.0 * y)), i = Tap(uv + vec2(2.0 * x, -2.0 * y));
		vec3 j = Tap(uv + vec2(-x, y)), k = Tap(uv + vec2(x, y)), l = Tap(uv + vec2(-x, -y)), m = Tap(uv + vec2(x, -y));
		vec3 down;
		float ex = HdrExposure();
		if (firstDown == 1) {
			// Karis average of the five 2x2 groups, so one bright texel can't flicker a whole bloom tile.
			vec3 groups[5] = vec3[5]((a + b + d + e) * 0.25, (b + c + e + f) * 0.25, (d + e + g + h) * 0.25,
				(e + f + h + i) * 0.25, (j + k + l + m) * 0.25);
			float weights[5] = float[5](0.125, 0.125, 0.125, 0.125, 0.5);
			vec3 sum = vec3(0.0);
			float wsum = 0.0;
			for (int n = 0; n < 5; ++n) {
				float w = weights[n] / (1.0 + HdrLuma(groups[n] * ex));
				sum += groups[n] * w;
				wsum += w;
			}
			down = sum / wsum;
			if (bloomMode == 1) {
				float br = max(down.r, max(down.g, down.b)) * ex;
				float soft = clamp(br - threshold + knee, 0.0, 2.0 * knee);
				soft = soft * soft / (4.0 * knee + 1e-5);
				down *= max(soft, br - threshold) / max(br, 1e-5);
			}
		} else {
			down = e * 0.125 + (a + c + g + i) * 0.03125 + (b + d + f + h) * 0.0625 + (j + k + l + m) * 0.125;
		}
		finalColor = vec4(max(down, 0.0), 1.0);
	} else if (pass == 5) {
		float x = srcTexel.x * bloomRadius, y = srcTexel.y * bloomRadius;
		vec3 up = Tap(uv) * 4.0;
		up += (Tap(uv + vec2(0.0, y)) + Tap(uv + vec2(-x, 0.0)) + Tap(uv + vec2(x, 0.0)) + Tap(uv + vec2(0.0, -y))) * 2.0;
		up += Tap(uv + vec2(-x, y)) + Tap(uv + vec2(x, y)) + Tap(uv + vec2(-x, -y)) + Tap(uv + vec2(x, -y));
		finalColor = vec4(up / 16.0, 1.0);
	} else {
		vec3 b = bloomMode > 0 ? texture(bloom, uv).rgb / bloomMips : vec3(0.0);
		bool right = splitCurve >= 0 && gl_FragCoord.x > targetSize.x * 0.5;
		int curve = right ? splitCurve : toneCurve;
		float e = HdrExposure();
		vec3 outc;
		if (sceneScale == 2) { // reference: tone map every sample, then average
			ivec2 p = ivec2(gl_FragCoord.xy) * 2;
			outc = vec3(0.0);
			for (int i = 0; i < 4; ++i) outc += Shade(texelFetch(src, p + ivec2(i & 1, i >> 1), 0).rgb, b, curve, e);
			outc *= 0.25;
		} else {
			outc = Shade(texelFetch(src, ivec2(gl_FragCoord.xy), 0).rgb, b, curve, e);
		}
		if (splitCurve >= 0 && abs(gl_FragCoord.x - targetSize.x * 0.5) < 1.0) outc = vec3(1.0);
		finalColor = vec4(outc, 1.0);
	}
}
