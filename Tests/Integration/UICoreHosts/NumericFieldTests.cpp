#include <UI/Controls/NumericField.h>
#include <UI/Controls/NumericExpression.h>

#include <gtest/gtest.h>

#include <cmath>
#include <limits>

using namespace NLS::UI;

namespace NLS::Tests
{
    TEST(NumericExpression, ExactIntegerArithmeticDoesNotPassThroughFloatingPoint)
    {
        uint64_t unsignedValue = 0;
        int64_t signedValue = 0;
        std::string error;
        ASSERT_TRUE(EvaluateExpressionAs("18446744073709551615 - 1", unsignedValue, error)) << error;
        EXPECT_EQ(unsignedValue, (std::numeric_limits<uint64_t>::max)() - 1u);
        ASSERT_TRUE(EvaluateExpressionAs("-9223372036854775808 + 1", signedValue, error)) << error;
        EXPECT_EQ(signedValue, (std::numeric_limits<int64_t>::min)() + 1);
    }

    TEST(NumericExpression, InvalidAndOverflowingExpressionsLeaveTheValueIntact)
    {
        int32_t value = 42;
        std::string error;
        EXPECT_FALSE(EvaluateExpressionAs("2147483647 + 1", value, error));
        EXPECT_EQ(value, 42);
        EXPECT_FALSE(EvaluateExpressionAs("1 / 0", value, error));
        EXPECT_EQ(value, 42);
        EXPECT_FALSE(EvaluateExpressionAs("1 +", value, error));
        EXPECT_EQ(value, 42);
    }

    TEST(NumericExpression, FloatingPointExpressionsUseTheSharedCore)
    {
        double value = 0;
        std::string error;
        ASSERT_TRUE(EvaluateExpressionAs("(1.25 + 2.5) * 4", value, error)) << error;
        EXPECT_DOUBLE_EQ(value, 15.0);
    }

    TEST(NumericField, Unsigned64DragKeepsEveryBitAndSaturatesAtBothEnds)
    {
        NumericField field;
        constexpr auto maximum = (std::numeric_limits<uint64_t>::max)();
        ASSERT_TRUE(field.Synchronize(uint64_t{maximum - 2u}));
        EXPECT_EQ(field.FormatValue(), "18446744073709551613");
        field.BeginDrag();
        EXPECT_EQ(std::get<uint64_t>(field.Drag(1).value), maximum - 1u);
        EXPECT_EQ(std::get<uint64_t>(field.Drag(100).value), maximum);
        EXPECT_EQ(std::get<uint64_t>(field.Drag(-1).value), maximum - 1u);
        EXPECT_EQ(std::get<uint64_t>(field.Drag(-1e30).value), 0u);
        EXPECT_TRUE(field.EndDrag().completed);
    }

    TEST(NumericField, Signed64CanCrossZeroWithoutOverflowOrLosingLowBits)
    {
        NumericField field;
        constexpr auto minimum = (std::numeric_limits<int64_t>::min)();
        constexpr auto maximum = (std::numeric_limits<int64_t>::max)();
        ASSERT_TRUE(field.Synchronize(int64_t{minimum}));
        field.BeginDrag();
        EXPECT_EQ(std::get<int64_t>(field.Drag(1).value), minimum + 1);
        EXPECT_EQ(std::get<int64_t>(field.Drag(-100).value), minimum);
        EXPECT_EQ(std::get<int64_t>(field.Drag(1e30).value), maximum);
        EXPECT_EQ(std::get<int64_t>(field.Drag(-1).value), maximum - 1);
        EXPECT_EQ(std::get<int64_t>(field.Drag(-1e30).value), minimum);
    }

