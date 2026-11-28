// PROTOTYPE (render-pipeline map, ticket "HDR look"): throwaway, never merged. See hdr_prototype.hpp.
#include "hdr_prototype.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <format>
#include <string>

#include <glm/glm.hpp>
#include <imgui.h>
#include <raylib.h>
#include <rlgl.h>
#include <spdlog/spdlog.h>

#include "engine/platform/shader_source.hpp"

namespace engine::platform::hdrproto {
namespace {

constexpr int kExposureUnit = 15; // above the clustered lights' 12 to 14
constexpr int kMaxBloomMips = 8;
constexpr int kLumaSize = 256;
constexpr std::array kCurveNames{"Clamp (today)", "Reinhard", "ACES fitted", "Khronos PBR Neutral", "AgX", "Hable", "Neutral, no desat"};

struct Settings {
	bool on = true;
	bool linear = false;
	int curve = 0;
	int split = -1; // -1 off
	int exposure_mode = 0; // 0 manual, 1 auto
	float manual_ev = 0.0F;
	float ev_comp = 0.0F;
	float min_ev = -4.0F;
	float max_ev = 4.0F;
	float adapt_rate = 1.5F;
	int bloom_mode = 0; // 0 off, 1 threshold, 2 energy-conserving
	float bloom_strength = 0.04F;
	float threshold = 1.0F;
	float knee = 0.5F;
	int bloom_mips = 6;
	float bloom_radius = 1.0F;
	int resolve = 0; // 0 none (1x), 1 2x box, 2 2x Karis, 3 2x reference
	float dir_scale = 1.0F;
	float point_scale = 1.0F;
	float ambient_scale = 1.0F;
	int view = 0;
};

Settings g_s;
Shader g_post{};
bool g_ready = false;
int g_cw = 0;
int g_ch = 0;
int g_built_scale = 0;
RenderTexture2D g_hdr{};
RenderTexture2D g_scene{}; // 1x resolve of a 2x g_hdr
RenderTexture2D g_luma{};
std::array<RenderTexture2D, 2> g_expo{};
int g_cur = 0;
std::array<RenderTexture2D, kMaxBloomMips> g_bloom{};
bool g_in_scene = false;
float g_frame_ms = 0.0F;
float g_exposure_readback = 1.0F;

int Scale() { return g_s.on && g_s.resolve > 0 ? 2 : 1; }

RenderTexture2D LoadHdrTarget(const int w, const int h, const bool depth) {
	RenderTexture2D t{};
	t.id = rlLoadFramebuffer();
	rlEnableFramebuffer(t.id);
	t.texture = {
		.id = rlLoadTexture(nullptr, w, h, PIXELFORMAT_UNCOMPRESSED_R16G16B16A16, 1),
		.width = w,
		.height = h,
		.mipmaps = 1,
		.format = PIXELFORMAT_UNCOMPRESSED_R16G16B16A16,
	};
	rlFramebufferAttach(t.id, t.texture.id, RL_ATTACHMENT_COLOR_CHANNEL0, RL_ATTACHMENT_TEXTURE2D, 0);
	if (depth) {
		t.depth = {.id = rlLoadTextureDepth(w, h, true), .width = w, .height = h, .mipmaps = 1, .format = 19};
		rlFramebufferAttach(t.id, t.depth.id, RL_ATTACHMENT_DEPTH, RL_ATTACHMENT_RENDERBUFFER, 0);
	}
	if (!rlFramebufferComplete(t.id)) spdlog::warn("[HDR proto] framebuffer {}x{} incomplete", w, h);
	rlDisableFramebuffer();
	SetTextureFilter(t.texture, TEXTURE_FILTER_BILINEAR);
	SetTextureWrap(t.texture, TEXTURE_WRAP_CLAMP);
	return t;
}

void Unload(RenderTexture2D& t) {
	if (t.id != 0) UnloadRenderTexture(t);
	t = {};
}

void EnsureTargets() {
	const int scale = Scale();
	if (scale == g_built_scale) return;
	Unload(g_hdr);
	Unload(g_scene);
	g_hdr = LoadHdrTarget(g_cw * scale, g_ch * scale, true);
	if (scale == 2) g_scene = LoadHdrTarget(g_cw, g_ch, false);
	g_built_scale = scale;
}

// --- uniforms, by name (a prototype can afford the lookups) ---
void SetF(const Shader& sh, const char* name, const float v) {
	const int loc = GetShaderLocation(sh, name);
	if (loc >= 0) SetShaderValue(sh, loc, &v, SHADER_UNIFORM_FLOAT);
}
void SetI(const Shader& sh, const char* name, const int v) {
	const int loc = GetShaderLocation(sh, name);
	if (loc >= 0) SetShaderValue(sh, loc, &v, SHADER_UNIFORM_INT);
}
void SetV2(const Shader& sh, const char* name, const float x, const float y) {
	const int loc = GetShaderLocation(sh, name);
	const float v[2] = {x, y};
	if (loc >= 0) SetShaderValue(sh, loc, v, SHADER_UNIFORM_VEC2);
}
void SetTex(const Shader& sh, const char* name, const Texture2D& t) {
	const int loc = GetShaderLocation(sh, name);
	if (loc >= 0) SetShaderValueTexture(sh, loc, t);
}

void CommonUniforms() {
	SetF(g_post, "hdrOn", 1.0F);
	SetF(g_post, "hdrLinear", g_s.linear ? 1.0F : 0.0F);
	SetI(g_post, "toneCurve", g_s.curve);
	SetTex(g_post, "hdrExposure", g_expo[g_cur].texture);
}

// One full-target draw of hdr_post.fs. `set` uploads the pass's own uniforms; the shader is bound while it runs.
template <class Fn> void Pass(const RenderTexture2D& dst, const int pass, Fn set, const bool additive = false) {
	BeginTextureMode(dst);
	if (additive) {
		BeginBlendMode(BLEND_ADDITIVE);
	} else {
		rlDisableColorBlend();
	}
	BeginShaderMode(g_post);
	SetI(g_post, "pass", pass);
	SetV2(g_post, "targetSize", static_cast<float>(dst.texture.width), static_cast<float>(dst.texture.height));
	CommonUniforms();
	set();
	DrawRectangle(0, 0, dst.texture.width, dst.texture.height, WHITE);
	EndShaderMode();
	if (additive) {
		EndBlendMode();
	} else {
		rlEnableColorBlend();
	}
}

float HalfToFloat(const uint16_t h) {
	const uint32_t sign = (h & 0x8000U) << 16;
	const uint32_t exp = (h >> 10) & 0x1FU;
	const uint32_t mant = h & 0x3FFU;
	uint32_t bits = 0;
	if (exp == 0) {
		const float f = std::ldexp(static_cast<float>(mant), -24);
		return (sign != 0U) ? -f : f;
	}
	if (exp == 31) {
		bits = sign | 0x7F800000U | (mant << 13);
	} else {
		bits = sign | ((exp + 112U) << 23) | (mant << 13);
	}
	float f = 0.0F;
	std::memcpy(&f, &bits, sizeof f);
	return f;
}

// --- CPU copies of the curves, for the round-trip table (keep in step with hdr_curves.glsl) ---
using glm::vec3;
vec3 AcesFwd(vec3 x) {
	x *= 0.6F;
	return glm::clamp((x * (2.51F * x + 0.03F)) / (x * (2.43F * x + 0.59F) + 0.14F), 0.0F, 1.0F);
}
vec3 AcesInv(vec3 y) {
	y = glm::clamp(y, 0.0F, 0.9999F);
	const vec3 a = 2.43F * y - 2.51F;
	const vec3 b = 0.59F * y - 0.03F;
	const vec3 c = 0.14F * y;
	return ((-b - glm::sqrt(b * b - 4.0F * a * c)) / (2.0F * a)) / 0.6F;
}
constexpr float kHA = 0.15F, kHB = 0.50F, kHC = 0.10F, kHD = 0.20F, kHE = 0.02F, kHF = 0.30F, kHW = 11.2F;
vec3 HablePartial(const vec3 x) {
	return ((x * (kHA * x + kHC * kHB) + kHD * kHE) / (x * (kHA * x + kHB) + kHD * kHF)) - kHE / kHF;
}
float HableWhite() { return HablePartial(vec3(kHW)).x; }
vec3 HableFwd(const vec3 x) { return glm::clamp(HablePartial(2.0F * x) / HableWhite(), 0.0F, 1.0F); }
vec3 HableInv(const vec3 y) {
	const vec3 yy = glm::clamp(y, 0.0F, 0.9999F) * HableWhite() + kHE / kHF;
	const vec3 qa = kHA * (yy - 1.0F);
	const vec3 qb = kHB * (yy - kHC);
	const vec3 qc = kHD * (kHF * yy - kHE);
	return ((-qb - glm::sqrt(glm::max(qb * qb - 4.0F * qa * qc, 0.0F))) / (2.0F * qa)) / 2.0F;
}
constexpr float kNStart = 0.8F - 0.04F;
constexpr float kNDesat = 0.15F;
float Max3(const vec3 c) { return std::max({c.r, c.g, c.b}); }
float Min3(const vec3 c) { return std::min({c.r, c.g, c.b}); }
vec3 NeutralFwd(vec3 color, const float desat) {
	const float x = Min3(color);
	const float offset = x < 0.08F ? x - 6.25F * x * x : 0.04F;
	color -= offset;
	const float peak = Max3(color);
	if (peak < kNStart) return color;
	const float d = 1.0F - kNStart;
	const float new_peak = 1.0F - d * d / (peak + d - kNStart);
	color *= new_peak / peak;
	const float g = 1.0F - 1.0F / (desat * (peak - new_peak) + 1.0F);
	return glm::mix(color, vec3(new_peak), g);
}
vec3 NeutralInv(vec3 c, const float desat) {
	c = glm::clamp(c, 0.0F, 0.9999F);
	const float np = Max3(c);
	if (np >= kNStart) {
		const float d = 1.0F - kNStart;
		const float peak = d * d / (1.0F - np) - d + kNStart;
		const float g = 1.0F - 1.0F / (desat * (peak - np) + 1.0F);
		c = (c - np * g) / std::max(1.0F - g, 1e-6F);
		c *= peak / np;
	}
	const float m = Min3(c);
	const float x = m < 0.04F ? std::sqrt(std::max(m, 0.0F) / 6.25F) : m + 0.04F;
	const float offset = x < 0.08F ? x - 6.25F * x * x : 0.04F;
	return c + offset;
}
const glm::mat3 kAgxIn(0.842479062253094F, 0.0423282422610123F, 0.0423756549057051F, 0.0784335999999992F,
	0.878468636469772F, 0.0784336F, 0.0792237451477643F, 0.0791661274605434F, 0.879142973793104F);
const glm::mat3 kAgxOut(1.19687900512017F, -0.0528968517574562F, -0.0529716355144438F, -0.0980208811401368F,
	1.15190312990417F, -0.0980434501171241F, -0.0990297440797205F, -0.0989611768448433F, 1.15107367264116F);
constexpr float kAgxMinEv = -12.47393F, kAgxMaxEv = 4.026069F;
vec3 AgxPoly(const vec3 x) {
	const vec3 x2 = x * x;
	const vec3 x4 = x2 * x2;
	return 15.5F * x4 * x2 - 40.14F * x4 * x + 31.96F * x4 - 6.868F * x2 * x + 0.4298F * x2 + 0.1191F * x - 0.00232F;
}
vec3 AgxFwd(const vec3 c) {
	vec3 v = kAgxIn * glm::max(c, 0.0F);
	v = glm::clamp(glm::log2(glm::max(v, 1e-10F)), kAgxMinEv, kAgxMaxEv);
	v = (v - kAgxMinEv) / (kAgxMaxEv - kAgxMinEv);
	v = kAgxOut * AgxPoly(v);
	return glm::clamp(glm::pow(glm::max(v, 0.0F), vec3(2.2F)), 0.0F, 1.0F);
}
vec3 AgxInv(const vec3 y) {
	const vec3 p = kAgxIn * glm::pow(glm::clamp(y, 0.0F, 0.9999F), vec3(1.0F / 2.2F));
	vec3 lo(0.0F);
	vec3 hi(1.0F);
	for (int i = 0; i < 24; ++i) {
		const vec3 mid = 0.5F * (lo + hi);
		const vec3 poly = AgxPoly(mid);
		for (int k = 0; k < 3; ++k) (poly[k] < p[k] ? lo[k] : hi[k]) = mid[k];
	}
	const vec3 v = glm::exp2(0.5F * (lo + hi) * (kAgxMaxEv - kAgxMinEv) + kAgxMinEv);
	return glm::inverse(kAgxIn) * v;
}
vec3 Tone(vec3 x, const int curve) {
	x = glm::max(x, 0.0F);
	switch (curve) {
		case 1: return x / (1.0F + x);
		case 2: return AcesFwd(x);
		case 3: return glm::clamp(NeutralFwd(x, kNDesat), 0.0F, 1.0F);
		case 6: return glm::clamp(NeutralFwd(x, 0.0F), 0.0F, 1.0F);
		case 4: return AgxFwd(x);
		case 5: return HableFwd(x);
		default: return glm::clamp(x, 0.0F, 1.0F);
	}
}
vec3 InvTone(vec3 y, const int curve) {
	switch (curve) {
		case 1: y = glm::clamp(y, 0.0F, 0.9999F); return y / (1.0F - y);
		case 2: return AcesInv(y);
		case 3: return NeutralInv(y, kNDesat);
		case 6: return NeutralInv(y, 0.0F);
		case 4: return AgxInv(y);
		case 5: return HableInv(y);
		default: return y;
	}
}

struct CurveStats {
	float max_err_levels = 0.0F; // worst |Tone(Inv(c)) - c| over the sRGB cube, in 8-bit sRGB levels
	float white90 = 0.0F;        // the radiance an unlit sRGB 0.9 gray writes
	float white99 = 0.0F;        // ... and 0.99
	float mid_gray_out = 0.0F;   // sRGB output of linear 0.18
};
std::array<CurveStats, kCurveNames.size()> ComputeStats() {
	std::array<CurveStats, kCurveNames.size()> out{};
	for (size_t c = 0; c < kCurveNames.size(); ++c) {
		CurveStats& st = out[c];
		constexpr int kN = 24;
		for (int r = 0; r < kN; ++r) {
			for (int g = 0; g < kN; ++g) {
				for (int b = 0; b < kN; ++b) {
					const vec3 enc = vec3(r, g, b) / static_cast<float>(kN - 1) * 0.99F;
					const vec3 lin = glm::pow(enc, vec3(2.2F));
					const vec3 back = glm::pow(Tone(InvTone(lin, static_cast<int>(c)), static_cast<int>(c)), vec3(1.0F / 2.2F));
					st.max_err_levels = std::max(st.max_err_levels, Max3(glm::abs(back - enc)) * 255.0F);
				}
			}
		}
		st.white90 = InvTone(vec3(std::pow(0.9F, 2.2F)), static_cast<int>(c)).x;
		st.white99 = InvTone(vec3(std::pow(0.99F, 2.2F)), static_cast<int>(c)).x;
		st.mid_gray_out = std::pow(Tone(vec3(0.18F), static_cast<int>(c)).x, 1.0F / 2.2F);
	}
	return out;
}

void ApplyPreset(const int preset) {
	g_s = Settings{};
	if (preset == 0) return; // today
	g_s.linear = true;
	g_s.exposure_mode = 1;
	g_s.bloom_mode = 2;
	g_s.bloom_strength = 0.04F;
	g_s.resolve = 2;
	g_s.curve = preset == 1 ? 3 : preset == 2 ? 4 : 2;
}

// HDR_PROTO="preset=1 curve=3 bloom=1 ..." sets the start-up state, for scripted screenshots.
void ApplyEnv() {
	const char* env = std::getenv("HDR_PROTO");
	if (env == nullptr) return;
	std::string all(env);
	size_t pos = 0;
	while (pos < all.size()) {
		size_t end = all.find(' ', pos);
		if (end == std::string::npos) end = all.size();
		const std::string kv = all.substr(pos, end - pos);
		pos = end + 1;
		const size_t eq = kv.find('=');
		if (eq == std::string::npos) continue;
		const std::string k = kv.substr(0, eq);
		const float v = std::strtof(kv.c_str() + eq + 1, nullptr);
		const int i = static_cast<int>(v);
		if (k == "preset") ApplyPreset(i);
		else if (k == "on") g_s.on = i != 0;
		else if (k == "linear") g_s.linear = i != 0;
		else if (k == "curve") g_s.curve = i;
		else if (k == "split") g_s.split = i;
		else if (k == "exposure") g_s.exposure_mode = i;
		else if (k == "ev") g_s.manual_ev = v;
		else if (k == "comp") g_s.ev_comp = v;
		else if (k == "bloom") g_s.bloom_mode = i;
		else if (k == "strength") g_s.bloom_strength = v;
		else if (k == "threshold") g_s.threshold = v;
		else if (k == "mips") g_s.bloom_mips = i;
		else if (k == "resolve") g_s.resolve = i;
		else if (k == "dir") g_s.dir_scale = v;
		else if (k == "point") g_s.point_scale = v;
		else if (k == "ambient") g_s.ambient_scale = v;
		else if (k == "view") g_s.view = i;
	}
}

} // namespace

void Init(const int canvas_width, const int canvas_height) {
	g_cw = canvas_width;
	g_ch = canvas_height;
#if defined(__EMSCRIPTEN__)
	const std::string dir = "/assets/shaders/";
	constexpr auto header = "#version 300 es\nprecision highp float;\nprecision highp int;\nprecision highp sampler2D;\n";
#else
	const std::string dir = std::string(GetApplicationDirectory()) + "assets/shaders/";
	constexpr auto header = "#version 330\n";
#endif
	auto source = engine::platform::LoadShaderSource(dir + "hdr_post.fs", header);
	if (!source) {
		spdlog::warn("[HDR proto] {}", source.error());
		return;
	}
	g_post = LoadShaderFromMemory(nullptr, source->c_str());
	if (g_post.id == rlGetShaderIdDefault()) {
		spdlog::warn("[HDR proto] hdr_post.fs failed to compile");
		return;
	}
	g_luma = LoadHdrTarget(kLumaSize, kLumaSize, false);
	for (RenderTexture2D& e : g_expo) {
		e = LoadHdrTarget(1, 1, false);
		BeginTextureMode(e);
		ClearBackground({255, 0, 0, 255}); // exposure 1
		EndTextureMode();
	}
	for (int i = 0; i < kMaxBloomMips; ++i) {
		g_bloom[static_cast<size_t>(i)] = LoadHdrTarget(std::max(1, g_cw >> (i + 1)), std::max(1, g_ch >> (i + 1)), false);
	}
	ApplyEnv();
	g_ready = true;
	spdlog::info("[HDR proto] ready ({}x{})", g_cw, g_ch);
}

void Shutdown() {
	Unload(g_hdr);
	Unload(g_scene);
	Unload(g_luma);
	for (RenderTexture2D& e : g_expo) Unload(e);
	for (RenderTexture2D& b : g_bloom) Unload(b);
	if (g_ready) UnloadShader(g_post);
	g_ready = false;
	g_built_scale = 0;
}

void BeginScene(const Color clear) {
	if (!g_ready || !g_s.on) return;
	EnsureTargets();
	BeginTextureMode(g_hdr);
	ClearBackground(BLACK);
	rlDisableColorBlend();
	BeginShaderMode(g_post);
	SetI(g_post, "pass", 0);
	CommonUniforms();
	const float c[4] = {clear.r / 255.0F, clear.g / 255.0F, clear.b / 255.0F, 1.0F};
	SetShaderValue(g_post, GetShaderLocation(g_post, "clearColor"), c, SHADER_UNIFORM_VEC4);
	DrawRectangle(0, 0, g_hdr.texture.width, g_hdr.texture.height, WHITE);
	EndShaderMode();
	rlEnableColorBlend();
	rlActiveTextureSlot(kExposureUnit);
	rlEnableTexture(g_expo[static_cast<size_t>(g_cur)].texture.id);
	rlActiveTextureSlot(0);
	g_in_scene = true;
}

void EndScene(const RenderTexture2D& canvas) {
	if (!g_in_scene) return;
	g_in_scene = false;
	EndTextureMode();

	const bool ss = g_built_scale == 2;
	const bool reference = ss && g_s.resolve == 3;
	if (ss) {
		Pass(g_scene, 1, [&] {
			SetTex(g_post, "src", g_hdr.texture);
			SetI(g_post, "resolveMode", g_s.resolve == 2 ? 1 : 0);
		});
	}
	const RenderTexture2D& one = ss ? g_scene : g_hdr;

	Pass(g_luma, 2, [&] { SetTex(g_post, "src", one.texture); });
	rlGenTextureMipmaps(g_luma.texture.id, kLumaSize, kLumaSize, g_luma.texture.format, &g_luma.texture.mipmaps);
	SetTextureFilter(g_luma.texture, TEXTURE_FILTER_TRILINEAR);

	const int mips = std::clamp(g_s.bloom_mips, 1, kMaxBloomMips);
	if (g_s.bloom_mode > 0) {
		for (int i = 0; i < mips; ++i) {
			const Texture2D& src = i == 0 ? one.texture : g_bloom[static_cast<size_t>(i - 1)].texture;
			Pass(g_bloom[static_cast<size_t>(i)], 4, [&] {
				SetTex(g_post, "src", src);
				SetV2(g_post, "srcTexel", 1.0F / static_cast<float>(src.width), 1.0F / static_cast<float>(src.height));
				SetI(g_post, "firstDown", i == 0 ? 1 : 0);
				SetI(g_post, "bloomMode", g_s.bloom_mode);
				SetF(g_post, "threshold", g_s.threshold);
				SetF(g_post, "knee", std::max(g_s.knee, 1e-3F));
			});
		}
		for (int i = mips - 2; i >= 0; --i) {
			const Texture2D& src = g_bloom[static_cast<size_t>(i + 1)].texture;
			Pass(
				g_bloom[static_cast<size_t>(i)], 5,
				[&] {
					SetTex(g_post, "src", src);
					SetV2(g_post, "srcTexel", 1.0F / static_cast<float>(src.width), 1.0F / static_cast<float>(src.height));
					SetF(g_post, "bloomRadius", g_s.bloom_radius);
				},
				true
			);
		}
	}

	Pass(canvas, 6, [&] {
		SetTex(g_post, "src", reference ? g_hdr.texture : one.texture);
		SetTex(g_post, "bloom", g_bloom[0].texture);
		SetI(g_post, "bloomMode", g_s.bloom_mode);
		SetF(g_post, "bloomStrength", g_s.bloom_strength);
		SetF(g_post, "bloomMips", static_cast<float>(mips));
		SetI(g_post, "splitCurve", g_s.split);
		SetI(g_post, "sceneScale", reference ? 2 : 1);
		SetI(g_post, "viewMode", g_s.view);
	});

	const int next = 1 - g_cur;
	Pass(g_expo[static_cast<size_t>(next)], 3, [&] {
		SetTex(g_post, "src", g_luma.texture);
		SetF(g_post, "lumaLod", static_cast<float>(g_luma.texture.mipmaps - 1));
		SetI(g_post, "exposureMode", g_s.exposure_mode);
		SetF(g_post, "manualEv", g_s.manual_ev);
		SetF(g_post, "evComp", g_s.ev_comp);
		SetF(g_post, "minEv", g_s.min_ev);
		SetF(g_post, "maxEv", g_s.max_ev);
		SetF(g_post, "adaptRate", g_s.adapt_rate);
		SetF(g_post, "dt", GetFrameTime());
	});
	g_cur = next;

	BeginTextureMode(canvas);
}

int SceneWidth() { return g_cw * std::max(g_built_scale, 1); }
int SceneHeight() { return g_ch * std::max(g_built_scale, 1); }
float SceneScale() { return static_cast<float>(std::max(g_built_scale, 1)); }

void BindLit(const Shader& shader) {
	const bool on = g_ready && g_s.on;
	SetF(shader, "hdrOn", on ? 1.0F : 0.0F);
	SetF(shader, "hdrLinear", on && g_s.linear ? 1.0F : 0.0F);
	SetI(shader, "toneCurve", on ? g_s.curve : 0);
	SetF(shader, "hdrDirScale", on ? g_s.dir_scale : 1.0F);
	SetF(shader, "hdrPointScale", on ? g_s.point_scale : 1.0F);
	SetF(shader, "hdrAmbientScale", on ? g_s.ambient_scale : 1.0F);
	SetI(shader, "hdrExposure", kExposureUnit);
}

void DrawPanel() {
	static const auto stats = ComputeStats();
	g_frame_ms = g_frame_ms * 0.95F + GetFrameTime() * 1000.0F * 0.05F;
	if (g_ready && g_s.on) {
		if (void* px = rlReadTexturePixels(g_expo[static_cast<size_t>(g_cur)].texture.id, 1, 1, g_expo[0].texture.format)) {
			uint16_t h = 0;
			std::memcpy(&h, px, sizeof h);
			g_exposure_readback = HalfToFloat(h);
			MemFree(px);
		}
	}

	ImGui::SetNextWindowSize({420, 0}, ImGuiCond_FirstUseEver);
	if (!ImGui::Begin("HDR look (PROTOTYPE)")) {
		ImGui::End();
		return;
	}
	ImGui::Text("%.2f ms/frame (smoothed)  canvas %dx%d  scene x%d", g_frame_ms, g_cw, g_ch, std::max(g_built_scale, 1));
	ImGui::Checkbox("HDR path on (off = raylib as today)", &g_s.on);
	if (ImGui::Button("Today")) ApplyPreset(0);
	ImGui::SameLine();
	if (ImGui::Button("Neutral")) ApplyPreset(1);
	ImGui::SameLine();
	if (ImGui::Button("AgX")) ApplyPreset(2);
	ImGui::SameLine();
	if (ImGui::Button("ACES")) ApplyPreset(3);
	ImGui::SameLine();
	ImGui::TextDisabled("(presets: linear, auto EV, energy bloom, 2x Karis)");

	ImGui::SeparatorText("Tone map");
	ImGui::Checkbox("Linear lighting (sRGB-decoded colors)", &g_s.linear);
	ImGui::Combo("Curve", &g_s.curve, kCurveNames.data(), static_cast<int>(kCurveNames.size()));
	int split = g_s.split + 1;
	std::array<const char*, kCurveNames.size() + 1> split_names{"Off"};
	std::copy(kCurveNames.begin(), kCurveNames.end(), split_names.begin() + 1);
	if (ImGui::Combo("Right half", &split, split_names.data(), static_cast<int>(split_names.size()))) g_s.split = split - 1;
	std::array<float, 64> plot{};
	for (size_t i = 0; i < plot.size(); ++i) {
		const float ev = -6.0F + 12.0F * static_cast<float>(i) / static_cast<float>(plot.size() - 1);
		plot[i] = std::pow(Tone(vec3(0.18F * std::exp2(ev)), g_s.curve).x, 1.0F / 2.2F);
	}
	ImGui::PlotLines("##curve", plot.data(), static_cast<int>(plot.size()), 0, "sRGB out vs EV -6..+6 around 0.18", 0.0F, 1.0F, {0, 60});
	if (ImGui::BeginTable("curves", 5, ImGuiTableFlags_Borders | ImGuiTableFlags_SizingFixedFit)) {
		ImGui::TableSetupColumn("Curve");
		ImGui::TableSetupColumn("0.18 out");
		ImGui::TableSetupColumn("round trip");
		ImGui::TableSetupColumn("unlit 0.9");
		ImGui::TableSetupColumn("unlit 0.99");
		ImGui::TableHeadersRow();
		for (size_t c = 0; c < kCurveNames.size(); ++c) {
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(kCurveNames[c]);
			ImGui::TableNextColumn();
			ImGui::Text("%.3f", stats[c].mid_gray_out);
			ImGui::TableNextColumn();
			ImGui::Text("%.2f lv", stats[c].max_err_levels);
			ImGui::TableNextColumn();
			ImGui::Text("%.2f", stats[c].white90);
			ImGui::TableNextColumn();
			ImGui::Text("%.1f", stats[c].white99);
		}
		ImGui::EndTable();
	}
	ImGui::TextDisabled("round trip: worst 8-bit error of tone(inverse(c)); unlit: radiance an unlit gray writes");

	ImGui::SeparatorText("Exposure");
	ImGui::RadioButton("Manual", &g_s.exposure_mode, 0);
	ImGui::SameLine();
	ImGui::RadioButton("Auto (mip average of log luma)", &g_s.exposure_mode, 1);
	if (g_s.exposure_mode == 0) {
		ImGui::SliderFloat("EV", &g_s.manual_ev, -4.0F, 4.0F, "%.2f");
	} else {
		ImGui::SliderFloat("EV compensation", &g_s.ev_comp, -3.0F, 3.0F, "%.2f");
		ImGui::SliderFloat("Min EV", &g_s.min_ev, -8.0F, 0.0F, "%.1f");
		ImGui::SliderFloat("Max EV", &g_s.max_ev, 0.0F, 8.0F, "%.1f");
		ImGui::SliderFloat("Adapt rate (1/s)", &g_s.adapt_rate, 0.1F, 10.0F, "%.2f");
	}
	ImGui::Text("Exposure now: x%.3f (EV %+.2f)", g_exposure_readback, std::log2(std::max(g_exposure_readback, 1e-6F)));

	ImGui::SeparatorText("Bloom");
	ImGui::RadioButton("Off", &g_s.bloom_mode, 0);
	ImGui::SameLine();
	ImGui::RadioButton("Threshold + add", &g_s.bloom_mode, 1);
	ImGui::SameLine();
	ImGui::RadioButton("Energy-conserving mix", &g_s.bloom_mode, 2);
	if (g_s.bloom_mode > 0) {
		ImGui::SliderFloat("Strength", &g_s.bloom_strength, 0.0F, g_s.bloom_mode == 1 ? 2.0F : 0.3F, "%.3f");
		if (g_s.bloom_mode == 1) {
			ImGui::SliderFloat("Threshold (exposed)", &g_s.threshold, 0.0F, 4.0F, "%.2f");
			ImGui::SliderFloat("Knee", &g_s.knee, 0.0F, 2.0F, "%.2f");
		}
		ImGui::SliderInt("Mips", &g_s.bloom_mips, 1, kMaxBloomMips);
		ImGui::SliderFloat("Upsample radius", &g_s.bloom_radius, 0.5F, 3.0F, "%.2f");
	}

	ImGui::SeparatorText("Resolve (2x2 supersampling stands in for 4x MSAA)");
	ImGui::RadioButton("1x", &g_s.resolve, 0);
	ImGui::SameLine();
	ImGui::RadioButton("2x box (hardware)", &g_s.resolve, 1);
	ImGui::SameLine();
	ImGui::RadioButton("2x Karis", &g_s.resolve, 2);
	ImGui::SameLine();
	ImGui::RadioButton("2x reference", &g_s.resolve, 3);

	ImGui::SeparatorText("Light scales (retuning)");
	ImGui::SliderFloat("Directional", &g_s.dir_scale, 0.0F, 8.0F, "%.2f", ImGuiSliderFlags_Logarithmic);
	ImGui::SliderFloat("Point/spot", &g_s.point_scale, 0.0F, 8.0F, "%.2f", ImGuiSliderFlags_Logarithmic);
	ImGui::SliderFloat("Ambient (environment)", &g_s.ambient_scale, 0.0F, 8.0F, "%.2f", ImGuiSliderFlags_Logarithmic);

	ImGui::SeparatorText("View");
	ImGui::RadioButton("Image", &g_s.view, 0);
	ImGui::SameLine();
	ImGui::RadioButton("Bloom only", &g_s.view, 1);
	ImGui::SameLine();
	ImGui::RadioButton("False color", &g_s.view, 2);
	if (g_s.view == 2) ImGui::TextDisabled("EV vs 0.18: navy<-4 blue<-2 teal<-0.5 green~0 lime<2 yellow<2.5 red<5 magenta");

	if (ImGui::Button("Copy settings")) {
		const std::string line = std::format(
			"on={} linear={} curve={} split={} exposure={} ev={:.2f} comp={:.2f} range=[{:.1f},{:.1f}] rate={:.2f} "
			"bloom={} strength={:.3f} threshold={:.2f} knee={:.2f} mips={} radius={:.2f} resolve={} dir={:.2f} "
			"point={:.2f} ambient={:.2f} exposure_now={:.3f}",
			g_s.on, g_s.linear, kCurveNames[static_cast<size_t>(g_s.curve)], g_s.split, g_s.exposure_mode == 0 ? "manual" : "auto",
			g_s.manual_ev, g_s.ev_comp, g_s.min_ev, g_s.max_ev, g_s.adapt_rate, g_s.bloom_mode, g_s.bloom_strength,
			g_s.threshold, g_s.knee, g_s.bloom_mips, g_s.bloom_radius, g_s.resolve, g_s.dir_scale, g_s.point_scale,
			g_s.ambient_scale, g_exposure_readback
		);
		ImGui::SetClipboardText(line.c_str());
		spdlog::info("[HDR proto] {}", line);
	}
	ImGui::End();
}

} // namespace engine::platform::hdrproto
