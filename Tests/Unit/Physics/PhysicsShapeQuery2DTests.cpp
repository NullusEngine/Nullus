#include <gtest/gtest.h>
#include <Physics/PhysicsWorld2D.h>
#include <Physics/Geometry2D.h>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <set>
#include <type_traits>

namespace
{
using namespace NLS::Physics;
using NLS::Maths::Vector2;
// Existing clients allocate this DTO. New shape queries must not enlarge it.
static_assert(sizeof(QueryHit2D)==72 && offsetof(QueryHit2D,subShapeId)==68);
static_assert(std::is_standard_layout_v<ShapeQueryHit2D>);
std::shared_ptr<PhysicsWorld2D> QueryWorld2D()
{ std::string error; auto world=PhysicsWorld2D::Create(error); EXPECT_TRUE(world)<<error; return world; }
ShapeHandle2D BoxAt(const std::shared_ptr<PhysicsWorld2D>& world,Vector2 position,Vector2 half={0.5f,0.5f},const ShapeSettings2D& shape={})
{ BodySettings2D body; body.position=position; return world->AddBox(world->CreateBody(body),half,shape); }
}

TEST(PhysicsShapeQuery2DTests, BoxCapsuleCircleAndConvexSweepsHaveAnalyticalContactDistances)
{
    auto world=QueryWorld2D(); ASSERT_TRUE(world); const auto target=BoxAt(world,{5,0},{0.5f,10}); ASSERT_TRUE(target.IsValid());
    QueryGeometry2D geometry; ShapeQueryHit2D hit; ShapeQueryStatus status;
    auto read=world->Read(); ASSERT_TRUE(read->SweepShape(geometry,{0,0},0,{2,0},10,hit,&status)); EXPECT_EQ(status,ShapeQueryStatus::Success); EXPECT_NEAR(hit.distance,4,0.015f);
    geometry.type=QueryGeometryType2D::Box; geometry.halfExtents={0.5f,0.25f};
    ASSERT_TRUE(read->SweepShape(geometry,{0,0},0,{1,0},10,hit)); EXPECT_NEAR(hit.distance,4,0.015f); EXPECT_NEAR(hit.position.x,4.5f,0.015f); EXPECT_LT(hit.normal.x,-0.99f);
    ASSERT_TRUE(read->SweepShape(geometry,{0,0},0.7853981634f,{1,0},10,hit)); EXPECT_NEAR(hit.distance,4.5f-0.75f/std::sqrt(2.f),0.015f);
    geometry.type=QueryGeometryType2D::Capsule; geometry.radius=0.25f; geometry.halfHeight=1;
    ASSERT_TRUE(read->SweepShape(geometry,{0,0},0,{1,0},10,hit)); EXPECT_NEAR(hit.distance,4.25f,0.015f);
    ASSERT_TRUE(read->SweepShape(geometry,{0,0},1.5707963268f,{1,0},10,hit)); EXPECT_NEAR(hit.distance,3.25f,0.015f);
    geometry.halfHeight=0; ASSERT_TRUE(read->SweepShape(geometry,{0,0},0,{1,0},10,hit)); EXPECT_NEAR(hit.distance,4.25f,0.015f);
    geometry.type=QueryGeometryType2D::ConvexPolygon; geometry.vertices={{0,0},{1,0},{0,2}};
    ASSERT_TRUE(read->SweepShape(geometry,{0,0},0,{1,0},10,hit)); EXPECT_NEAR(hit.distance,3.5f,0.015f); EXPECT_EQ(hit.shape,target); EXPECT_TRUE(hit.hasPointAndNormal); EXPECT_FALSE(hit.initialOverlap);
}

