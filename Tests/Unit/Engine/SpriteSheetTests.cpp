#include <gtest/gtest.h>
#include <Assets/SpriteSheet.h>
#include <Assets/SpriteGeometry.h>
#include <Json/json.hpp>
#include <algorithm>
#include <limits>

namespace
{
using namespace NLS::Core;
AssetMeta SheetMeta()
{
    AssetMeta meta; meta.id = AssetId::New(); meta.assetType = AssetType::Texture;
    meta.settings["TEXTURE_TYPE"] = "sprite";
    return meta;
}

TEST(SpriteSheet, SingleModeKeepsTheExistingBinaryAndTextureIdentity)
{
    auto meta = SheetMeta(); std::string error;
    const auto original = BuildSingleSpriteArtifact(meta,32,16,"texture:main","Hero",error); ASSERT_TRUE(original);
    const auto sprites = BuildSpriteArtifacts(meta,32,16,"texture:main","Hero",error);
    ASSERT_TRUE(sprites); ASSERT_EQ(sprites->size(),1);
    EXPECT_EQ(SerializeSpriteArtifact(sprites->front()),SerializeSpriteArtifact(*original));
    ArtifactWriteRequest request; request.primarySubAssetKey = "texture:main";
    request.artifacts.emplace_back("texture:main",ArtifactType::Texture,"texture","Main.ntexture",std::vector<uint8_t>{1});
    ASSERT_TRUE(AppendSpriteArtifacts(request,meta,32,16,"texture:main","Hero",error)) << error;
    ASSERT_EQ(request.artifacts.size(),2); EXPECT_EQ(request.primarySubAssetKey,"texture:main");
    EXPECT_EQ(request.artifacts.front().payload,std::vector<uint8_t>{1});
    ArtifactManifest manifest;manifest.dependencies.assign(request.dependencies.begin(),request.dependencies.end());
    EXPECT_TRUE(HasCurrentSpriteCompilerDependency(manifest,meta));
    for(auto& dependency:manifest.dependencies)if(dependency.value==SpriteCompilerDependency)dependency.hashOrVersion="1";
    EXPECT_FALSE(HasCurrentSpriteCompilerDependency(manifest,meta));
    manifest.dependencies.clear();EXPECT_FALSE(HasCurrentSpriteCompilerDependency(manifest,meta));
    meta.settings["TEXTURE_TYPE"]="default";EXPECT_TRUE(HasCurrentSpriteCompilerDependency(manifest,meta));
}

TEST(SpriteSheet, GridReslicingAndMetadataReorderingRetainPersistentIdentitiesAndNames)
{
    SpriteGridSettings settings; settings.cellWidth = 16; settings.cellHeight = 8;
    std::string error;
    auto slices = GenerateGridSpriteSlices(32,16,settings,{},error); ASSERT_TRUE(slices) << error;
    ASSERT_EQ(slices->size(),4); (*slices)[2].name = "Renamed frame";
    const auto identity = (*slices)[2].id;
    std::reverse(slices->begin(),slices->end());
    const auto encoded = SerializeSpriteSlices(*slices,error); ASSERT_FALSE(encoded.empty()) << error;
    const auto decoded = DeserializeSpriteSlices(encoded,error); ASSERT_TRUE(decoded) << error;
    const auto repeated = GenerateGridSpriteSlices(32,16,settings,*decoded,error); ASSERT_TRUE(repeated) << error;
    EXPECT_EQ((*repeated)[2].id,identity); EXPECT_EQ((*repeated)[2].name,"Renamed frame");
    auto meta = SheetMeta(); meta.settings[SpriteImportModeSetting] = "Multiple";
    meta.settings[SpriteSlicesSetting] = encoded;
    const auto built = BuildSpriteArtifacts(meta,32,16,"texture:main","Sheet",error); ASSERT_TRUE(built) << error;
    ASSERT_EQ(built->size(),4);
    for (const auto& sprite : *built)
    {
        EXPECT_EQ(sprite.textureAssetId,meta.id); EXPECT_EQ(sprite.sourceWidth,32); EXPECT_EQ(sprite.sourceHeight,16);
        EXPECT_EQ(sprite.SubAssetKey(),"sprite:"+sprite.id);
        EXPECT_TRUE(std::any_of(slices->begin(),slices->end(),[&](const auto& slice) {return slice.id == sprite.id && slice.name == sprite.name;}));
    }
}

TEST(SpriteSheet, GridOffsetsPaddingPartialCellsAndCountLimitsAreChecked)
{
    SpriteGridSettings settings; settings.cellWidth = settings.cellHeight = 4;
    settings.offsetX = settings.offsetY = 1; settings.paddingX = settings.paddingY = 1;
    std::string error;
    auto full = GenerateGridSpriteSlices(12,12,settings,{},error); ASSERT_TRUE(full); ASSERT_EQ(full->size(),4);
    EXPECT_EQ(full->back().x,6); EXPECT_EQ(full->back().y,6);
    settings.includePartialCells = true;
    auto partial = GenerateGridSpriteSlices(12,12,settings,{},error); ASSERT_TRUE(partial); ASSERT_EQ(partial->size(),9);
    EXPECT_EQ(partial->back().x,11); EXPECT_EQ(partial->back().width,1); EXPECT_EQ(partial->back().height,1);
    settings.cellWidth = 0; EXPECT_FALSE(GenerateGridSpriteSlices(12,12,settings,{},error));
    settings = {}; settings.cellWidth = settings.cellHeight = 1;
    EXPECT_FALSE(GenerateGridSpriteSlices(UINT32_MAX,UINT32_MAX,settings,{},error));
}

TEST(SpriteSheet, InvalidMetadataAndDuplicateKeysDoNotPartiallyAppendArtifacts)
{
    auto meta = SheetMeta(); meta.settings[SpriteImportModeSetting] = "multiple";
    std::string error;
    auto slices = GenerateGridSpriteSlices(32,16,{}, {},error); ASSERT_TRUE(slices); ASSERT_EQ(slices->size(),2);
    const auto valid = SerializeSpriteSlices(*slices,error); ASSERT_FALSE(valid.empty());
    ArtifactWriteRequest request; request.primarySubAssetKey = "texture:main";
    request.artifacts.emplace_back("texture:main",ArtifactType::Texture,"texture","Main.ntexture",std::vector<uint8_t>{7});
    for (const auto& invalid : {std::string("{bad"),std::string("{\"version\":99,\"sprites\":[]}")})
    {
        meta.settings[SpriteSlicesSetting] = invalid;
        EXPECT_FALSE(AppendSpriteArtifacts(request,meta,32,16,"texture:main","Sheet",error));
        EXPECT_EQ(request.artifacts.size(),1); EXPECT_FALSE(error.empty());
    }
    auto json = nlohmann::json::parse(valid);
    json["sprites"][1]["id"] = json["sprites"][0]["id"];
    meta.settings[SpriteSlicesSetting] = json.dump();
    EXPECT_FALSE(AppendSpriteArtifacts(request,meta,32,16,"texture:main","Sheet",error));
    EXPECT_EQ(request.artifacts.size(),1);
    meta.settings[SpriteSlicesSetting] = valid;
    EXPECT_FALSE(AppendSpriteArtifacts(request,meta,8,8,"texture:main","Sheet",error));
    EXPECT_EQ(request.artifacts.size(),1);
    ASSERT_TRUE(AppendSpriteArtifacts(request,meta,32,16,"texture:main","Sheet",error));
    ASSERT_EQ(request.artifacts.size(),3);
    EXPECT_FALSE(AppendSpriteArtifacts(request,meta,32,16,"texture:main","Sheet",error));
    EXPECT_EQ(request.artifacts.size(),3); EXPECT_EQ(request.primarySubAssetKey,"texture:main");
}

TEST(SpriteSheet, MultipleModeCanPublishNoSlicesWithoutReplacingTheTexture)
{
    auto meta = SheetMeta(); meta.settings[SpriteImportModeSetting] = "multiple";
    std::string error;
    const auto sprites = BuildSpriteArtifacts(meta,32,16,"texture:main","Sheet",error);
    ASSERT_TRUE(sprites); EXPECT_TRUE(sprites->empty());
    meta.settings[SpriteSlicesSetting] = SerializeSpriteSlices({},error);
    ASSERT_FALSE(meta.settings[SpriteSlicesSetting].empty());
    EXPECT_TRUE(BuildSpriteArtifacts(meta,32,16,"texture:main","Sheet",error)->empty());
    meta.settings[SpriteImportModeSetting] = "unsupported";
    EXPECT_FALSE(BuildSpriteArtifacts(meta,32,16,"texture:main","Sheet",error));
}
TEST(SpriteSheet, BorderedSlicesRoundTripAndResliceWithPersistentIdentity)
{
    std::string error;SpriteGridSettings grid;grid.cellWidth=grid.cellHeight=16;
    auto slices=GenerateGridSpriteSlices(32,16,grid,{},error);ASSERT_TRUE(slices);
    const auto legacy=SerializeSpriteSlices(*slices,error);EXPECT_EQ(nlohmann::json::parse(legacy)["version"],1);
    slices->front().border={2,3,4,5};const auto id=slices->front().id;
    const auto text=SerializeSpriteSlices(*slices,error);EXPECT_EQ(nlohmann::json::parse(text)["version"],2);
    const auto loaded=DeserializeSpriteSlices(text,error);ASSERT_TRUE(loaded)<<error;
    EXPECT_EQ(loaded->front().border,slices->front().border);
    const auto repeated=GenerateGridSpriteSlices(32,16,grid,*loaded,error);ASSERT_TRUE(repeated);
    EXPECT_EQ(repeated->front().id,id);EXPECT_EQ(repeated->front().border,slices->front().border);
    auto meta=SheetMeta();meta.settings[SpriteImportModeSetting]="multiple";meta.settings[SpriteSlicesSetting]=text;
    const auto artifacts=BuildSpriteArtifacts(meta,32,16,"texture:main","Sheet",error);ASSERT_TRUE(artifacts)<<error;
    EXPECT_EQ(artifacts->front().border,slices->front().border);
    auto invalid=nlohmann::json::parse(text);invalid["sprites"][0]["border"][0]=-1;
    EXPECT_FALSE(DeserializeSpriteSlices(invalid.dump(),error));
    invalid=nlohmann::json::parse(text);invalid["sprites"][0]["border"][0]=1.5;
    EXPECT_FALSE(DeserializeSpriteSlices(invalid.dump(),error));
    slices->front().border={UINT32_MAX,0,UINT32_MAX,0};EXPECT_TRUE(SerializeSpriteSlices(*slices,error).empty());
}

TEST(SpriteSheet, AlphaSlicingPreservesRegionsAndDistinguishesDiagonalPixels)
{
    std::vector<uint8_t> rgba(8*6*4);
    const auto pixel=[&](int x,int y,uint8_t alpha=255){rgba[(y*8+x)*4+3]=alpha;};
    for(int y=1;y<3;++y)for(int x=1;x<3;++x)pixel(x,y);
    for(int x=5;x<8;++x)pixel(x,4);
    pixel(4,0,20);
    std::string error;SpriteGridSettings defaults;
    auto slices=GenerateAlphaSpriteSlices(rgba,8,6,30,1,defaults,{},error);ASSERT_TRUE(slices)<<error;
    ASSERT_EQ(slices->size(),2);EXPECT_EQ(slices->front().x,1);EXPECT_EQ(slices->front().y,1);
    EXPECT_EQ(slices->front().width,2);EXPECT_EQ(slices->front().height,2);
    slices->front().name="Retained name";const auto id=slices->front().id;
    auto repeated=GenerateAlphaSpriteSlices(rgba,8,6,30,1,defaults,*slices,error);ASSERT_TRUE(repeated);
    EXPECT_EQ(repeated->front().id,id);EXPECT_EQ(repeated->front().name,"Retained name");
    const auto filtered=GenerateAlphaSpriteSlices(rgba,8,6,30,4,defaults,{},error);ASSERT_TRUE(filtered);EXPECT_EQ(filtered->size(),1);
    rgba.assign(2*2*4,0);rgba[3]=255;rgba[15]=255;
    const auto diagonal=GenerateAlphaSpriteSlices(rgba,2,2,0,1,defaults,{},error);ASSERT_TRUE(diagonal);EXPECT_EQ(diagonal->size(),2);
    EXPECT_FALSE(GenerateAlphaSpriteSlices(rgba,3,3,0,1,defaults,{},error));
    rgba.assign(16,0);const auto empty=GenerateAlphaSpriteSlices(rgba,2,2,0,1,defaults,{},error);ASSERT_TRUE(empty);EXPECT_TRUE(empty->empty());
}

TEST(SpriteAlphaGeometry, KeepsOriginalSizePivotAndSubrectIdentityWhileExactlyCoveringOpaquePixels)
{
    auto meta=SheetMeta();std::string error;
    auto sprite=BuildSingleSpriteArtifact(meta,12,8,"texture:main","Frame",error);ASSERT_TRUE(sprite);
    sprite->x=2;sprite->y=1;sprite->width=6;sprite->height=5;sprite->pivot={.25f,.75f};sprite->pixelsPerUnit=2;
    const auto identity=sprite->SubAssetKey();
    std::vector<uint8_t> pixels(12*8*4);
    // A ring with a hole, plus a disconnected pixel. Also opaque pixels outside
    // this slice that must not affect its trim or mesh.
    for(uint32_t y=1;y<4;++y)for(uint32_t x=1;x<4;++x)
        pixels[((sprite->y+y)*12+sprite->x+x)*4+3]=(x==2&&y==2)?0:255;
    pixels[((sprite->y+4)*12+sprite->x+5)*4+3]=80;pixels[3]=255;
    ASSERT_TRUE(BuildSpriteAlphaGeometry(*sprite,{true,true,100},pixels,error))<<error;
    EXPECT_EQ(sprite->SubAssetKey(),identity);EXPECT_EQ(sprite->width,6);EXPECT_EQ(sprite->height,5);
    EXPECT_EQ(*sprite->trim,(SpritePixelRect{1,1,3,3}));
    EXPECT_EQ(sprite->pivot,(std::array<float,2>{.25f,.75f}));
    EXPECT_EQ(sprite->LocalRect(),(std::array<float,4>{-.25f,-1.375f,1.25f,.125f}));
    std::vector<int> coverage(6*5);
    for(const auto& rect:sprite->meshPatches)for(uint32_t y=rect[1];y<rect[1]+rect[3];++y)
        for(uint32_t x=rect[0];x<rect[0]+rect[2];++x)++coverage[y*6+x];
    for(uint32_t y=0;y<5;++y)for(uint32_t x=0;x<6;++x)
        EXPECT_EQ(coverage[y*6+x],pixels[((sprite->y+y)*12+sprite->x+x)*4+3]>100?1:0)<<x<<","<<y;
    const auto geometry=BuildSimpleSpriteGeometry(*sprite,error);ASSERT_TRUE(geometry)<<error;
    EXPECT_EQ(geometry->patches.size(),sprite->meshPatches.size());
    auto untrimmed=*sprite;untrimmed.trim.reset();
    const auto tightBounds=BuildSimpleSpriteGeometry(untrimmed,error);ASSERT_TRUE(tightBounds);
    EXPECT_EQ(tightBounds->bounds,geometry->bounds)<<"Tight-only culling must use mesh bounds without changing the original size";
    const auto bytes=SerializeSpriteArtifact(*sprite);ASSERT_GT(bytes.size(),8);EXPECT_EQ(bytes[4],3);
    const auto loaded=DeserializeSpriteArtifact(bytes,error);ASSERT_TRUE(loaded)<<error;
    EXPECT_EQ(loaded->trim,sprite->trim);EXPECT_EQ(loaded->meshPatches,sprite->meshPatches);
    EXPECT_EQ(SerializeSpriteArtifact(*loaded),bytes);
    for(size_t size=0;size<bytes.size();++size)EXPECT_FALSE(DeserializeSpriteArtifact(std::span(bytes).first(size),error));
    auto invalid=*sprite;invalid.trim=SpritePixelRect{UINT32_MAX,0,2,2};EXPECT_TRUE(SerializeSpriteArtifact(invalid).empty());
    invalid=*sprite;invalid.meshPatches.push_back({0,0,1,1});EXPECT_TRUE(SerializeSpriteArtifact(invalid).empty());
}

TEST(SpriteAlphaGeometry, EmptyImagesAndMissingPixelsAreExplicitAndFailedImportsAreAtomic)
{
    auto meta=SheetMeta();meta.settings["SPRITE_TRIM_TRANSPARENT"]="true";meta.settings["SPRITE_TIGHT_MESH"]="true";
    std::string error;ArtifactWriteRequest request;request.artifacts.emplace_back("texture:main",ArtifactType::Texture,"texture","image",std::vector<uint8_t>{1});
    EXPECT_FALSE(AppendSpriteArtifacts(request,meta,4,4,"texture:main","Empty",error));EXPECT_EQ(request.artifacts.size(),1);
    std::vector<uint8_t> pixels(4*4*4);
    auto built=BuildSpriteArtifacts(meta,4,4,"texture:main","Empty",error,pixels);ASSERT_TRUE(built)<<error;
    EXPECT_FALSE(BuildSingleSpriteArtifact(meta,4,4,"texture:main","Empty",error));
    const auto single=BuildSingleSpriteArtifact(meta,4,4,"texture:main","Empty",error,pixels);ASSERT_TRUE(single)<<error;
    EXPECT_EQ(SerializeSpriteArtifact(*single),SerializeSpriteArtifact(built->front()));
    EXPECT_EQ(*built->front().trim,(SpritePixelRect{}));EXPECT_TRUE(built->front().hasTightMesh);EXPECT_TRUE(built->front().meshPatches.empty());
    EXPECT_TRUE(BuildSimpleSpriteGeometry(built->front(),error)->patches.empty());
    EXPECT_EQ(BuildSlicedSpriteGeometry(built->front(),2,2,error)->count,0);
    EXPECT_TRUE(BuildTiledSpriteGeometry(built->front(),2,2,error)->patches.empty());
    pixels[3]=255;built=BuildSpriteArtifacts(meta,4,4,"texture:main","Empty",error,pixels);ASSERT_TRUE(built)<<error;
    EXPECT_EQ(*built->front().trim,(SpritePixelRect{0,0,1,1}));
    meta.settings["SPRITE_ALPHA_THRESHOLD"]="255";
    built=BuildSpriteArtifacts(meta,4,4,"texture:main","Empty",error,pixels);ASSERT_TRUE(built);EXPECT_TRUE(built->front().meshPatches.empty());
    for(const auto* invalid:{"-1","256","nan","2.5","3junk"})
    {meta.settings["SPRITE_ALPHA_THRESHOLD"]=invalid;EXPECT_FALSE(BuildSpriteArtifacts(meta,4,4,"texture:main","Empty",error,pixels));}
}

TEST(SpriteAlphaGeometry, VersionThreeMetadataKeepsSettingsAcrossReorderResliceAndReimport)
{
    std::string error;SpriteGridSettings grid;grid.cellWidth=grid.cellHeight=4;
    auto slices=GenerateGridSpriteSlices(8,4,grid,{},error);ASSERT_TRUE(slices);
    slices->front().alpha={true,true,37};const auto original=slices->front();
    auto text=SerializeSpriteSlices(*slices,error);EXPECT_EQ(nlohmann::json::parse(text)["version"],3);
    auto loaded=DeserializeSpriteSlices(text,error);ASSERT_TRUE(loaded)<<error;std::reverse(loaded->begin(),loaded->end());
    const auto resliced=GenerateGridSpriteSlices(8,4,grid,*loaded,error);ASSERT_TRUE(resliced);
    EXPECT_EQ(resliced->front().id,original.id);EXPECT_EQ(resliced->front().alpha,original.alpha);
    auto meta=SheetMeta();meta.settings[SpriteImportModeSetting]="multiple";meta.settings[SpriteSlicesSetting]=text;
    std::vector<uint8_t> pixels(8*4*4);pixels[(1*8+1)*4+3]=100;
    auto built=BuildSpriteArtifacts(meta,8,4,"texture:main","Sheet",error,pixels);ASSERT_TRUE(built)<<error;
    EXPECT_EQ(built->front().id,original.id);EXPECT_EQ(*built->front().trim,(SpritePixelRect{1,1,1,1}));
    pixels[(2*8+2)*4+3]=255;
    built=BuildSpriteArtifacts(meta,8,4,"texture:main","Renamed",error,pixels);ASSERT_TRUE(built);
    EXPECT_EQ(built->front().id,original.id);EXPECT_EQ(*built->front().trim,(SpritePixelRect{1,1,2,2}));
    auto invalid=nlohmann::json::parse(text);invalid["sprites"][0]["alpha"]["threshold"]=256;
    EXPECT_FALSE(DeserializeSpriteSlices(invalid.dump(),error));
    invalid=nlohmann::json::parse(text);invalid["sprites"][0]["alpha"]["trim"]="true";
    EXPECT_FALSE(DeserializeSpriteSlices(invalid.dump(),error));
}

TEST(SpriteAlphaGeometry, TrimmedTilesRetainOriginalRepeatPeriodAndPartialTileUv)
{
    std::string error;auto sprite=BuildSingleSpriteArtifact(SheetMeta(),4,4,"texture:main","Tile",error);ASSERT_TRUE(sprite);
    sprite->pixelsPerUnit=1;sprite->pivot={0,0};sprite->trim=SpritePixelRect{1,1,2,2};
    const auto tiled=BuildTiledSpriteGeometry(*sprite,10,6,error);ASSERT_TRUE(tiled)<<error;ASSERT_EQ(tiled->patches.size(),6);
    EXPECT_EQ(tiled->patches[0].localRect,(std::array<float,4>{1,1,3,3}));
    EXPECT_EQ(tiled->patches[1].localRect,(std::array<float,4>{5,1,7,3}));
    EXPECT_EQ(tiled->patches[2].localRect,(std::array<float,4>{9,1,10,3}));
    EXPECT_EQ(tiled->patches[2].uvRect,(std::array<float,4>{.25f,.25f,.5f,.75f}));
    EXPECT_EQ(tiled->patches.back().localRect,(std::array<float,4>{9,5,10,6}));
    sprite->border={1,1,1,1};const auto sliced=BuildSlicedSpriteGeometry(*sprite,10,6,error);ASSERT_TRUE(sliced);
    ASSERT_EQ(sliced->count,1);EXPECT_EQ(sliced->patches[0].localRect,(std::array<float,4>{1,1,9,5}));
}

TEST(SpriteAlphaGeometry, DenseRegionsMergeAndExcessiveTessellationFailsWithoutReplacingTheArtifact)
{
    std::string error;auto sprite=BuildSingleSpriteArtifact(SheetMeta(),513,513,"texture:main","Noise",error);ASSERT_TRUE(sprite);
    std::vector<uint8_t> pixels(513*513*4,255);
    ASSERT_TRUE(BuildSpriteAlphaGeometry(*sprite,{true,true,0},pixels,error))<<error;
    ASSERT_EQ(sprite->meshPatches.size(),1);EXPECT_EQ(sprite->meshPatches.front(),(SpritePixelRect{0,0,513,513}));
    const auto before=SerializeSpriteArtifact(*sprite);
    for(uint32_t y=0;y<513;++y)for(uint32_t x=0;x<513;++x)pixels[(y*513+x)*4+3]=((x+y)%2)?0:255;
    EXPECT_FALSE(BuildSpriteAlphaGeometry(*sprite,{true,true,0},pixels,error));EXPECT_NE(error.find("65,536"),std::string::npos);
    EXPECT_EQ(SerializeSpriteArtifact(*sprite),before);
}
}
