#include <gtest/gtest.h>

#include "Rendering/Context/DriverInternal.h"

TEST(RenderPassProfileScopeTests, ResolvePassProfileScopeNameUsesDebugName)
{
    NLS::Render::RenderPassCommandInput input;
    input.kind = NLS::Render::RenderPassCommandKind::Helper;
    input.debugName = "SelectionOutlinePass";

    EXPECT_STREQ(
        NLS::Render::Detail::ResolvePassProfileScopeName(input),
        "SelectionOutlinePass");
}

TEST(RenderPassProfileScopeTests, ResolvePassProfileScopeNameFallsBackToPassKind)
{
    NLS::Render::RenderPassCommandInput input;
    input.kind = NLS::Render::RenderPassCommandKind::Lighting;

    EXPECT_STREQ(
        NLS::Render::Detail::ResolvePassProfileScopeName(input),
        "ThreadedLightingPass");
}