TEST(PhysicsShapeQuery2DTests, CapsuleAndTriangleOverlapsUseRealGeometryRatherThanBoundingRectangles)
{
    auto world=QueryWorld2D(); ASSERT_TRUE(world); BodySettings2D settings; settings.position={0.49f,1.49f}; const auto corner=world->AddCircle(world->CreateBody(settings),0.05f); ASSERT_TRUE(corner.IsValid());
    QueryGeometry2D geometry; geometry.type=QueryGeometryType2D::Capsule; geometry.radius=0.5f; geometry.halfHeight=1;
    EXPECT_TRUE(world->Read()->OverlapShape(geometry,{0,0},0).empty()); geometry.type=QueryGeometryType2D::Box; geometry.halfExtents={0.5f,1.5f};
    EXPECT_EQ(world->Read()->OverlapShape(geometry,{0,0},0).size(),1u);
    ASSERT_TRUE(world->Remove(world->GetShapeBody(corner))); const std::array<Vector2,3> triangle{{{0,0},{4,0},{0,4}}};
    const auto target=world->AddConvexPolygon(world->CreateBody(),triangle); ASSERT_TRUE(target.IsValid());
    geometry.halfExtents={0.1f,0.1f}; EXPECT_TRUE(world->Read()->OverlapShape(geometry,{3,3},0).empty());
    const auto hits=world->Read()->OverlapShape(geometry,{1,1},0); ASSERT_EQ(hits.size(),1u); EXPECT_EQ(hits[0].shape,target); EXPECT_FALSE(hits[0].hasPointAndNormal); EXPECT_FALSE(hits[0].initialOverlap);
}

TEST(PhysicsShapeQuery2DTests, BorrowedShapePoseIncludesLocalOffsetsAndExcludesEveryShapeOnItsBody)
{
    auto world=QueryWorld2D(); ASSERT_TRUE(world); BodySettings2D settings; settings.position={-2,4}; settings.rotation=0.4f;
    const auto body=world->CreateBody(settings); ShapeSettings2D shape; shape.offset={1,2}; shape.rotation=0.3f; shape.owner=40; shape.subShapeId=4;
    const auto source=world->AddCapsule(body,0.25f,1,shape); ASSERT_TRUE(source.IsValid()); ASSERT_TRUE(world->AddBox(body,{20,20}).IsValid());
    Vector2 position; float rotation; { auto read=world->Read(); ASSERT_TRUE(read->GetShapeWorldPose(source,position,rotation)); }
    BodyState2D nativeBody; ASSERT_TRUE(world->GetState(body,nativeBody));
    EXPECT_NEAR(position.x,-2+std::cos(nativeBody.rotation)-2*std::sin(nativeBody.rotation),2e-5f); EXPECT_NEAR(rotation,nativeBody.rotation+shape.rotation,2e-5f);
    BodySettings2D copy; copy.position=position; copy.rotation=rotation; ShapeSettings2D other; other.owner=90; other.subShapeId=9;
    const auto target=world->AddCapsule(world->CreateBody(copy),0.25f,1,other); ASSERT_TRUE(target.IsValid());
    QueryGeometry2D geometry; geometry.type=QueryGeometryType2D::Shape; geometry.shape=source;
    auto read=world->Read(); const auto hits=read->OverlapShape(geometry,position,rotation); ASSERT_EQ(hits.size(),1u); EXPECT_EQ(hits[0].shape,target); EXPECT_EQ(hits[0].owner,90u); EXPECT_EQ(hits[0].subShapeId,9u);
    ShapeQueryHit2D hit; ASSERT_TRUE(read->SweepShape(geometry,position,rotation,{1,0},4,hit)); EXPECT_EQ(hit.shape,target); EXPECT_TRUE(hit.initialOverlap); EXPECT_FALSE(hit.hasPointAndNormal);
}

TEST(PhysicsShapeQuery2DTests, RotatedBorrowedPolygonMatchesItsOwnNativeGeometryAtAQueriedPose)
{
    auto world=QueryWorld2D(); ASSERT_TRUE(world); BodySettings2D settings; settings.position={4,2}; settings.rotation=0.7f; const auto body=world->CreateBody(settings);
    ShapeSettings2D pose; pose.offset={2,-1}; pose.rotation=-0.3f; const std::vector<Vector2> triangle{{0,0},{2,0},{0,1}};
    const auto source=world->AddConvexPolygon(body,triangle,pose); ASSERT_TRUE(source.IsValid()); Vector2 origin; float rotation;
    { const auto read=world->Read(); ASSERT_TRUE(read->GetShapeWorldPose(source,origin,rotation)); }
    BodySettings2D target; target.position=origin; target.rotation=rotation; const auto copied=world->AddConvexPolygon(world->CreateBody(target),triangle); ASSERT_TRUE(copied.IsValid());
    QueryGeometry2D geometry; geometry.type=QueryGeometryType2D::Shape; geometry.shape=source;
    const auto result=world->Read()->OverlapShape(geometry,origin,rotation); ASSERT_EQ(result.size(),1u); EXPECT_EQ(result[0].shape,copied);
}

