#include <gtest/gtest.h>

#include "Assets/EditorAssetPathUtils.h"

TEST(EditorAssetPathUtilsTests, RecognizesBuiltInModelResourcePaths)
{
    EXPECT_TRUE(NLS::Editor::IsBuiltInResourcePath(":Models\\Cone.fbx"));
    EXPECT_TRUE(NLS::Editor::IsBuiltInResourcePath(":Models/Cube.fbx"));
    EXPECT_TRUE(NLS::Editor::IsBuiltInResourcePath("builtin:Primitive/Cube"));
    EXPECT_FALSE(NLS::Editor::IsBuiltInResourcePath("Models/Cone.fbx"));
    EXPECT_FALSE(NLS::Editor::IsBuiltInResourcePath(""));
}

TEST(EditorAssetPathUtilsTests, FormatsBuiltInResourceDisplayName)
{
    EXPECT_EQ(NLS::Editor::GetBuiltInResourceDisplayName(":Models\\Cone.fbx"), "Cone");
    EXPECT_EQ(NLS::Editor::GetBuiltInResourceDisplayName(":Models/Cube.fbx"), "Cube");
    EXPECT_EQ(NLS::Editor::GetBuiltInResourceDisplayName("builtin:Primitive/Cube"), "Cube");
    EXPECT_EQ(NLS::Editor::GetBuiltInResourceDisplayName(":Models"), "Models");
}
