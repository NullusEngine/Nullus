#include <gtest/gtest.h>

#include <Platform/Windowing/Cursor/Win32/Win32Cursor.h>

#include <vector>

#ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>

using namespace NLS::Platform;
namespace Cursor = NLS::Cursor;

// --- Shape mapping --------------------------------------------------------------------------

TEST(Win32Cursor, EveryStandardShapeMapsToADistinctSystemId)
{
    const Cursor::ECursorShape shapes[] = {
        Cursor::ECursorShape::ARROW,
        Cursor::ECursorShape::IBEAM,
        Cursor::ECursorShape::CROSSHAIR,
        Cursor::ECursorShape::HAND,
        Cursor::ECursorShape::HRESIZE,
        Cursor::ECursorShape::VRESIZE,
    };

    std::vector<uint32_t> ids;
    for (const auto shape : shapes)
    {
        const uint32_t id = SystemCursorIdForShape(shape);
        EXPECT_NE(id, 0u) << "a standard shape must have a system id";
        for (const uint32_t previous : ids)
        {
            EXPECT_NE(id, previous) << "two shapes must not share a system cursor id";
        }
        ids.push_back(id);
    }
}

TEST(Win32Cursor, DragFeedbackUsesDistinctArrowCursorsWithTipHotspots)
{
    using Shape = Cursor::ECursorShape;
    const auto hand = LoadSystemCursor(Shape::HAND);
    const auto arrow = LoadSystemCursor(Shape::ARROW);
    const auto forbidden = LoadSystemCursor(Shape::NOT_ALLOWED);
    auto move = LoadSystemCursor(Shape::DRAG_MOVE);
    auto copy = LoadSystemCursor(Shape::COPY);
    auto link = LoadSystemCursor(Shape::LINK);
    EXPECT_NE(move.handle, copy.handle);
    EXPECT_NE(copy.handle, link.handle);
    EXPECT_NE(link.handle, move.handle);
    for (auto* cursor : {&move, &copy, &link})
    {
        EXPECT_NE(cursor->handle, hand.handle);
        EXPECT_NE(cursor->handle, arrow.handle);
        EXPECT_NE(cursor->handle, forbidden.handle);
        EXPECT_EQ(cursor->kind, CursorKind::ProcessOwned);
        ICONINFO info{};
        const bool loaded = GetIconInfo(static_cast<HCURSOR>(cursor->handle), &info) != FALSE;
        EXPECT_TRUE(loaded);
        if (loaded)
        {
            EXPECT_FALSE(info.fIcon);
            EXPECT_LT(info.xHotspot, static_cast<DWORD>(GetSystemMetrics(SM_CXCURSOR) / 4));
            EXPECT_LT(info.yHotspot, static_cast<DWORD>(GetSystemMetrics(SM_CYCURSOR) / 4));
            DeleteObject(info.hbmMask);
            if (info.hbmColor)
                DeleteObject(info.hbmColor);
        }
        ReleaseCursor(*cursor);
    }
}

TEST(Win32Cursor, AnImageShapeHasNoStandardIdAndSaysSo)
{
    // Returning 0 rather than inventing a nearest-match matters: a wrong standard cursor is a
    // visible behavioural bug, while 0 lets the caller fall back deliberately.
    EXPECT_EQ(SystemCursorIdForShape(Cursor::ECursorShape::FPS_VIEW), 0u);
    EXPECT_EQ(SystemCursorIdForShape(Cursor::ECursorShape::PAN_VIEW), 0u);
    EXPECT_EQ(SystemCursorIdForShape(Cursor::ECursorShape::ORBIT_VIEW), 0u);
}

// --- Ownership tagging ----------------------------------------------------------------------

TEST(Win32Cursor, AStandardCursorIsLoadedAsSystemShared)
{
    // This is the property that stops Device::DestroyCursors from freeing a system resource.
    const CursorHandle handle = LoadSystemCursor(Cursor::ECursorShape::ARROW);
    ASSERT_TRUE(handle.IsValid()) << "the system arrow must always load";
    EXPECT_EQ(handle.kind, CursorKind::SystemShared);
}

TEST(Win32Cursor, ReleasingAStandardCursorDoesNotDestroyIt)
{
    // If ReleaseCursor destroyed a shared handle the process would corrupt a resource used by every
    // other application, so the released handle must simply be dropped.
    CursorHandle handle = LoadSystemCursor(Cursor::ECursorShape::ARROW);
    ASSERT_TRUE(handle.IsValid());

    ReleaseCursor(handle);
    EXPECT_FALSE(handle.IsValid()) << "the handle is dropped after release";

    // And the system cursor is still loadable afterwards, which would fail if it had been destroyed.
    const CursorHandle again = LoadSystemCursor(Cursor::ECursorShape::ARROW);
    EXPECT_TRUE(again.IsValid()) << "the system arrow must still exist";
}

TEST(Win32Cursor, AnImageCursorIsTaggedProcessOwned)
{
    // A 4x4 cursor is enough to prove the tag; the pixels themselves are not compared.
    std::vector<uint8_t> pixels(4u * 4u * 4u, 0x80u);
    const CursorHandle handle = CreateImageCursor(pixels.data(), 4u, 4u, 2, 2);
    EXPECT_TRUE(handle.IsValid()) << "a valid image must produce a cursor";
    if (handle.IsValid())
        EXPECT_EQ(handle.kind, CursorKind::ProcessOwned)
            << "an image cursor is ours and must be destroyed";

    // Clean up: a process-owned handle released here proves the destroy path runs without crashing.
    CursorHandle release = handle;
    ReleaseCursor(release);
    EXPECT_FALSE(release.IsValid());
}

TEST(Win32Cursor, ReleasingAnAlreadyReleasedCursorIsSafe)
{
    CursorHandle handle = LoadSystemCursor(Cursor::ECursorShape::IBEAM);
    ReleaseCursor(handle);
    ReleaseCursor(handle); // must not double-free
    EXPECT_FALSE(handle.IsValid());
}

TEST(Win32Cursor, ReleasingAnInvalidCursorIsANoOp)
{
    CursorHandle handle;
    ASSERT_FALSE(handle.IsValid());
    ReleaseCursor(handle);
    EXPECT_FALSE(handle.IsValid());
    EXPECT_EQ(handle.kind, CursorKind::SystemShared) << "reset to the safe default";
}

TEST(Win32Cursor, AnOutOfRangeHotspotIsClampedNotRejected)
{
    std::vector<uint8_t> pixels(8u * 8u * 4u, 0xFFu);
    for (const int coordinate : {-1000, 1000})
    {
        auto cursor = CreateImageCursor(pixels.data(), 8u, 8u, coordinate, coordinate);
        EXPECT_TRUE(cursor.IsValid());
        ReleaseCursor(cursor);
    }
}

TEST(Win32Cursor, AZeroSizedImageIsRejectedRatherThanCreatingAGarbageCursor)
{
    const uint8_t pixel[4]{};
    EXPECT_FALSE(CreateImageCursor(pixel, 0u, 1u, 0, 0).IsValid());
    EXPECT_FALSE(CreateImageCursor(pixel, 1u, 0u, 0, 0).IsValid());
    EXPECT_FALSE(CreateImageCursor(nullptr, 1u, 1u, 0, 0).IsValid());
}
