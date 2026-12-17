#include "Tests/Support/ReflectionRuntimeTestFixture.h"

#include "Inspector/PropertyTypeTraits.h"
#include "Panels/ComponentSearchPanel.h"

#include "Components/MeshFilter.h"
#include "GameObject.h"

TEST_F(ReflectionRuntimeTestFixture, TagsDriveInspectorMetadata)
{
    const auto type = NLS::meta::Type::GetFromName("NLS::meta::MetaParserFieldMethodSample");
    ASSERT_TRUE(type.IsValid());

    const auto value = NLS::Editor::BuildEditorPropertyMetadata(type.GetField("inspectorMetadataValue"));
    EXPECT_TRUE(value.readOnly);
    EXPECT_TRUE(value.advanced);
    EXPECT_TRUE(NLS::Editor::BuildEditorPropertyMetadata(type.GetField("inspectorNotes")).multiline);
    EXPECT_TRUE(NLS::Editor::BuildEditorPropertyMetadata(type.GetField("inspectorHiddenValue")).hideInInspector);
    EXPECT_TRUE(NLS::Editor::BuildEditorPropertyMetadata(type.GetField("inspectorFlagValue")).flags);
    EXPECT_TRUE(NLS::Editor::BuildEditorPropertyMetadata(type.GetField("inspectorColorValue")).colorUsage);
}

TEST_F(ReflectionRuntimeTestFixture, ComponentTagPreventsDuplicateEditorAddition)
{
    NLS::Engine::GameObject object("Tag metadata test");
    const auto type = NLS_TYPEOF(NLS::Engine::MeshFilter);
    ASSERT_TRUE(type.IsValid());
    ASSERT_TRUE(NLS::Editor::ComponentSearchPanel::IsTypeAddableToGameObject(type, &object));
    ASSERT_NE(object.AddComponent<NLS::Engine::MeshFilter>(), nullptr);
    EXPECT_FALSE(NLS::Editor::ComponentSearchPanel::IsTypeAddableToGameObject(type, &object));
    EXPECT_EQ(NLS::Editor::ComponentSearchPanel::GetAddabilityReason(type, &object),
        "This component does not allow multiple instances");
}
