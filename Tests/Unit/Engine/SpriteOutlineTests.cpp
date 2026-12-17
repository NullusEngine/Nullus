#include <gtest/gtest.h>
#include <Assets/SpriteSheet.h>
#include <Json/json.hpp>
#include <algorithm>
#include <limits>

namespace
{
using namespace NLS::Core;
SpriteOutlinePath Rectangle(float x,float y,float width,float height,bool hole=false)
{return {{{x,y},{x+width,y},{x+width,y+height},{x,y+height}},hole};}
AssetMeta OutlineMeta()
{
    AssetMeta meta;meta.id=AssetId::New();meta.assetType=AssetType::Texture;meta.settings["TEXTURE_TYPE"]="sprite";return meta;
}
SpriteArtifact OutlineSprite(uint32_t width=8,uint32_t height=8)
{
    std::string error;auto sprite=BuildSingleSpriteArtifact(OutlineMeta(),width,height,"texture:main","Physics",error);
    if(!sprite)throw std::runtime_error(error);return *sprite;
}

TEST(SpritePhysicsOutline, AlphaExtractionPreservesAHoleAndDisconnectedIslandAndMergesStraightEdges)
{
    std::vector<uint8_t> pixels(8*8*4);
    for(int y=1;y<6;++y)for(int x=1;x<6;++x)
        if(x==1||x==5||y==1||y==5)pixels[(y*8+x)*4+3]=255;
    pixels[(7*8+7)*4+3]=120;
    std::string error;auto paths=GenerateSpriteOutlinePaths(pixels,8,8,0,0,8,8,0,error);ASSERT_TRUE(paths)<<error;
    ASSERT_EQ(paths->size(),3);double area=0;size_t holes=0;
    for(const auto& path:*paths){EXPECT_EQ(path.points.size(),4);area+=SpriteOutlineSignedArea(path.points);holes+=path.hole;}
    EXPECT_EQ(holes,1);EXPECT_DOUBLE_EQ(area,17);
    const auto repeated=GenerateSpriteOutlinePaths(pixels,8,8,0,0,8,8,0,error);ASSERT_TRUE(repeated);EXPECT_EQ(*repeated,*paths);
    const auto filtered=GenerateSpriteOutlinePaths(pixels,8,8,0,0,8,8,120,error);ASSERT_TRUE(filtered);EXPECT_EQ(filtered->size(),2);
    pixels.assign(pixels.size(),0);const auto empty=GenerateSpriteOutlinePaths(pixels,8,8,0,0,8,8,0,error);ASSERT_TRUE(empty);EXPECT_TRUE(empty->empty());
}

TEST(SpritePhysicsOutline, DiagonalPixelsRemainSeparateAndSourceSubrectCoordinatesAreRelative)
{
    std::vector<uint8_t> pixels(12*10*4);
    pixels[(3*12+4)*4+3]=255;pixels[(4*12+5)*4+3]=255;pixels[3]=255;
    std::string error;const auto paths=GenerateSpriteOutlinePaths(pixels,12,10,3,2,6,6,0,error);ASSERT_TRUE(paths)<<error;
    ASSERT_EQ(paths->size(),2);EXPECT_EQ((*paths)[0],Rectangle(1,1,1,1));EXPECT_EQ((*paths)[1],Rectangle(2,2,1,1));
    EXPECT_FALSE(GenerateSpriteOutlinePaths(pixels,12,10,10,0,6,6,0,error));
    EXPECT_FALSE(GenerateSpriteOutlinePaths({},12,10,0,0,6,6,0,error));
}

TEST(SpritePhysicsOutline, ValidatesNestedIslandsAndRejectsSelfIntersectionsOverlapsAndOrphanHoles)
{
    std::string error;
    const std::vector<SpriteOutlinePath> valid{Rectangle(0,0,8,8),Rectangle(2,2,4,4,true),Rectangle(3,3,2,2)};
    EXPECT_TRUE(ValidateSpriteOutlinePaths(valid,8,8,error))<<error;
    for(const auto& invalid:std::vector<std::vector<SpriteOutlinePath>>{
        {Rectangle(1,1,2,2,true)}, {Rectangle(0,0,8,8),Rectangle(1,1,2,2)},
        {Rectangle(0,0,4,4),Rectangle(2,2,4,4)},
        {Rectangle(0,0,8,8),Rectangle(0,2,2,2,true)},
        {{{{0,0},{5,5},{0,5},{5,0}},false}},
        {{{{0,0},{4,0},{4,4},{0,4},{0,0}},false}},
        {Rectangle(0,0,4,4),Rectangle(4,0,4,4)}})
        EXPECT_FALSE(ValidateSpriteOutlinePaths(invalid,8,8,error))<<"Invalid topology must be rejected";
    auto bad=valid;bad[0].points[0][0]=std::numeric_limits<float>::quiet_NaN();EXPECT_FALSE(ValidateSpriteOutlinePaths(bad,8,8,error));
    bad=valid;bad[0].points[0][0]=-1;EXPECT_FALSE(ValidateSpriteOutlinePaths(bad,8,8,error));
}

TEST(SpritePhysicsOutline, OriginalPivotPpuAndFlipConvertToConsistentPhysicsWindingWithoutMutation)
{
    auto sprite=OutlineSprite();sprite.pixelsPerUnit=2;sprite.pivot={.25f,.75f};sprite.hasPhysicsOutline=true;
    sprite.physicsPaths={Rectangle(1,1,6,6),Rectangle(2,2,2,2,true)};const auto original=sprite.physicsPaths;
    for(bool x:{false,true})for(bool y:{false,true})
    {
        const auto paths=sprite.PhysicsPathsInLocal(x,y);ASSERT_EQ(paths.size(),2);
        EXPECT_GT(SpriteOutlineSignedArea(paths[0].points),0);EXPECT_LT(SpriteOutlineSignedArea(paths[1].points),0);
        const SpriteOutlinePoint expected{-.5f*(x?-1:1),.5f*(y?-1:1)};
        EXPECT_NE(std::find(paths[0].points.begin(),paths[0].points.end(),expected),paths[0].points.end());
        EXPECT_EQ(sprite.physicsPaths,original);
    }
    sprite.trim=SpritePixelRect{1,1,6,6};EXPECT_EQ(sprite.PhysicsPathsInLocal(),sprite.PhysicsPathsInLocal(false,false));
}

TEST(SpritePhysicsOutline, PayloadVersionFourRoundTripsAndLegacyVersionsKeepTheirBytes)
{
    auto sprite=OutlineSprite();const auto legacy=SerializeSpriteArtifact(sprite);EXPECT_EQ(legacy[4],1);
    sprite.border={1,1,1,1};const auto bordered=SerializeSpriteArtifact(sprite);EXPECT_EQ(bordered[4],2);
    sprite.trim=SpritePixelRect{1,1,6,6};const auto trimmed=SerializeSpriteArtifact(sprite);EXPECT_EQ(trimmed[4],3);
    sprite.hasPhysicsOutline=true;sprite.physicsPaths={Rectangle(0,0,8,8),Rectangle(2,2,2,2,true)};
    const auto bytes=SerializeSpriteArtifact(sprite);EXPECT_EQ(bytes[4],4);std::string error;
    const auto loaded=DeserializeSpriteArtifact(bytes,error);ASSERT_TRUE(loaded)<<error;
    EXPECT_EQ(loaded->physicsPaths,sprite.physicsPaths);EXPECT_TRUE(loaded->hasPhysicsOutline);EXPECT_EQ(SerializeSpriteArtifact(*loaded),bytes);
    for(size_t size=0;size<bytes.size();++size)EXPECT_FALSE(DeserializeSpriteArtifact(std::span(bytes).first(size),error));
    auto extra=bytes;extra.push_back(0);EXPECT_FALSE(DeserializeSpriteArtifact(extra,error));
    sprite.hasPhysicsOutline=false;sprite.physicsPaths.clear();EXPECT_EQ(SerializeSpriteArtifact(sprite),trimmed);
    sprite.trim.reset();EXPECT_EQ(SerializeSpriteArtifact(sprite),bordered);sprite.border={};EXPECT_EQ(SerializeSpriteArtifact(sprite),legacy);
}

TEST(SpritePhysicsOutline, SettingsAndSheetMetadataRetainIdentityManualPointsAndVersionAcrossReslice)
{
    std::string error;SpriteOutlineSettings settings{SpriteOutlineMode::Custom,37,{Rectangle(.5f,.25f,2,2)}};
    const auto encoded=SerializeSpriteOutlineSettings(settings,error);ASSERT_FALSE(encoded.empty())<<error;
    const auto decoded=DeserializeSpriteOutlineSettings(encoded,error);ASSERT_TRUE(decoded)<<error;EXPECT_EQ(*decoded,settings);
    auto corrupt=nlohmann::json::parse(encoded);corrupt["paths"][0]["hole"]=1;EXPECT_FALSE(DeserializeSpriteOutlineSettings(corrupt.dump(),error));
    corrupt=nlohmann::json::parse(encoded);corrupt["threshold"]=256;EXPECT_FALSE(DeserializeSpriteOutlineSettings(corrupt.dump(),error));
    SpriteGridSettings grid;grid.cellWidth=grid.cellHeight=4;auto slices=GenerateGridSpriteSlices(8,4,grid,{},error);ASSERT_TRUE(slices);
    slices->front().physics=settings;const auto id=slices->front().id;
    const auto text=SerializeSpriteSlices(*slices,error);EXPECT_EQ(nlohmann::json::parse(text)["version"],4);
    const auto saved=DeserializeSpriteSlices(text,error);ASSERT_TRUE(saved)<<error;
    const auto repeated=GenerateGridSpriteSlices(8,4,grid,*saved,error);ASSERT_TRUE(repeated);
    EXPECT_EQ(repeated->front().id,id);EXPECT_EQ(repeated->front().physics,settings);
    auto meta=OutlineMeta();meta.settings[SpriteImportModeSetting]="multiple";meta.settings[SpriteSlicesSetting]=text;
    const auto built=BuildSpriteArtifacts(meta,8,4,"texture:main","Sheet",error);ASSERT_TRUE(built)<<error;
    EXPECT_EQ(built->front().physicsPaths,settings.paths);EXPECT_EQ(built->front().id,id);
    meta.settings.clear();meta.settings["TEXTURE_TYPE"]="sprite";meta.settings["SPRITE_PHYSICS_OUTLINE"]=encoded;
    const auto single=BuildSingleSpriteArtifact(meta,8,4,"texture:main","Single",error);ASSERT_TRUE(single)<<error;
    EXPECT_EQ(single->physicsPaths,settings.paths);
}

TEST(SpritePhysicsOutline, AlphaReimportIsAtomicAndGeometryLimitsDoNotReplacePriorPaths)
{
    auto sprite=OutlineSprite(64,64);sprite.hasPhysicsOutline=true;sprite.physicsPaths={Rectangle(0,0,64,64)};
    const auto before=SerializeSpriteArtifact(sprite);std::string error;std::vector<uint8_t> pixels(64*64*4);
    for(size_t y=0;y<64;++y)for(size_t x=0;x<64;++x)pixels[(y*64+x)*4+3]=(x+y)%2?0:255;
    EXPECT_FALSE(BuildSpritePhysicsOutline(sprite,{SpriteOutlineMode::Alpha},pixels,error));EXPECT_EQ(SerializeSpriteArtifact(sprite),before);
    std::fill(pixels.begin(),pixels.end(),255);ASSERT_TRUE(BuildSpritePhysicsOutline(sprite,{SpriteOutlineMode::Alpha},pixels,error))<<error;
    EXPECT_EQ(sprite.physicsPaths,(std::vector<SpriteOutlinePath>{Rectangle(0,0,64,64)}));
    auto meta=OutlineMeta();meta.settings["SPRITE_PHYSICS_OUTLINE"]=SerializeSpriteOutlineSettings({SpriteOutlineMode::Alpha},error);
    ArtifactWriteRequest request;EXPECT_FALSE(AppendSpriteArtifacts(request,meta,8,8,"texture:main","Missing pixels",error));EXPECT_TRUE(request.artifacts.empty());
}
}