TEST(PhysicsShapeQuery2DTests, BufferedQueriesCountAllHitsRetainNearestAndHaveStableTies)
{
    auto world=QueryWorld2D(); ASSERT_TRUE(world);
    for(int i=0;i<180;++i) { ShapeSettings2D shape; shape.owner=uint64_t(i+1); shape.subShapeId=uint32_t(i+1); ASSERT_TRUE(BoxAt(world,{float(i)*3,0},{0.5f,0.5f},shape).IsValid()); }
    QueryGeometry2D geometry; geometry.type=QueryGeometryType2D::Box; geometry.halfExtents={0.1f,0.1f}; auto read=world->Read();
    ShapeQueryStatus status; const auto all=read->SweepShapeAll(geometry,{-2,0},0,{1,0},600,&status); ASSERT_EQ(all.size(),180u); EXPECT_EQ(status,ShapeQueryStatus::Success);
    std::array<ShapeQueryHit2D,3> output; const auto result=read->SweepShapeNonAlloc(geometry,{-2,0},0,{1,0},600,output);
    EXPECT_EQ(result.buffer.total,180u); EXPECT_EQ(result.buffer.count,3u); EXPECT_TRUE(result.buffer.truncated);
    for(size_t i=0;i<output.size();++i) { EXPECT_EQ(output[i].shape,all[i].shape); EXPECT_FLOAT_EQ(output[i].distance,all[i].distance); EXPECT_EQ(output[i].subShapeId,i+1); }
    const auto empty=read->SweepShapeNonAlloc(geometry,{-2,0},0,{1,0},600,{}); EXPECT_EQ(empty.buffer.count,0u); EXPECT_EQ(empty.buffer.total,180u); EXPECT_TRUE(empty.buffer.truncated);
    geometry.halfExtents={1000,1000}; const auto overlap=read->OverlapShapeNonAlloc(geometry,{250,0},0,output); EXPECT_EQ(overlap.buffer.total,180u); EXPECT_TRUE(overlap.buffer.truncated);
    const auto every=read->OverlapShape(geometry,{250,0},0); ASSERT_EQ(every.size(),180u); for(size_t i=0;i<output.size();++i) EXPECT_EQ(output[i].shape,every[i].shape);
}

TEST(PhysicsShapeQuery2DTests, InitialContactDataIsExplicitAndCanBeExcludedWithoutLosingLaterHits)
{
    auto world=QueryWorld2D(); ASSERT_TRUE(world); const auto initial=BoxAt(world,{0,0},{1,1}),later=BoxAt(world,{4,0}); ASSERT_TRUE(initial.IsValid()); ASSERT_TRUE(later.IsValid());
    QueryGeometry2D geometry; geometry.radius=0.25f; ShapeQueryHit2D hit; auto read=world->Read();
    ASSERT_TRUE(read->SweepShape(geometry,{0,0},0,{1,0},8,hit)); EXPECT_EQ(hit.shape,initial); EXPECT_TRUE(hit.initialOverlap); EXPECT_FALSE(hit.hasPointAndNormal); EXPECT_EQ(hit.position,Vector2{}); EXPECT_EQ(hit.normal,Vector2{}); EXPECT_FLOAT_EQ(hit.distance,0);
    const auto all=read->SweepShapeAll(geometry,{0,0},0,{1,0},8); ASSERT_EQ(all.size(),2u); EXPECT_TRUE(all[0].initialOverlap); EXPECT_FALSE(all[1].initialOverlap);
    geometry.includeInitialOverlaps=false; ASSERT_TRUE(read->SweepShape(geometry,{0,0},0,{1,0},8,hit)); EXPECT_EQ(hit.shape,later); EXPECT_TRUE(hit.hasPointAndNormal); EXPECT_GT(hit.distance,3.f);
}

