// PROTOTYPE (render-pipeline map, ticket "HDR look"): throwaway, never merged.
// The tone curves under test, their inverses, and the helpers lit shaders and the post passes share.
// Curves: 0 clamp (today), 1 Reinhard, 2 ACES fitted (Narkowicz), 3 Khronos PBR Neutral, 4 AgX (minimal), 5 Hable,
// 6 Khronos PBR Neutral without its desaturation (so every output color has an input).
// Every curve maps exposed linear radiance to display-linear [0,1]; HdrEncode then applies the 2.2 gamma.

uniform float hdrOn;     // 0: raylib as today, the helpers below are identities
uniform float hdrLinear; // 1: colors are sRGB-decoded and lit in linear space
uniform int toneCurve;
uniform sampler2D hdrExposure; // 1x1, r = the exposure multiplier the tone map uses this Frame

float HdrLuma(vec3 c) { return dot(c, vec3(0.2126, 0.7152, 0.0722)); }

vec3 HdrLinearize(vec3 c) { return (hdrOn > 0.5 && hdrLinear > 0.5) ? pow(max(c, 0.0), vec3(2.2)) : c; }
vec3 HdrEncode(vec3 c) { return hdrLinear > 0.5 ? pow(clamp(c, 0.0, 1.0), vec3(1.0 / 2.2)) : clamp(c, 0.0, 1.0); }
float HdrExposure() { return hdrOn > 0.5 ? texelFetch(hdrExposure, ivec2(0), 0).r : 1.0; }

// --- ACES fitted (Narkowicz 2015), with his 0.6 input scale folded in ---
vec3 AcesFwd(vec3 x) {
	x *= 0.6;
	return clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);
}
vec3 AcesInv(vec3 y) {
	y = clamp(y, 0.0, 0.9999);
	vec3 a = 2.43 * y - 2.51;
	vec3 b = 0.59 * y - 0.03;
	vec3 c = 0.14 * y;
	return ((-b - sqrt(b * b - 4.0 * a * c)) / (2.0 * a)) / 0.6;
}

// --- Hable / Uncharted 2, exposure bias 2, white point 11.2 ---
const float kHA = 0.15, kHB = 0.50, kHC = 0.10, kHD = 0.20, kHE = 0.02, kHF = 0.30, kHW = 11.2;
vec3 HablePartial(vec3 x) { return ((x * (kHA * x + kHC * kHB) + kHD * kHE) / (x * (kHA * x + kHB) + kHD * kHF)) - kHE / kHF; }
float HableWhite() { return (((kHW * (kHA * kHW + kHC * kHB) + kHD * kHE) / (kHW * (kHA * kHW + kHB) + kHD * kHF)) - kHE / kHF); }
vec3 HableFwd(vec3 x) { return clamp(HablePartial(2.0 * x) / HableWhite(), 0.0, 1.0); }
vec3 HableInv(vec3 y) {
	vec3 yy = clamp(y, 0.0, 0.9999) * HableWhite() + kHE / kHF;
	vec3 qa = kHA * (yy - 1.0);
	vec3 qb = kHB * (yy - kHC);
	vec3 qc = kHD * (kHF * yy - kHE);
	return ((-qb - sqrt(max(qb * qb - 4.0 * qa * qc, 0.0))) / (2.0 * qa)) / 2.0;
}

// --- Khronos PBR Neutral (2024) ---
const float kNStart = 0.8 - 0.04;
const float kNDesat = 0.15;
vec3 NeutralFwd(vec3 color, float desat) {
	float x = min(color.r, min(color.g, color.b));
	float offset = x < 0.08 ? x - 6.25 * x * x : 0.04;
	color -= offset;
	float peak = max(color.r, max(color.g, color.b));
	if (peak < kNStart) return color;
	float d = 1.0 - kNStart;
	float newPeak = 1.0 - d * d / (peak + d - kNStart);
	color *= newPeak / peak;
	float g = 1.0 - 1.0 / (desat * (peak - newPeak) + 1.0);
	return mix(color, vec3(newPeak), g);
}
vec3 NeutralInv(vec3 c, float desat) {
	c = clamp(c, 0.0, 0.9999);
	float np = max(c.r, max(c.g, c.b));
	if (np >= kNStart) {
		float d = 1.0 - kNStart;
		float peak = d * d / (1.0 - np) - d + kNStart;
		float g = 1.0 - 1.0 / (desat * (peak - np) + 1.0);
		c = (c - np * g) / max(1.0 - g, 1e-6);
		c *= peak / np;
	}
	float m = min(c.r, min(c.g, c.b));
	float x = m < 0.04 ? sqrt(max(m, 0.0) / 6.25) : m + 0.04;
	float offset = x < 0.08 ? x - 6.25 * x * x : 0.04;
	return c + offset;
}