    TEST(NumericField, NarrowIntegersKeepTheirTypeAndCannotWrap)
    {
        for (const NumericValue start : {NumericValue{int8_t{126}}, NumericValue{uint8_t{254}},
            NumericValue{int16_t{32766}}, NumericValue{uint16_t{65534}},
            NumericValue{int32_t{2147483646}}, NumericValue{uint32_t{4294967294u}}})
        {
            NumericField field;
            ASSERT_TRUE(field.Synchronize(start));
            field.BeginDrag();
            const auto edit = field.Drag(10);
            EXPECT_EQ(edit.value.index(), start.index());
            std::visit([&](auto number)
            {
                EXPECT_EQ(number, (std::numeric_limits<decltype(number)>::max)());
            }, edit.value);
        }
    }

    TEST(NumericField, DoubleDragDoesNotRoundTheStartingValueThroughFloat)
    {
        NumericField field;
        const double start = 1.234567890123;
        NumericFieldOptions options;
        options.speed = 0.000000000001;
        ASSERT_TRUE(field.Synchronize(start, options));
        field.BeginDrag();
        EXPECT_DOUBLE_EQ(std::get<double>(field.Drag(1).value), start + options.speed);
        EXPECT_DOUBLE_EQ(std::get<double>(field.Cancel().value), start);
    }

    TEST(NumericField, FractionalIntegerTravelAccumulatesAndModifiersApplyPerSample)
    {
        NumericField field;
        ASSERT_TRUE(field.Synchronize(int32_t{10}));
        field.BeginDrag();
        for (int i = 0; i < 9; ++i)
            EXPECT_FALSE(field.Drag(1, true).changed);
        EXPECT_EQ(std::get<int32_t>(field.Drag(1, true).value), 11);
        EXPECT_EQ(std::get<int32_t>(field.Drag(1, false, true).value), 21);
        EXPECT_EQ(std::get<int32_t>(field.Drag(-1).value), 20);
    }

    TEST(NumericField, HittingALimitDoesNotDelayReversingThePointer)
    {
        NumericField field;
        NumericFieldOptions options;
        options.minimum = int32_t{3};
        options.maximum = int32_t{7};
        ASSERT_TRUE(field.Synchronize(int32_t{5}, options));
        field.BeginDrag();
        EXPECT_EQ(std::get<int32_t>(field.Drag(1000).value), 7);
        EXPECT_EQ(std::get<int32_t>(field.Drag(-1).value), 6);
        EXPECT_EQ(std::get<int32_t>(field.Drag(-1000).value), 3);
        EXPECT_EQ(std::get<int32_t>(field.Drag(1).value), 4);
    }

    TEST(NumericField, NoMovementCreatesNoCommitAndZeroTravelDoesNotClampSourceData)
    {
        NumericField field;
        NumericFieldOptions options;
        options.minimum = 0.0f;
        options.maximum = 1.0f;
        ASSERT_TRUE(field.Synchronize(2.0f, options));
        field.BeginDrag();
        EXPECT_FALSE(field.Drag(0).changed);
        EXPECT_FALSE(field.EndDrag().completed);
        EXPECT_EQ(std::get<float>(field.GetValue()), 2.0f);
    }

    TEST(NumericField, FractionalTravelPastAnIntegerLimitDoesNotDelayReversal)
    {
        NumericField field;
        NumericFieldOptions options;
        options.minimum = int32_t{0};
        options.maximum = int32_t{10};
        ASSERT_TRUE(field.Synchronize(int32_t{0}, options));
        field.BeginDrag();
        EXPECT_FALSE(field.Drag(-5, true).changed);
        EXPECT_EQ(std::get<int32_t>(field.Drag(10, true).value), 1);
    }

