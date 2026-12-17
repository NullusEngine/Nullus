#include <gtest/gtest.h>

#include "GameObject.h"
#include "SceneSystem/SceneManager.h"

#include <chrono>
#include <filesystem>
#include <string>

namespace NLS::Tests
{
namespace
{
class TemporarySceneDirectory final
{
public:
    TemporarySceneDirectory()
    {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        m_path = std::filesystem::temp_directory_path() /
            ("NullusSceneManagerMultiSceneTests-" + std::to_string(stamp));
        std::filesystem::create_directories(m_path);
    }

    ~TemporarySceneDirectory()
    {
        std::error_code error;
        std::filesystem::remove_all(m_path, error);
    }

    const std::filesystem::path& Path() const { return m_path; }

private:
    std::filesystem::path m_path;
};
}

TEST(SceneManagerMultiSceneTests, AdditiveLoadKeepsCurrentSceneAndCanActivateSaveAndUnload)
{
    TemporarySceneDirectory temp;
    const auto firstPath = temp.Path() / "First.scene";
    const auto secondPath = temp.Path() / "Second.scene";

    Engine::Scene source;
    source.CreateGameObject("Loaded Root");
    ASSERT_TRUE(Engine::SceneManager::SaveSceneToPath(source, firstPath.string()));

    Engine::SceneManager scenes;
    auto* original = scenes.GetCurrentScene();
    ASSERT_NE(original, nullptr);
    original->CreateGameObject("Original Root");
    auto& movingRoot = original->CreateGameObject("Moving Root");
    auto& movingChild = original->CreateGameObject("Moving Child");
    movingChild.SetParent(movingRoot);
    movingRoot.GetTransform()->SetLocalPosition({5.0f, 0.0f, 0.0f});
    movingChild.GetTransform()->SetLocalPosition({2.0f, 0.0f, 0.0f});
    const auto worldPositionBefore = movingRoot.GetTransform()->GetWorldPosition();
    ASSERT_TRUE(scenes.LoadSceneAdditive(firstPath.string(), true));
    ASSERT_EQ(scenes.GetLoadedScenes().size(), 2u);
    EXPECT_EQ(scenes.GetCurrentScene(), original);

    const auto beforeActivation = scenes.GetLoadedScenes();
    auto* loaded = beforeActivation[1].scene;
    ASSERT_NE(loaded, nullptr);
    EXPECT_EQ(beforeActivation[1].name, "First");
    EXPECT_EQ(beforeActivation[1].sourcePath, firstPath.string());
    EXPECT_FALSE(beforeActivation[1].active);
    ASSERT_TRUE(scenes.SetActiveScene(*loaded));
    EXPECT_EQ(scenes.GetCurrentScene(), loaded);
    EXPECT_NE(scenes.GetSceneSessionId(*loaded), 0u);

    ASSERT_TRUE(original->TransferGameObjectSubtreeTo(*loaded, movingRoot));
    EXPECT_EQ(movingRoot.GetScene(), loaded);
    EXPECT_EQ(movingChild.GetScene(), loaded);
    EXPECT_EQ(movingRoot.GetParent(), nullptr);
    EXPECT_FLOAT_EQ(movingRoot.GetTransform()->GetWorldPosition().x, worldPositionBefore.x);
    ASSERT_NE(movingRoot.AddComponent<Engine::CameraComponent>(), nullptr);
    EXPECT_TRUE(original->GetFastAccessComponents().cameras.empty());
    EXPECT_EQ(loaded->GetFastAccessComponents().cameras.size(), 1u);

    loaded->CreateGameObject("Edited Root");
    scenes.MarkSceneDirty(*loaded);
    EXPECT_TRUE(scenes.HasUnsavedSceneChanges(*loaded));
    ASSERT_TRUE(scenes.SaveScene(*loaded, secondPath.string()));
    EXPECT_FALSE(scenes.HasUnsavedSceneChanges(*loaded));
    EXPECT_EQ(scenes.GetSceneSourcePath(*loaded), secondPath.string());

    ASSERT_TRUE(scenes.UnloadScene(*loaded));
    EXPECT_EQ(scenes.GetCurrentScene(), original);
    ASSERT_EQ(scenes.GetLoadedScenes().size(), 1u);
    EXPECT_EQ(scenes.GetLoadedScenes().front().scene, original);
}

TEST(SceneManagerMultiSceneTests, SingleSceneReplacementClearsAdditiveScenes)
{
    Engine::SceneManager scenes;
    auto& additive = scenes.CreateEmptyAdditiveScene("Lighting");
    ASSERT_EQ(scenes.GetLoadedScenes().size(), 2u);
    EXPECT_NE(scenes.GetSceneSessionId(additive), 0u);

    scenes.LoadEmptyScene();
    const auto loaded = scenes.GetLoadedScenes();
    ASSERT_EQ(loaded.size(), 1u);
    EXPECT_EQ(loaded.front().scene, scenes.GetCurrentScene());
    EXPECT_TRUE(loaded.front().active);
}
}
