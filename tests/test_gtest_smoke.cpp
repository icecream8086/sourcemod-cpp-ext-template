// GoogleTest/gMock smoke test.
//
// Proves the vendored test-only framework builds and runs in every supported
// configuration (native, 32-bit, sanitizers, Clang 23 strict). It never enters
// the extension: the extension target does not link GTest::*.

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <array>
#include <span>

#include "template_ext/distance.h"

namespace
{
class Calculator
{
public:
    virtual ~Calculator() = default;
    virtual int Add(int a, int b) = 0;
};

class MockCalculator final : public Calculator
{
public:
    MOCK_METHOD(int, Add, (int a, int b), (override));
};

TEST(DistanceGtest, ThreeFourFive)
{
    constexpr std::array<float, 1> ax{0.0f};
    constexpr std::array<float, 1> ay{0.0f};
    constexpr std::array<float, 1> az{0.0f};
    constexpr std::array<float, 1> bx{3.0f};
    constexpr std::array<float, 1> by{4.0f};
    constexpr std::array<float, 1> bz{0.0f};
    std::array<float, 1> out{};

    ASSERT_TRUE(template_ext::DistanceBatchScalar(
        std::span<const float>(ax), std::span<const float>(ay),
        std::span<const float>(az), std::span<const float>(bx),
        std::span<const float>(by), std::span<const float>(bz),
        std::span<float>(out), 1));
    EXPECT_NEAR(out.at(0), 5.0f, 1e-5f);
}

TEST(GmockSmoke, ExpectsAdd)
{
    MockCalculator calc;
    EXPECT_CALL(calc, Add(2, 3)).WillOnce(::testing::Return(5));
    EXPECT_EQ(calc.Add(2, 3), 5);
}
} // namespace