TEST(PhysicsShapeQuery2DTests, InvalidInputsMissesAndDisabledCategoriesLeaveCallerResultsUntouched)
{
    auto world=QueryWorld2D(); ASSERT_TRUE(world); ASSERT_TRUE(BoxAt(world,{3,0}).IsValid()); const float nan=std::numeric_limits<float>::quiet_NaN();
    QueryGeometry2D geometry; ShapeQueryHit2D sentinel; sentinel.owner=991; std::array<ShapeQueryHit2D,1> output{sentinel}; ShapeQueryStatus status;
    auto read=world->Read();
    for(const auto radius:{-1.f,0.f,nan,std::numeric_limits<float>::infinity(),1e30f}) { geometry.radius=radius; EXPECT_FALSE(read->SweepShape(geometry,{0,0},0,{1,0},8,sentinel,&status)); EXPECT_EQ(status,ShapeQueryStatus::InvalidInput); EXPECT_EQ(sentinel.owner,991u); }
    geometry.radius=0.5f;
    for(float distance:{0.f,-1.f,nan,1e30f}) { const auto result=read->SweepShapeNonAlloc(geometry,{0,0},0,{1,0},distance,output); EXPECT_EQ(result.status,ShapeQueryStatus::InvalidInput); EXPECT_EQ(output[0].owner,991u); }
    EXPECT_EQ(read->SweepShapeNonAlloc(geometry,{0,0},nan,{1,0},8,output).status,ShapeQueryStatus::InvalidInput);
    EXPECT_EQ(read->SweepShapeNonAlloc(geometry,{0,0},0,{0,0},8,output).status,ShapeQueryStatus::InvalidInput);
    EXPECT_EQ(read->OverlapShapeNonAlloc(geometry,{nan,0},0,output).status,ShapeQueryStatus::InvalidInput);
    EXPECT_FALSE(read->SweepShape(geometry,{0,100},0,{1,0},8,sentinel,&status)); EXPECT_EQ(status,ShapeQueryStatus::Success); EXPECT_EQ(sentinel.owner,991u);
    read.reset(); QueryFilter2D filter; filter.includeStatic=false; filter.includeDynamic=false;
    const auto result=world->Read(filter)->SweepShapeNonAlloc(geometry,{0,0},0,{1,0},8,output); EXPECT_EQ(result.status,ShapeQueryStatus::Success); EXPECT_EQ(result.buffer.total,0u); EXPECT_EQ(output[0].owner,991u);
}

TEST(PhysicsShapeQuery2DTests, MalformedConvexContoursAndDegenerateCapsulesNeverReachBackendAssertions)
{
    auto world=QueryWorld2D(); ASSERT_TRUE(world); QueryGeometry2D geometry; geometry.type=QueryGeometryType2D::ConvexPolygon; ShapeQueryStatus status;
    for(const auto& vertices:std::vector<std::vector<Vector2>>{{},{{0,0},{1,0}},{{0,0},{1,0},{2,0}},{{0,0},{2,2},{0,2},{2,0}},{{0,0},{2,0},{1,0.1f},{2,2},{0,2}},{{0,0},{0.001f,0},{0,1}}})
    { geometry.vertices=vertices; EXPECT_TRUE(world->Read()->OverlapShape(geometry,{0,0},0,&status).empty()); EXPECT_EQ(status,ShapeQueryStatus::InvalidInput); }
    geometry.vertices=std::vector<Vector2>(9); EXPECT_TRUE(world->Read()->OverlapShape(geometry,{0,0},0,&status).empty()); EXPECT_EQ(status,ShapeQueryStatus::InvalidInput);
    geometry.type=QueryGeometryType2D::Capsule; geometry.halfHeight=1e-5f; EXPECT_TRUE(world->Read()->OverlapShape(geometry,{0,0},0,&status).empty()); EXPECT_EQ(status,ShapeQueryStatus::InvalidInput);
    geometry.type=QueryGeometryType2D::Box; geometry.halfExtents={0,1}; EXPECT_TRUE(world->Read()->OverlapShape(geometry,{0,0},0,&status).empty()); EXPECT_EQ(status,ShapeQueryStatus::InvalidInput);
    geometry.type=static_cast<QueryGeometryType2D>(255); EXPECT_TRUE(world->Read()->OverlapShape(geometry,{0,0},0,&status).empty()); EXPECT_EQ(status,ShapeQueryStatus::InvalidInput);
    geometry.type=QueryGeometryType2D::ConvexPolygon; geometry.vertices={{0,0},{0,2},{1,0}}; EXPECT_TRUE(world->Read()->OverlapShape(geometry,{0,0},0,&status).empty()); EXPECT_EQ(status,ShapeQueryStatus::Success);
}

