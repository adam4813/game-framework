// The glTF overrides (render phase 2, #149 section 5): what a model part draws with, from its entity's material and the
// part's own material Asset.
#include <array>

#include <gtest/gtest.h>

#include "engine/render/part_material.hpp"

namespace {

using engine::core::Rgba;
using engine::render::MaterialForPart;
using engine::render::RenderMaterial;

constexpr Rgba kWhite{.r = 255, .g = 255, .b = 255, .a = 255};

RenderMaterial Entity(const Rgba color = kWhite) { return {.fields = {.color = color}}; }

RenderMaterial Part(const Rgba color = kWhite) { return {.fields = {.color = color}}; }

std::array<int, 4> Channels(const Rgba color) { return {color.r, color.g, color.b, color.a}; }

TEST(PartMaterial, TheEntityColorMultipliesThePartsBaseColor) {
	const RenderMaterial drawn =
		MaterialForPart(Entity({.r = 255, .g = 128, .b = 0, .a = 255}), Part({.r = 200, .g = 200, .b = 100, .a = 51}));

	EXPECT_EQ(Channels(drawn.fields.color), (std::array{200, 100, 0, 51}));
}

TEST(PartMaterial, AnEntityAlbedoReplacesThePartsAndOtherwiseThePartsShows) {
	RenderMaterial entity = Entity();
	RenderMaterial part = Part();
	part.albedo = 11;

	EXPECT_EQ(MaterialForPart(entity, part).albedo, 11U);

	entity.albedo = 22;
	EXPECT_EQ(MaterialForPart(entity, part).albedo, 22U);
}

TEST(PartMaterial, DoubleSidedAndUnlitAreOnWhenEitherSetsThem) {
	RenderMaterial entity = Entity();
	RenderMaterial part = Part();
	EXPECT_FALSE(MaterialForPart(entity, part).fields.double_sided);
	EXPECT_FALSE(MaterialForPart(entity, part).fields.unlit);

	part.fields.double_sided = true;
	entity.fields.unlit = true;
	EXPECT_TRUE(MaterialForPart(entity, part).fields.double_sided);
	EXPECT_TRUE(MaterialForPart(entity, part).fields.unlit);

	part.fields.double_sided = false;
	entity.fields.unlit = false;
	entity.fields.double_sided = true;
	part.fields.unlit = true;
	EXPECT_TRUE(MaterialForPart(entity, part).fields.double_sided);
	EXPECT_TRUE(MaterialForPart(entity, part).fields.unlit);
}

TEST(PartMaterial, AnEntityThatCastsNoShadowTurnsItOffForEveryPart) {
	RenderMaterial entity = Entity();
	const RenderMaterial part = Part();
	EXPECT_TRUE(MaterialForPart(entity, part).fields.cast_shadow);

	entity.fields.cast_shadow = false;
	EXPECT_FALSE(MaterialForPart(entity, part).fields.cast_shadow);
}

TEST(PartMaterial, AnEntityAlphaCutoffAboveZeroOverridesThePartsAndZeroKeepsIt) {
	RenderMaterial entity = Entity();
	RenderMaterial part = Part();
	part.fields.alpha_cutoff = 0.5F;
	EXPECT_FLOAT_EQ(MaterialForPart(entity, part).fields.alpha_cutoff, 0.5F);

	entity.fields.alpha_cutoff = 0.2F;
	EXPECT_FLOAT_EQ(MaterialForPart(entity, part).fields.alpha_cutoff, 0.2F);
}

TEST(PartMaterial, WhatScalesTheMapsAndEmissiveAreThePartsWhateverTheEntitySets) {
	RenderMaterial entity = Entity();
	entity.fields.metallic = 0.5F;
	entity.fields.roughness = 0.5F;
	entity.fields.normal_scale = 0.5F;
	entity.fields.occlusion_strength = 0.5F;
	entity.fields.emissive = kWhite;
	entity.fields.emissive_strength = 5.0F;
	RenderMaterial part = Part();
	part.fields.metallic = 1.0F;
	part.fields.roughness = 0.0F;
	part.fields.normal_scale = 2.0F;
	part.fields.occlusion_strength = 0.25F;
	part.fields.emissive = {.r = 10, .g = 20, .b = 30, .a = 255};
	part.fields.emissive_strength = 2.0F;

	const RenderMaterial drawn = MaterialForPart(entity, part);

	EXPECT_FLOAT_EQ(drawn.fields.metallic, 1.0F);
	EXPECT_FLOAT_EQ(drawn.fields.roughness, 0.0F);
	EXPECT_FLOAT_EQ(drawn.fields.normal_scale, 2.0F);
	EXPECT_FLOAT_EQ(drawn.fields.occlusion_strength, 0.25F);
	EXPECT_EQ(Channels(drawn.fields.emissive), (std::array{10, 20, 30, 255}));
	EXPECT_FLOAT_EQ(drawn.fields.emissive_strength, 2.0F);
}

TEST(PartMaterial, ThePartsOtherMapsShowUnlessTheEntitySetsItsOwn) {
	RenderMaterial entity = Entity();
	RenderMaterial part = Part();
	part.normal_map = 31;
	part.orm_map = 32;
	part.emissive_map = 33;
	entity.orm_map = 42;

	const RenderMaterial drawn = MaterialForPart(entity, part);

	EXPECT_EQ(drawn.normal_map, 31U);
	EXPECT_EQ(drawn.orm_map, 42U);
	EXPECT_EQ(drawn.emissive_map, 33U);
}

} // namespace
