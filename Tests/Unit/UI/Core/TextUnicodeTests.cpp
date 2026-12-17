#include "UI/Text/UITextUnicode.h"

#include <gtest/gtest.h>

namespace
{
using namespace NLS::UI;

TEST(TextUnicodeTests, CombiningMarksStayInOneCluster)
{
    const std::string text = "e" "\xCC\x81";
    const auto clusters = SegmentTextClusters(text);
    ASSERT_EQ(clusters.size(), 1u);
    EXPECT_EQ(clusters[0].startByte, 0u);
    EXPECT_EQ(clusters[0].endByte, 3u);
}

TEST(TextUnicodeTests, ZwjEmojiSequenceIsOneCluster)
{
    const std::string text = std::string("\xF0\x9F\x91\xA8") + "\xE2\x80\x8D" +
        std::string("\xF0\x9F\x91\xA9");
    const auto clusters = SegmentTextClusters(text);
    ASSERT_EQ(clusters.size(), 1u);
    EXPECT_TRUE(clusters[0].emoji);
    EXPECT_EQ(clusters[0].endByte, text.size());
}

TEST(TextUnicodeTests, RegionalIndicatorsFormOneFlagCluster)
{
    const std::string text = std::string("\xF0\x9F\x87\xA6") + std::string("\xF0\x9F\x87\xB8");
    const auto clusters = SegmentTextClusters(text);
    ASSERT_EQ(clusters.size(), 1u);
    EXPECT_TRUE(clusters[0].emoji);
    EXPECT_TRUE(clusters[0].regionalIndicator);
}
}