TEST(PhysicsShapeQuery2DTests, StaleForeignAndNonVolumeTemplatesHaveExplicitStatuses)
{
    auto world=QueryWorld2D(),other=QueryWorld2D(); ASSERT_TRUE(world); ASSERT_TRUE(other); const auto body=world->CreateBody();
    const auto segment=world->AddSegment(body,{-1,0},{1,0}); QueryGeometry2D geometry; geometry.type=QueryGeometryType2D::Shape; geometry.shape=segment; ShapeQueryStatus status;
    EXPECT_TRUE(world->Read()->OverlapShape(geometry,{0,0},0,&status).empty()); EXPECT_EQ(status,ShapeQueryStatus::UnsupportedGeometry);
    const auto chain=world->AddChainSegment(body,std::vector<Vector2>{{2,0},{1,0},{0,0},{-1,0}}); ASSERT_TRUE(chain.IsValid()); geometry.shape=chain;
    EXPECT_TRUE(world->Read()->OverlapShape(geometry,{0,0},0,&status).empty()); EXPECT_EQ(status,ShapeQueryStatus::UnsupportedGeometry);
    geometry.shape=other->AddCircle(other->CreateBody(),0.5f); EXPECT_TRUE(world->Read()->OverlapShape(geometry,{0,0},0,&status).empty()); EXPECT_EQ(status,ShapeQueryStatus::InvalidShape);
    const auto stale=world->AddCircle(body,0.5f); ASSERT_TRUE(world->Remove(stale)); geometry.shape=stale;
    EXPECT_TRUE(world->Read()->OverlapShape(geometry,{0,0},0,&status).empty()); EXPECT_EQ(status,ShapeQueryStatus::InvalidShape);
    Vector2 position{900,901}; float angle=99; EXPECT_FALSE(world->Read()->GetShapeWorldPose(stale,position,angle)); EXPECT_EQ(position,Vector2(900,901)); EXPECT_FLOAT_EQ(angle,99);
}

TEST(PhysicsShapeQuery2DTests, LayerTriggerStaticDynamicAndExplicitBodyExclusionMatchLegacyFilters)
{
    auto world=QueryWorld2D(); ASSERT_TRUE(world); ShapeSettings2D shape; shape.layers=1; const auto normal=BoxAt(world,{3,0},{0.5f,0.5f},shape);
    shape.trigger=true; const auto trigger=BoxAt(world,{5,0},{0.5f,0.5f},shape); shape.trigger=false; shape.layers=2;
    BodySettings2D body; body.type=BodyType2D::Dynamic; body.gravityScale=0; body.position={7,0}; const auto dynamic=world->CreateBody(body); const auto moving=world->AddBox(dynamic,{0.5f,0.5f},shape);
    QueryGeometry2D geometry; geometry.radius=0.25f; QueryFilter2D filter; auto hits=world->Read()->SweepShapeAll(geometry,{0,0},0,{1,0},10); ASSERT_EQ(hits.size(),2u); EXPECT_EQ(hits[0].shape,normal); EXPECT_EQ(hits[1].shape,moving);
    filter.includeTriggers=true; hits=world->Read(filter)->SweepShapeAll(geometry,{0,0},0,{1,0},10); EXPECT_EQ(hits.size(),3u);
    filter.layers=1; filter.ignored.push_back(world->GetShapeBody(normal)); hits=world->Read(filter)->SweepShapeAll(geometry,{0,0},0,{1,0},10); ASSERT_EQ(hits.size(),1u); EXPECT_EQ(hits[0].shape,trigger);
    filter.layers=~0u; filter.ignored.clear(); filter.includeStatic=false; hits=world->Read(filter)->SweepShapeAll(geometry,{0,0},0,{1,0},10); ASSERT_EQ(hits.size(),1u); EXPECT_EQ(hits[0].shape,moving);
}

TEST(PhysicsShapeQuery2DTests, RetainedViewsKeepTemplateGeometryAfterWorldWrapperDestruction)
{
    auto world=QueryWorld2D(); ASSERT_TRUE(world); const auto source=BoxAt(world,{0,0}); const auto target=BoxAt(world,{4,0});
    QueryGeometry2D geometry; geometry.type=QueryGeometryType2D::Shape; geometry.shape=source; auto read=world->Read(); world.reset(); ShapeQueryHit2D hit;
    ASSERT_TRUE(read->SweepShape(geometry,{0,0},0,{1,0},8,hit)); EXPECT_EQ(hit.shape,target); EXPECT_NEAR(hit.distance,3,0.015f);
    EXPECT_EQ(read->OverlapShape(geometry,{4,0},0).size(),1u);
}