    TEST(NumericField, ManyPreviewSamplesCompleteExactlyOnceAndCancelRestoresTheStart)
    {
        NumericField field;
        ASSERT_TRUE(field.Synchronize(4.0f));
        field.BeginDrag();
        for (int i = 0; i < 20; ++i)
        {
            const auto edit = field.Drag(1);
            EXPECT_TRUE(edit.changed);
            EXPECT_TRUE(edit.active);
            EXPECT_FALSE(edit.completed);
        }
        EXPECT_TRUE(field.EndDrag().completed);
        EXPECT_FALSE(field.EndDrag().completed);
        field.BeginDrag();
        (void)field.Drag(10);
        const auto canceled = field.Cancel();
        EXPECT_TRUE(canceled.canceled);
        EXPECT_FALSE(canceled.completed);
        EXPECT_EQ(std::get<float>(canceled.value), 24.0f);
        EXPECT_FALSE(field.Cancel().canceled);
    }

    TEST(NumericField, TextEntryAcceptsExactIntegerEndpointsAndRejectsOverflow)
    {
        NumericField field;
        ASSERT_TRUE(field.Synchronize(uint64_t{0}));
        field.BeginTextEdit();
        auto edit = field.CommitText("18446744073709551615");
        ASSERT_TRUE(edit.completed);
        EXPECT_EQ(std::get<uint64_t>(edit.value), (std::numeric_limits<uint64_t>::max)());
        field.BeginTextEdit();
        EXPECT_FALSE(field.CommitText("18446744073709551616").completed);
        EXPECT_TRUE(field.IsTextEditing());
        EXPECT_FALSE(field.GetError().empty());
        EXPECT_FALSE(field.CommitText("-1").completed);
        EXPECT_TRUE(field.Cancel().canceled);
        ASSERT_TRUE(field.Synchronize((std::numeric_limits<int64_t>::min)()));
        EXPECT_EQ(field.FormatValue(), "-9223372036854775808");
    }

    TEST(NumericField, TextEntryChecksTheWholeNumberAndKeepsInvalidTextInTheEdit)
    {
        NumericField field;
        ASSERT_TRUE(field.Synchronize(1.0));
        field.BeginTextEdit();
        for (const auto text : {"", "12px", "nan", "inf", "1e999"})
        {
            EXPECT_FALSE(field.CommitText(text).completed);
            EXPECT_TRUE(field.IsTextEditing());
            EXPECT_DOUBLE_EQ(std::get<double>(field.GetValue()), 1.0);
        }
        const auto edit = field.CommitText(" +1.234567890123e2 ");
        EXPECT_TRUE(edit.completed);
        EXPECT_DOUBLE_EQ(std::get<double>(edit.value), 123.4567890123);
    }

    TEST(NumericField, ChoosingThePrimaryValueStillReplacesAMixedSelection)
    {
        NumericField field;
        ASSERT_TRUE(field.Synchronize(int32_t{7}, {}, true));
        EXPECT_TRUE(field.IsMixed());
        field.BeginTextEdit();
        const auto edit = field.CommitText("7");
        EXPECT_TRUE(edit.changed);
        EXPECT_TRUE(edit.completed);
        EXPECT_FALSE(field.IsMixed());
        ASSERT_TRUE(field.Synchronize(int32_t{7}, {}, true));
        field.BeginDrag();
        (void)field.Drag(1);
        (void)field.Cancel();
        EXPECT_TRUE(field.IsMixed());
    }

    TEST(NumericField, InvalidRangesAndNonFiniteInputCannotStartANumericUpdate)
    {
        NumericField field;
        NumericFieldOptions options;
        options.minimum = 2.0;
        options.maximum = 1.0;
        EXPECT_FALSE(field.Synchronize(0.0, options));
        options.maximum = 3.0;
        EXPECT_FALSE(field.Synchronize(0.0f, options));
        options.minimum.reset();
        options.maximum.reset();
        options.speed = std::numeric_limits<double>::infinity();
        EXPECT_FALSE(field.Synchronize(0.0, options));
        EXPECT_FALSE(field.Synchronize(std::numeric_limits<double>::quiet_NaN()));
        ASSERT_TRUE(field.Synchronize(1.0));
        field.BeginDrag();
        EXPECT_FALSE(field.Drag(std::numeric_limits<double>::infinity()).changed);
    }
}
