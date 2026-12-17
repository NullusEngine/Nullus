#include <gtest/gtest.h>

#include <utility>

#include "Rendering/Data/Describable.h"

namespace
{
struct CopyTrackedDescriptor
{
	CopyTrackedDescriptor() = default;
	CopyTrackedDescriptor(const CopyTrackedDescriptor& other)
		: value(other.value)
	{
		++copyCount;
	}

	CopyTrackedDescriptor& operator=(const CopyTrackedDescriptor& other)
	{
		value = other.value;
		++copyCount;
		return *this;
	}

	int value = 0;
	static inline int copyCount = 0;
};
}

TEST(DescribableTests, ReadOnlyLookupReturnsStoredDescriptorWithoutCopying)
{
	NLS::Render::Describable describable;
	CopyTrackedDescriptor descriptor;
	descriptor.value = 42;
	describable.AddDescriptor(std::move(descriptor));
	CopyTrackedDescriptor::copyCount = 0;

	const auto* stored = describable.TryGetDescriptor<CopyTrackedDescriptor>();

	ASSERT_NE(stored, nullptr);
	EXPECT_EQ(stored->value, 42);
	EXPECT_EQ(CopyTrackedDescriptor::copyCount, 0);
	EXPECT_EQ(describable.TryGetDescriptor<int>(), nullptr);
}

TEST(DescribableTests, CopyingLookupPreservesExistingBehavior)
{
	NLS::Render::Describable describable;
	CopyTrackedDescriptor descriptor;
	descriptor.value = 7;
	describable.AddDescriptor(std::move(descriptor));
	CopyTrackedDescriptor::copyCount = 0;
	CopyTrackedDescriptor copy;

	ASSERT_TRUE(describable.TryGetDescriptor(copy));
	EXPECT_EQ(copy.value, 7);
	EXPECT_EQ(CopyTrackedDescriptor::copyCount, 1);
}

TEST(DescribableTests, MutableLookupUpdatesStoredDescriptorWithoutCopying)
{
	NLS::Render::Describable describable;
	CopyTrackedDescriptor descriptor;
	descriptor.value = 11;
	describable.AddDescriptor(std::move(descriptor));
	CopyTrackedDescriptor::copyCount = 0;

	auto* stored = describable.TryGetDescriptor<CopyTrackedDescriptor>();

	ASSERT_NE(stored, nullptr);
	stored->value = 23;
	EXPECT_EQ(describable.GetDescriptor<CopyTrackedDescriptor>().value, 23);
	EXPECT_EQ(CopyTrackedDescriptor::copyCount, 0);
	EXPECT_EQ(describable.TryGetDescriptor<int>(), nullptr);
}

TEST(DescribableTests, RemovingFirstDescriptorPreservesReferencesAndAllowsReinsertion)
{
    NLS::Render::Describable draw;
    draw.AddDescriptor(3u);
    draw.AddDescriptor(CopyTrackedDescriptor{});
    auto* stored = draw.TryGetDescriptor<CopyTrackedDescriptor>();
    ASSERT_NE(stored, nullptr);
    stored->value = 17;

    draw.RemoveDescriptor<unsigned>();
    EXPECT_FALSE(draw.HasDescriptor<unsigned>());
    draw.AddDescriptor(42u);
    EXPECT_EQ(draw.GetDescriptor<unsigned>(), 42u);
    EXPECT_EQ(draw.TryGetDescriptor<CopyTrackedDescriptor>(), stored);
    EXPECT_EQ(draw.GetDescriptor<CopyTrackedDescriptor>().value, 17);

    draw.RemoveDescriptor<CopyTrackedDescriptor>();
    EXPECT_FALSE(draw.HasDescriptor<CopyTrackedDescriptor>());
    EXPECT_EQ(draw.GetDescriptor<unsigned>(), 42u);
}

TEST(DescribableTests, CopiedDrawKeepsIndependentDescriptorsAfterMoveAndClear)
{
    NLS::Render::Describable original;
    original.AddDescriptor(6u);
    original.AddDescriptor(9.0f);
    auto copy = original;
    ASSERT_NE(copy.TryGetDescriptor<unsigned>(), nullptr);
    ASSERT_NE(copy.TryGetDescriptor<float>(), nullptr);
    *copy.TryGetDescriptor<unsigned>() = 12u;
    *copy.TryGetDescriptor<float>() = 5.0f;
    auto moved = std::move(copy);
    EXPECT_EQ(moved.GetDescriptor<unsigned>(), 12u);
    EXPECT_FLOAT_EQ(moved.GetDescriptor<float>(), 5.0f);
    EXPECT_EQ(original.GetDescriptor<unsigned>(), 6u);
    EXPECT_FLOAT_EQ(original.GetDescriptor<float>(), 9.0f);

    moved.ClearDescriptors();
    EXPECT_FALSE(moved.HasDescriptor<unsigned>());
    EXPECT_FALSE(moved.HasDescriptor<float>());
    moved.AddDescriptor(8.0f);
    EXPECT_FLOAT_EQ(moved.GetDescriptor<float>(), 8.0f);
}
