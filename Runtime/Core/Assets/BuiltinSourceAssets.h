#pragma once

#include "Assets/Asset.h"

#if !defined(__REFLECTION_PARSER__)
#include "Assets/BuiltinSourceAssets.generated.h"
#endif

namespace NLS::Core
{
// Source types whose file contents are handled by their importers or native codecs.
STRUCT(ModelSceneSourceAsset) : BuiltinAsset<AssetType::ModelScene>
{
    GENERATED_BODY()
};

STRUCT(TextureSourceAsset) : BuiltinAsset<AssetType::Texture>
{
    GENERATED_BODY()
};

STRUCT(ShaderSourceAsset) : BuiltinAsset<AssetType::Shader>
{
    GENERATED_BODY()
};

STRUCT(AudioSourceAsset) : BuiltinAsset<AssetType::Audio>
{
    GENERATED_BODY()
};

STRUCT(SceneSourceAsset) : BuiltinAsset<AssetType::Scene>
{
    GENERATED_BODY()
};

STRUCT(ScriptSourceAsset) : BuiltinAsset<AssetType::Script>
{
    GENERATED_BODY()
};

STRUCT(PrefabSourceAsset) : BuiltinAsset<AssetType::Prefab>
{
    GENERATED_BODY()
};

STRUCT(FontSourceAsset) : BuiltinAsset<AssetType::Font>
{
    GENERATED_BODY()
};

STRUCT(ShaderGraphSourceAsset) : BuiltinAsset<AssetType::ShaderGraph>
{
    GENERATED_BODY()
};

STRUCT(ShaderFunctionSourceAsset) : BuiltinAsset<AssetType::ShaderFunction>
{
    GENERATED_BODY()
};

STRUCT(ECSSceneSourceAsset) : BuiltinAsset<AssetType::ECSScene>
{
    GENERATED_BODY()
};

STRUCT(ECSPrefabSourceAsset) : BuiltinAsset<AssetType::ECSPrefab>
{
    GENERATED_BODY()
};

}
