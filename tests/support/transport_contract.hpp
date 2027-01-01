#pragma once

// The shared Transport checks as gtest tests. A test program includes this once and adds each of its Transports with
// ADD_TO_TRANSPORT_CONTRACT(Name, Fixture), where Fixture is a default-constructible checks::TransportFixture.

#include <memory>
#include <string>
#include <tuple>

#include <gtest/gtest.h>

#include "transport_checks.hpp"

namespace engine::networking::checks {

using MakeFixture = std::unique_ptr<TransportFixture> (*)();

template <typename Fixture>
std::unique_ptr<TransportFixture> Make() {
	return std::make_unique<Fixture>();
}

class TransportContract : public testing::TestWithParam<std::tuple<MakeFixture, NamedCheck>> {};

TEST_P(TransportContract, Keeps) {
	const auto& [makeFixture, check] = GetParam();
	const auto fixture = makeFixture();
	for (const auto& failure : RunCheck(check, *fixture)) {
		ADD_FAILURE() << failure;
	}
}

} // namespace engine::networking::checks

#define ADD_TO_TRANSPORT_CONTRACT(Name, Fixture)                                                                       \
	INSTANTIATE_TEST_SUITE_P(                                                                                          \
		Name,                                                                                                          \
		TransportContract,                                                                                             \
		testing::Combine(                                                                                              \
			testing::Values(&engine::networking::checks::Make<Fixture>),                                               \
			testing::ValuesIn(engine::networking::checks::kTransportChecks)                                            \
		),                                                                                                             \
		[](const auto& info) { return std::string(std::get<1>(info.param).name); }                                     \
	)
