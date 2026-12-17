#include <gtest/gtest.h>

#include "Windowing/Letterbox.h"
#include "Windowing/Settings/Resolution.h"
// The display-mode selection helpers covered by DisplaySelectionTests.
#include "Windowing/DisplayManager.h"

using NLS::Windowing::Letterbox;
using NLS::Windowing::Resolution;

namespace
{
Resolution Make(const uint32_t width, const uint32_t height)
{
	Resolution resolution;
	resolution.width = width;
	resolution.height = height;
	return resolution;
}
} // namespace

TEST(Letterbox, AnExactAspectMatchNeedsNoBarsAndNoScaling)
{
	// 1920x1080 content in a 1920x1080 client area: the picture is the window.
	const Letterbox box = Letterbox::Compute(Make(1920u, 1080u), 1920u, 1080u);

	EXPECT_TRUE(box.IsIdentity());
	EXPECT_EQ(box.imageRect.left, 0);
	EXPECT_EQ(box.imageRect.top, 0);
	EXPECT_EQ(box.imageRect.Width(), 1920);
	EXPECT_EQ(box.imageRect.Height(), 1080);
	EXPECT_FLOAT_EQ(box.scaleX, 1.0f);
	EXPECT_FLOAT_EQ(box.scaleY, 1.0f);
}

TEST(Letterbox, AShorterClientAreaProducesHorizontalBars)
{
	// 16:9 content in a 16:10 window: relative to the request the client area is taller, so bars
	// appear above and below.
	//
	// aspectChange = (1920/1200) / (1920/1080) = 1.6 / 1.7778 = 0.9
	// height = 1200 * 0.9 = 1080, border = (1200 - 1080) / 2 = 60
	const Letterbox box = Letterbox::Compute(Make(1920u, 1080u), 1920u, 1200u);

	EXPECT_FALSE(box.IsIdentity());
	EXPECT_EQ(box.imageRect.left, 0);
	EXPECT_EQ(box.imageRect.top, 60);
	EXPECT_EQ(box.imageRect.Width(), 1920);
	EXPECT_EQ(box.imageRect.Height(), 1080);

	// Only y is compressed: the vertical scale maps 1080 client rows onto 1080 resolution rows
	// through an image that is 1080 rows tall, so it stays 1.0; the horizontal axis is untouched.
	EXPECT_FLOAT_EQ(box.scaleX, 1.0f);
	EXPECT_FLOAT_EQ(box.scaleY, 1.0f);
}

TEST(Letterbox, AWiderClientAreaProducesVerticalBars)
{
	// 4:3 content in a 16:10 window: relative to the request the client area is wider, so bars
	// appear on the sides.
	// aspectChange = (1920/1200) / (1024/768) = 1.6 / 1.3333 = 1.2
	// width = 1920 / 1.2 = 1600, border = (1920 - 1600) / 2 = 160
	const Letterbox box = Letterbox::Compute(Make(1024u, 768u), 1920u, 1200u);

	EXPECT_FALSE(box.IsIdentity());
	EXPECT_EQ(box.imageRect.left, 160);
	EXPECT_EQ(box.imageRect.top, 0);
	EXPECT_EQ(box.imageRect.Width(), 1600);
	EXPECT_EQ(box.imageRect.Height(), 1200);

	// The image is 1600 client pixels wide for 1024 resolution pixels, so x is compressed by
	// 1024/1600 = 0.64. y is untouched because the image is the full client height.
	EXPECT_FLOAT_EQ(box.scaleX, 0.64f);
	EXPECT_FLOAT_EQ(box.scaleY, 1.0f);
}

