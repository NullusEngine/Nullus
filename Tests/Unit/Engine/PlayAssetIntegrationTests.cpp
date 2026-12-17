#include <gtest/gtest.h>
#include <Assets/AssetDatabase.h>
#include <Assets/SerializedFile.h>
#include <Assets/AudioWaveform.h>
#include <Core/ServiceLocator.h>
#include <Engine/Assets/AudioClip.h>
#include <Engine/Assets/AssetLoadService.h>
#include <Engine/Assets/RuntimeAssetDatabase.h>
#include <Engine/Components/AudioSourceComponent.h>
#include <Scripting/RuntimePlaySession.h>
#include <filesystem>
#include <fstream>

TEST(PlayAssetIntegrationTests, AudioImportsCooksAndRetainsItsReferenceAcrossSandboxSessions)
{
    namespace A=NLS::Core;namespace E=NLS::Engine;namespace S=NLS::Engine;
    const auto root=std::filesystem::temp_directory_path()/("NullusPlayAudio_"+NLS::Guid::New().ToString());
    std::filesystem::create_directories(root/"Assets");
    struct Cleanup {std::filesystem::path root;~Cleanup(){std::error_code error;std::filesystem::remove_all(root,error);}} cleanup{root};
    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots({root});
    for(const auto* extension:{"wav","mp3","ogg"})
    {
        const auto name=std::string("tone.")+extension;
        std::filesystem::copy_file(std::filesystem::path(NLS_ROOT_DIR)/"Tests/Fixtures/PlayAudio"/name,root/"Assets"/name);
    }
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(databaseRoots));
    for(const auto* extension:{"wav","mp3","ogg"})
    {
        const auto source="Assets/tone."+std::string(extension);
        const bool imported = NLS::Editor::AssetDatabase::ImportAsset(source, databaseRoots);
        std::string diagnostics;
        for (const auto& diagnostic : NLS::Editor::AssetDatabase::GetDiagnostics(databaseRoots))
            diagnostics += diagnostic.code + ": " + diagnostic.message + "\n";
        ASSERT_TRUE(imported)<<source<<"\n"<<diagnostics;
        const auto records = NLS::Editor::AssetDatabase::LoadAllAssetsAtPath(source, databaseRoots);
        ASSERT_EQ(records.size(), 1u);
        EXPECT_EQ(records.front().artifactType,A::ArtifactType::Audio);
        const auto artifactPath = NLS::Editor::AssetDatabase::ResolveArtifactPathAtPath(source, records.front().subAssetKey, databaseRoots);
        std::ifstream file(artifactPath,std::ios::binary);const std::vector<uint8_t> bytes(std::istreambuf_iterator<char>(file),{});
        const auto container=A::ReadSerializedFile(bytes,A::ArtifactType::Audio,1);ASSERT_TRUE(container);
        const auto encoded = A::EncodedAudioBytes(*container);
        std::ifstream original(root / source, std::ios::binary);
        const std::vector<uint8_t> sourceBytes(std::istreambuf_iterator<char>(original), {});
        ASSERT_EQ(encoded.size(), sourceBytes.size());
        EXPECT_TRUE(std::equal(encoded.begin(), encoded.end(), sourceBytes.begin()));
        std::string error;
        const auto pcm = E::DecodeAudio(encoded, error);
        ASSERT_TRUE(pcm) << error;
        A::SerializedFileFileStream stream(artifactPath);
        const auto prefix = stream.ReadPrefix(A::ArtifactType::Audio, 1u, 0u);
        ASSERT_TRUE(prefix);
        const auto waveform = A::ReadAudioWaveform(stream, *prefix);
        ASSERT_TRUE(waveform);
        EXPECT_EQ(waveform->channels, pcm->channels);
        EXPECT_EQ(waveform->peaks.size(), pcm->channels * A::AudioWaveform::IntervalCount);
        EXPECT_TRUE(std::any_of(waveform->peaks.begin(), waveform->peaks.end(), [](const auto& peak)
                                { return peak.maximum > 0.01f || peak.minimum < -0.01f; }));
        auto manifest = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath(source, databaseRoots);
        ASSERT_TRUE(manifest);
        E::RuntimeManifestBuilder builder;builder.AddArtifactManifest(*manifest);
        const auto cooked=builder.Build({{records.front().assetId,records.front().subAssetKey}},"win64-dx12");
        ASSERT_FALSE(cooked.manifest.entries.empty());
        auto runtimeManifest=cooked.manifest;
        runtimeManifest.entries.front().artifactPath=artifactPath.string();
        E::RuntimeAssetDatabase runtimeDatabase(std::move(runtimeManifest));
        auto* previous=NLS::Core::ServiceLocator::Contains<E::RuntimeAssetDatabase>()?&NLS::Core::ServiceLocator::Get<E::RuntimeAssetDatabase>():nullptr;
        NLS::Core::ServiceLocator::Provide(runtimeDatabase);
        struct Restore {E::RuntimeAssetDatabase* previous;~Restore(){if(previous)NLS::Core::ServiceLocator::Provide(*previous);else NLS::Core::ServiceLocator::Remove<E::RuntimeAssetDatabase>();}} restore{previous};
        A::ResourceLifetimeRegistry lifetime;
        E::AssetLoadService assets(runtimeDatabase, root, &lifetime);
        auto* previousAssets = A::ServiceLocator::Contains<E::AssetLoadService>()
            ? &A::ServiceLocator::Get<E::AssetLoadService>() : nullptr;
        A::ServiceLocator::Provide(assets);
        struct RestoreAssets
        {
            E::AssetLoadService* previous;
            ~RestoreAssets()
            {
                if (previous) A::ServiceLocator::Provide(*previous);
                else A::ServiceLocator::Remove<E::AssetLoadService>();
            }
        } restoreAssets{previousAssets};
        const auto id=S::ObjectIdentifier::Asset(E::AssetId(records.front().assetId.GetGuid()),S::MakeLocalIdentifierInFile(records.front().assetId.GetGuid(),records.front().subAssetKey),source);
        auto clip=E::LoadAudioClip(id,error);ASSERT_TRUE(clip)<<error;ASSERT_TRUE(clip->GetPcm());
        E::SceneManager scenes("");scenes.LoadEmptyScene();
        auto* authored=scenes.GetCurrentScene()->CreateGameObject("Audio").AddComponent<E::AudioSourceComponent>();
        authored->SetClip(S::ObjectRef<E::AudioClip>(clip.Get()));authored->SetLoop(true);
        auto device=E::AudioDevice::CreateOffline();NLS::Scripting::ScriptRuntime scripts;ASSERT_TRUE(scripts.Initialize({}).Succeeded());
        for(uint64_t sessionId=400;sessionId<402;++sessionId)
        {
            ASSERT_TRUE(scenes.BeginPlaySandbox());NLS::Scripting::RuntimePlaySession session;
            auto* runtimeSource=scenes.GetCurrentScene()->GetGameObjects().front()->GetComponent<E::AudioSourceComponent>();
            ASSERT_NE(runtimeSource,nullptr);
            EXPECT_NE(runtimeSource->GetClip().GetInstanceID(),NLS::InstanceID_None);
            ASSERT_TRUE(session.Begin(scripts,scenes,sessionId,device).Succeeded());scenes.GetCurrentScene()->Play();session.Tick(.02f);
            EXPECT_EQ(device->GetVoiceCount(sessionId),1u)<<runtimeSource->LastError();
            session.End();EXPECT_EQ(device->GetVoiceCount(sessionId),0u);ASSERT_TRUE(scenes.DiscardPlaySandbox());
            EXPECT_EQ(authored->GetClip().Get(),clip.Get());EXPECT_EQ(scenes.GetCurrentScene()->GetGameObjects().size(),1u);
        }
    }
}
