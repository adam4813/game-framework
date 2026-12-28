// When the WebGPU build tries to get a lost GPU device back, and when it gives up: up to 3 attempts about 1 s apart, and
// more than 3 losses in 60 s count as a failure (#149, section 9, "Recovery failure").
#include <gtest/gtest.h>

#include "engine/gfx/startup/startup.hpp"

using engine::gfx::DeviceLossPolicy;
using Step = DeviceLossPolicy::Step;

TEST(DeviceLossPolicy, FirstAttemptComesAtOnce) {
	DeviceLossPolicy policy;
	policy.Lost(10.0);
	EXPECT_EQ(policy.Next(10.0), Step::Attempt);
}

TEST(DeviceLossPolicy, FailedAttemptWaitsAboutASecondBeforeTheNext) {
	DeviceLossPolicy policy;
	policy.Lost(10.0);
	policy.AttemptFailed(10.0);
	EXPECT_EQ(policy.Next(10.0), Step::Wait);
	EXPECT_EQ(policy.Next(10.9), Step::Wait);
	EXPECT_EQ(policy.Next(11.0), Step::Attempt);
}

TEST(DeviceLossPolicy, ThirdFailedAttemptGivesUp) {
	DeviceLossPolicy policy;
	policy.Lost(10.0);
	policy.AttemptFailed(10.0);
	policy.AttemptFailed(11.0);
	EXPECT_EQ(policy.Next(12.0), Step::Attempt);
	policy.AttemptFailed(12.0);
	EXPECT_EQ(policy.Next(12.0), Step::Fail);
	EXPECT_EQ(policy.Next(100.0), Step::Fail);
}

TEST(DeviceLossPolicy, RecoveryResetsTheAttempts) {
	DeviceLossPolicy policy;
	policy.Lost(10.0);
	policy.AttemptFailed(10.0);
	policy.AttemptFailed(11.0);
	policy.Recovered();
	policy.Lost(20.0);
	policy.AttemptFailed(20.0);
	policy.AttemptFailed(21.0);
	EXPECT_EQ(policy.Next(22.0), Step::Attempt);
}

TEST(DeviceLossPolicy, ThreeLossesInAMinuteStillRecover) {
	DeviceLossPolicy policy;
	for (const double at : {0.0, 20.0, 40.0}) {
		policy.Lost(at);
		ASSERT_EQ(policy.Next(at), Step::Attempt);
		policy.Recovered();
	}
}

TEST(DeviceLossPolicy, FourthLossInAMinuteFails) {
	DeviceLossPolicy policy;
	for (const double at : {0.0, 20.0, 40.0}) {
		policy.Lost(at);
		policy.Recovered();
	}
	policy.Lost(59.0);
	EXPECT_EQ(policy.Next(59.0), Step::Fail);
}

TEST(DeviceLossPolicy, LossesOlderThanAMinuteStopCounting) {
	DeviceLossPolicy policy;
	for (const double at : {0.0, 20.0, 40.0}) {
		policy.Lost(at);
		policy.Recovered();
	}
	policy.Lost(61.0);
	EXPECT_EQ(policy.Next(61.0), Step::Attempt);
}