TEST(Letterbox, TheImageNeverExceedsTheClientArea)
{
	// The property that keeps content on screen: whatever the input, the bar computation must not
	// produce an image larger than the area it has to fit into.
	const Resolution resolutions[] = {
		Make(1920u, 1080u), Make(1366u, 768u), Make(1024u, 768u), Make(2560u, 1080u),
	};
	const uint32_t clients[][2] = {
		{ 1920u, 1200u }, { 1280u, 1024u }, { 3840u, 2160u }, { 800u, 600u },
	};

	for (const Resolution& resolution : resolutions)
	{
		for (const auto& client : clients)
		{
			const Letterbox box = Letterbox::Compute(resolution, client[0], client[1]);
			ASSERT_TRUE(box.imageRect.IsValid());
					EXPECT_LE(box.imageRect.Width(), static_cast<int32_t>(client[0]));
			EXPECT_LE(box.imageRect.Height(), static_cast<int32_t>(client[1]));
			EXPECT_GE(box.imageRect.left, 0);
			EXPECT_GE(box.imageRect.top, 0);
	}
	}
}

TEST(Letterbox, AZeroSizedInputProducesAnInvalidRectRatherThanADivisionByZero)
{
	const Letterbox box = Letterbox::Compute(Make(1920u, 1080u), 0u, 0u);
	EXPECT_FALSE(box.imageRect.IsValid());
}

TEST(Letterbox, AnInvalidResolutionProducesAnInvalidRect)
{
	const Letterbox box = Letterbox::Compute(Resolution{}, 1920u, 1080u);
	EXPECT_FALSE(box.imageRect.IsValid());
}

TEST(Letterbox, AMidImagePointMapsProportionally)
{
	// 4:3 in a 16:10 window: image is 1600x1200 starting at x=160. The centre of the client area
	// maps to the centre of the resolution.
	//
	// client (960, 600) -> local (800, 600) -> resolution (800*0.64, 600*1) = (512, 600).
	// The horizontal compression is what makes the 4:3 image fit the wider client area.
	const Letterbox box = Letterbox::Compute(Make(1024u, 768u), 1920u, 1200u);

	int32_t x = 0;
	int32_t y = 0;
	box.MapClientPointToResolution(960, 600, x, y);

	EXPECT_EQ(x, 512);
	EXPECT_EQ(y, 600);
}

TEST(Letterbox, APointOnABarClampsIntoTheImageRatherThanGoingNegative)
{
	// Clicking the top bar of a letterboxed window must not report a negative y: the click is not
	// "off the game", it is on the game's first row.
	const Letterbox box = Letterbox::Compute(Make(1920u, 1080u), 1920u, 1200u);
	ASSERT_EQ(box.imageRect.top, 60);

	int32_t x = 0;
	int32_t y = 0;
	box.MapClientPointToResolution(500, 10, x, y);

	EXPECT_GE(y, 0) << "a bar click must not produce a negative coordinate";
	EXPECT_EQ(y, 0) << "it lands on the image's top edge";
}

TEST(Letterbox, APointPastTheRightEdgeClampsToTheLastImagePixel)
{
	const Letterbox box = Letterbox::Compute(Make(1024u, 768u), 1920u, 1200u);
	ASSERT_EQ(box.imageRect.right, 1760);

	int32_t x = 0;
	int32_t y = 0;
	box.MapClientPointToResolution(1919, 600, x, y);

	EXPECT_LE(x, 1024 - 1) << "must stay inside the resolution";
	// The last image pixel is client column 1759, which is local 1599, mapped by 0.64 to 1023.
	EXPECT_EQ(x, 1023);
}

// Stage 1 acceptance: the display and mode queries, of which the selection helpers are the part a
// headless check can pin down. No test covered these before; the acceptance item asked for a
// command-line tool that was never built.
TEST(DisplaySelectionTests, AnExactSizeWinsEvenWhenAnotherModeHasABetterRefresh)
{
    const std::vector<NLS::Windowing::Resolution> modes{
        { 1920u, 1080u, 30u, 1u },
        { 1600u, 900u, 144u, 1u },
    };

    const auto chosen = NLS::Windowing::DisplayManager::FindClosestResolution(modes, 1920u, 1080u);
    EXPECT_EQ(chosen.width, 1920u);
    EXPECT_EQ(chosen.height, 1080u);
}