// --- AgX, minimal fit (bwrensch), no look ---
const mat3 kAgxIn = mat3(0.842479062253094, 0.0423282422610123, 0.0423756549057051, 0.0784335999999992, 0.878468636469772,
	0.0784336, 0.0792237451477643, 0.0791661274605434, 0.879142973793104);
const mat3 kAgxOut = mat3(1.19687900512017, -0.0528968517574562, -0.0529716355144438, -0.0980208811401368, 1.15190312990417,
	-0.0980434501171241, -0.0990297440797205, -0.0989611768448433, 1.15107367264116);
const float kAgxMinEv = -12.47393, kAgxMaxEv = 4.026069;
vec3 AgxPoly(vec3 x) {
	vec3 x2 = x * x;
	vec3 x4 = x2 * x2;
	return 15.5 * x4 * x2 - 40.14 * x4 * x + 31.96 * x4 - 6.868 * x2 * x + 0.4298 * x2 + 0.1191 * x - 0.00232;
}
vec3 AgxFwd(vec3 c) {
	vec3 v = kAgxIn * max(c, 0.0);
	v = clamp(log2(max(v, 1e-10)), kAgxMinEv, kAgxMaxEv);
	v = (v - kAgxMinEv) / (kAgxMaxEv - kAgxMinEv);
	v = AgxPoly(v);
	v = kAgxOut * v;
	return clamp(pow(max(v, 0.0), vec3(2.2)), 0.0, 1.0);
}
vec3 AgxInv(vec3 y) {
	vec3 p = kAgxIn * pow(clamp(y, 0.0, 0.9999), vec3(1.0 / 2.2));
	vec3 lo = vec3(0.0), hi = vec3(1.0);
	for (int i = 0; i < 24; ++i) { // the polynomial rises on [0,1]: bisect each channel
		vec3 mid = 0.5 * (lo + hi);
		bvec3 below = lessThan(AgxPoly(mid), p);
		lo = mix(lo, mid, vec3(below));
		hi = mix(mid, hi, vec3(below));
	}
	vec3 v = exp2(0.5 * (lo + hi) * (kAgxMaxEv - kAgxMinEv) + kAgxMinEv);
	return inverse(kAgxIn) * v;
}

vec3 ToneMap(vec3 x, int curve) {
	x = max(x, 0.0);
	if (curve == 1) return x / (1.0 + x);
	if (curve == 2) return AcesFwd(x);
	if (curve == 3) return clamp(NeutralFwd(x, kNDesat), 0.0, 1.0);
	if (curve == 6) return clamp(NeutralFwd(x, 0.0), 0.0, 1.0);
	if (curve == 4) return AgxFwd(x);
	if (curve == 5) return HableFwd(x);
	return clamp(x, 0.0, 1.0);
}

vec3 InverseToneMap(vec3 y, int curve) {
	if (curve == 1) { y = clamp(y, 0.0, 0.9999); return y / (1.0 - y); }
	if (curve == 2) return AcesInv(y);
	if (curve == 3) return NeutralInv(y, kNDesat);
	if (curve == 6) return NeutralInv(y, 0.0);
	if (curve == 4) return AgxInv(y);
	if (curve == 5) return HableInv(y);
	return y;
}

// What an unlit draw writes so the tone map hands its (linearized) color back unchanged.
vec3 HdrUnlit(vec3 linearColor) {
	if (hdrOn < 0.5) return linearColor;
	return InverseToneMap(linearColor, toneCurve) / HdrExposure();
}