TEST(PhysicsShapeQuery2DTests, RepeatedQueriesDoNotCookCreateObjectsAdvanceTimeOrChangeWorldRevision)
{
    auto world=QueryWorld2D(); ASSERT_TRUE(world); const auto source=BoxAt(world,{0,0}); ASSERT_TRUE(BoxAt(world,{4,0}).IsValid()); const auto revision=world->GetRevision(); const auto before=world->GetStatistics();
    QueryGeometry2D geometry; geometry.type=QueryGeometryType2D::Shape; geometry.shape=source; std::array<ShapeQueryHit2D,2> output;
    { auto read=world->Read(); for(int i=0;i<100;++i) { EXPECT_EQ(read->SweepShapeNonAlloc(geometry,{0,0},0,{1,0},8,output).status,ShapeQueryStatus::Success); EXPECT_EQ(read->OverlapShapeNonAlloc(geometry,{4,0},0,output).buffer.total,1u); } }
    const auto after=world->GetStatistics(); EXPECT_EQ(world->GetRevision(),revision); EXPECT_EQ(after.stepIndex,before.stepIndex); EXPECT_EQ(after.bodyCount,before.bodyCount); EXPECT_EQ(after.shapeCount,before.shapeCount);
}

TEST(PhysicsShapeQuery2DTests, BorrowedPosesRoundTripAgainstIndependentLegacyOverlapForAllVolumeTypes)
{
    for(int type=0;type<3;++type)
    {
        auto world=QueryWorld2D(); ASSERT_TRUE(world); BodySettings2D settings; settings.position={2,3}; settings.rotation=0.4f;
        const auto body=world->CreateBody(settings); ShapeSettings2D shape; shape.offset={1,-1}; shape.rotation=0.3f; shape.layers=1;
        ShapeHandle2D source;
        if(type==0) source=world->AddBox(body,{1,0.3f},shape);
        else if(type==1) source=world->AddCapsule(body,0.25f,1,shape);
        else source=world->AddConvexPolygon(body,std::vector<Vector2>{{0,0},{2,0},{0,1}},shape);
        ASSERT_TRUE(source.IsValid()); BodyState2D state; ASSERT_TRUE(world->GetState(body,state));
        const auto rotate=[](Vector2 p,float angle){return Vector2{std::cos(angle)*p.x-std::sin(angle)*p.y,std::sin(angle)*p.x+std::cos(angle)*p.y};};
        const auto center=state.position+rotate(shape.offset,state.rotation);
        std::vector<Vector2> points;
        for(int y=-8;y<=8;++y) for(int x=-8;x<=8;++x) points.push_back(center+Vector2{float(x)*0.25f,float(y)*0.25f});
        if(type==1) for(int i=-8;i<=8;++i) for(float sign:{-1.f,1.f})
            points.push_back(center+rotate({sign*0.2548f,float(i)*0.1f},state.rotation+shape.rotation));
        std::vector<ShapeHandle2D> probes; ShapeSettings2D probe; probe.layers=2; probe.trigger=true;
        for(const auto p:points) { BodySettings2D at; at.position=p; probes.push_back(world->AddCircle(world->CreateBody(at),0.005f,probe)); ASSERT_TRUE(probes.back().IsValid()); }
        QueryFilter2D filter; filter.layers=1; auto legacy=world->Read(filter); std::set<ShapeHandle2D> expected;
        for(size_t i=0;i<points.size();++i) if(!legacy->OverlapCircle(points[i],0.005f).empty()) expected.insert(probes[i]);
        Vector2 position; float rotation; ASSERT_TRUE(legacy->GetShapeWorldPose(source,position,rotation)); legacy.reset();
        QueryGeometry2D geometry; geometry.type=QueryGeometryType2D::Shape; geometry.shape=source; filter.layers=2; filter.includeTriggers=true;
        std::set<ShapeHandle2D> actual; for(const auto& hit:world->Read(filter)->OverlapShape(geometry,position,rotation)) actual.insert(hit.shape);
        EXPECT_EQ(actual,expected)<<"native volume type "<<type;
    }
}