// The documented example: 1920x1080 asked of a display offering only 1920x1200 and 1600x900 must
// give 1600x900 -- same shape, smaller -- rather than 1920x1200, which is bigger but stretched.
TEST(DisplaySelectionTests, AShapeMismatchPrefersTheSameAspectOverTheBiggerMode)
{
    const std::vector<NLS::Windowing::Resolution> modes{
        { 1920u, 1200u, 60u, 1u },
        { 1600u, 900u, 60u, 1u },
    };

    const auto chosen = NLS::Windowing::DisplayManager::FindClosestResolution(modes, 1920u, 1080u);
    EXPECT_EQ(chosen.width, 1600u);
    EXPECT_EQ(chosen.height, 900u);
}

// Fitting inside the request comes before merely being close: a mode that exceeds the asked-for
// extent is only taken when nothing fits, because a too-small mode letterboxed down beats a
// slightly-too-big one scaled down.
TEST(DisplaySelectionTests, TheLargestFittingModeWinsWhenNothingMatchesExactly)
{
    const std::vector<NLS::Windowing::Resolution> modes{
        { 1280u, 720u, 60u, 1u },
        { 1600u, 900u, 60u, 1u },
        { 2560u, 1440u, 60u, 1u },
    };

    const auto chosen = NLS::Windowing::DisplayManager::FindClosestResolution(modes, 1920u, 1080u);
    EXPECT_EQ(chosen.width, 1600u);
    EXPECT_EQ(chosen.height, 900u);
}

TEST(DisplaySelectionTests, AnEmptyModeListReportsAnInvalidResolutionRatherThanInventingOne)
{
    const auto chosen = NLS::Windowing::DisplayManager::FindClosestResolution({}, 1920u, 1080u);
    EXPECT_FALSE(chosen.IsValid());
}

// 59.94 is what a driver exposes for what the user calls 60 Hz. An exact-match rule would call
// that a miss and drop to a much lower mode, which is the failure the cap exists to prevent.
TEST(DisplaySelectionTests, AFractionalRateSatisfiesAWholeNumberRequest)
{
    const std::vector<NLS::Windowing::Resolution> modes{
        { 1920u, 1080u, 5994u, 100u }, // 59.94 Hz
        { 1920u, 1080u, 30u, 1u },
    };

    const auto chosen = NLS::Windowing::DisplayManager::FindBestRefresh(modes, 60u);
    EXPECT_EQ(chosen.RefreshRateHz(), 59u);
    EXPECT_EQ(chosen.width, 1920u);
}

// A rate above the preference is not a candidate: the cap is the whole point.
TEST(DisplaySelectionTests, ARateAboveThePreferenceIsNotChosen)
{
    const std::vector<NLS::Windowing::Resolution> modes{
        { 1920u, 1080u, 144u, 1u },
        { 1920u, 1080u, 60u, 1u },
    };

    const auto chosen = NLS::Windowing::DisplayManager::FindBestRefresh(modes, 60u);
    EXPECT_EQ(chosen.RefreshRateHz(), 60u);
}

TEST(DisplaySelectionTests, NoPreferenceTakesTheHighestRate)
{
    const std::vector<NLS::Windowing::Resolution> modes{
        { 1920u, 1080u, 60u, 1u },
        { 1920u, 1080u, 144u, 1u },
    };

    const auto chosen = NLS::Windowing::DisplayManager::FindBestRefresh(modes, 0u);
    EXPECT_EQ(chosen.RefreshRateHz(), 144u);
}

// A mode whose rate is unknown cannot satisfy a rate request, and silently treating 0 as a match
// would pick a mode the display may not run at the asked-for rate.
TEST(DisplaySelectionTests, AnUnknownRateIsNotACandidate)
{
    const std::vector<NLS::Windowing::Resolution> modes{
        { 1920u, 1080u, 0u, 0u }, // unknown
        { 1920u, 1080u, 60u, 1u },
    };

    const auto chosen = NLS::Windowing::DisplayManager::FindBestRefresh(modes, 60u);
    EXPECT_EQ(chosen.RefreshRateHz(), 60u);
}
