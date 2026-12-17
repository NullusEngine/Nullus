#include <gtest/gtest.h>
#include <Physics/TilemapCollision2D.h>
#include <TaskGraph/TaskGraph.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <future>
#include <limits>
#include <set>

namespace
{
using namespace NLS::Physics;
using NLS::Maths::Vector2;
CompositePolygon2D Rectangle(float x,float y,float width,float height)
{ return {{{x,y},{x+width,y},{x+width,y+height},{x,y+height}}, {}}; }
double PolygonArea(const std::vector<Vector2>& points)
{
    double area=0; for(size_t i=0;i<points.size();++i) { auto a=points[i],b=points[(i+1)%points.size()]; area+=double(a.x)*b.y-double(a.y)*b.x; }
    return std::abs(area)*0.5;
}
double GeometryArea(const std::vector<PhysicsShapeDescription2D>& parts)
{ double area=0; for(const auto& part:parts) area+=PolygonArea(part.geometry.vertices); return area; }
std::shared_ptr<PhysicsWorld2D> TileWorld()
{ std::string error; auto world=PhysicsWorld2D::Create(error); EXPECT_TRUE(world)<<error; return world; }
std::unique_ptr<TilemapCollision2D> TileSource(const std::shared_ptr<PhysicsWorld2D>& world,uint32_t width=2,uint32_t height=2)
{
    TilemapCollisionSettings2D settings; settings.source=NLS::Guid::New(); settings.owner=888; settings.chunkWidth=width; settings.chunkHeight=height;
    std::string error; auto source=TilemapCollision2D::Create(world,settings,error); EXPECT_TRUE(source)<<error; return source;
}
TileCollisionChunk2D Row(int32_t x,int32_t y,uint64_t revision,uint32_t width=2)
{
    TileCollisionChunk2D chunk; chunk.x=x; chunk.y=y; chunk.revision=revision;
    for(uint32_t i=0;i<width;++i) { TileCollisionCell2D cell; cell.x=i; chunk.cells.push_back(cell); } return chunk;
}
TilemapPublishStatus2D Commit(TilemapCollision2D& source)
{
    std::string error; auto prepared=TilemapCollision2D::Build(source.Capture(),error); EXPECT_TRUE(prepared)<<error;
    const auto status=source.Publish(prepared,error); EXPECT_TRUE(status==TilemapPublishStatus2D::Applied || status==TilemapPublishStatus2D::Unchanged)<<error; return status;
}
}

TEST(PhysicsCompositeTests, UnionMergesOverlapAndAdjacencyWithoutDoubleMassOrInventingConcaveRegions)
{
    std::vector<CompositePolygon2D> input{Rectangle(0,0,4,1),Rectangle(0,0,1,4),Rectangle(4,0,1,1)};
    std::vector<PhysicsShapeDescription2D> shapes; std::string error; ShapeSettings2D settings; settings.owner=19;
    ASSERT_TRUE(BuildComposite2D(input,settings,shapes,error))<<error; EXPECT_NEAR(GeometryArea(shapes),8,1e-5); EXPECT_LE(shapes.size(),3u);
    auto world=TileWorld(); ASSERT_TRUE(world); BodySettings2D bodySettings; bodySettings.type=BodyType2D::Dynamic; bodySettings.gravityScale=0;
    const auto body=world->CreateBody(bodySettings); PhysicsCommandBuffer commands(world); const auto ticket=commands.ReplaceShapes2D(body,{},shapes); ASSERT_EQ(commands.Commit().applied,1u);
    BodyState2D state; ASSERT_TRUE(world->GetState(body,state)); EXPECT_NEAR(state.mass,8,1e-4); EXPECT_TRUE(world->Read()->OverlapCircle({3,3},0.1f).empty());
    QueryHit2D hit; ASSERT_TRUE(world->Read()->Raycast({4.5f,3},{0,-1},5,hit)); EXPECT_NEAR(hit.position.y,1,1e-4); EXPECT_EQ(hit.owner,19u); EXPECT_GT(hit.subShapeId,0u);
}

TEST(PhysicsCompositeTests, HolesAndSeparateIslandsPreserveRealCollisionAndExactMass)
{
    auto frame=Rectangle(0,0,10,10); frame.holes.push_back(Rectangle(2,2,6,6).outer);
    std::vector<CompositePolygon2D> input{frame,Rectangle(4,4,2,2)}; std::string error; std::vector<PhysicsShapeDescription2D> shapes;
    ASSERT_TRUE(BuildComposite2D(input,{},shapes,error))<<error; EXPECT_NEAR(GeometryArea(shapes),68,1e-4);
    auto world=TileWorld(); ASSERT_TRUE(world); BodySettings2D settings; settings.type=BodyType2D::Dynamic; settings.gravityScale=0; const auto body=world->CreateBody(settings);
    PhysicsCommandBuffer commands(world); commands.ReplaceShapes2D(body,{},shapes); ASSERT_EQ(commands.Commit().failed,0u);
    BodyState2D state; ASSERT_TRUE(world->GetState(body,state)); EXPECT_NEAR(state.mass,68,0.001);
    EXPECT_TRUE(world->Read()->OverlapCircle({3,3},0.2f).empty()); EXPECT_FALSE(world->Read()->OverlapCircle({5,5},0.2f).empty());
    QueryHit2D hit; ASSERT_TRUE(world->Read()->Raycast({3,3},{-1,0},5,hit)); EXPECT_NEAR(hit.position.x,2,1e-4);
    ASSERT_TRUE(world->Read()->CircleCast({3,3},0.2f,{-1,0},5,hit)); EXPECT_NEAR(hit.position.x,2,0.02f);
}

TEST(PhysicsCompositeTests, ReorderedRingsAndWindingHaveDeterministicGeometryAndPartIds)
{
    auto frame=Rectangle(0,0,8,8); frame.holes={Rectangle(1,1,2,2).outer,Rectangle(5,5,2,2).outer};
    std::vector<CompositePolygon2D> input{frame,Rectangle(10,0,1,1)}; std::vector<PhysicsShapeDescription2D> first,second; std::string error;
    ASSERT_TRUE(BuildComposite2D(input,{},first,error))<<error;
    std::reverse(input.begin(),input.end()); for(auto& polygon:input)
    {
        std::reverse(polygon.outer.begin(),polygon.outer.end()); std::rotate(polygon.outer.begin(),polygon.outer.begin()+1,polygon.outer.end());
        std::reverse(polygon.holes.begin(),polygon.holes.end()); for(auto& hole:polygon.holes) std::reverse(hole.begin(),hole.end());
    }
    ASSERT_TRUE(BuildComposite2D(input,{},second,error))<<error; ASSERT_EQ(first.size(),second.size());
    for(size_t i=0;i<first.size();++i) { EXPECT_EQ(first[i].geometry.vertices,second[i].geometry.vertices); EXPECT_EQ(first[i].settings.subShapeId,second[i].settings.subShapeId); }
}

TEST(PhysicsCompositeTests, InvalidHolesSelfIntersectionsCapacityAndSliversRetainPreviousOutput)
{
    std::vector<PhysicsShapeDescription2D> output(1); output[0].settings.owner=909; std::string error;
    auto holeOutside=Rectangle(0,0,5,5); holeOutside.holes.push_back(Rectangle(4,4,2,2).outer);
    auto holeTouching=Rectangle(0,0,5,5); holeTouching.holes.push_back(Rectangle(0,1,2,2).outer);
    auto nested=Rectangle(0,0,5,5); nested.holes={Rectangle(1,1,3,3).outer,Rectangle(2,2,1,1).outer};
    auto overlapping=Rectangle(0,0,5,5); overlapping.holes={Rectangle(1,1,2,2).outer,Rectangle(2,2,2,2).outer};
    for(const auto& invalid:std::vector<CompositePolygon2D>{holeOutside,holeTouching,nested,overlapping,{{{0,0},{2,2},{0,2},{2,0}},{}},Rectangle(0,0,0.001f,1)})
    { EXPECT_FALSE(BuildComposite2D(std::span(&invalid,1),{},output,error)); ASSERT_EQ(output.size(),1u); EXPECT_EQ(output[0].settings.owner,909u); EXPECT_FALSE(error.empty()); }
    const std::vector<CompositePolygon2D> disconnected{Rectangle(0,0,1,1),Rectangle(2,0,1,1)};
    EXPECT_FALSE(BuildComposite2D(disconnected,{},output,error,1)); EXPECT_EQ(output[0].settings.owner,909u);
    EXPECT_FALSE(BuildComposite2D(disconnected,{},output,error,0)); EXPECT_FALSE(BuildComposite2D(disconnected,{},output,error,MaxCompositeOutputShapes2D+1));
    std::vector<CompositePolygon2D> tooMany(MaxCompositeInputVertices2D/4+1,Rectangle(0,0,1,1)); EXPECT_FALSE(BuildComposite2D(tooMany,{},output,error));
}

TEST(PhysicsCompositeTests, UnionProducesOneRectangleAcrossManyTilesAndPreservesAQuantizedThinNotch)
{
    std::vector<CompositePolygon2D> tiles; for(int y=0;y<8;++y) for(int x=0;x<16;++x) tiles.push_back(Rectangle(float(x),float(y),1,1));
    std::vector<PhysicsShapeDescription2D> output; std::string error; ASSERT_TRUE(BuildComposite2D(tiles,{},output,error))<<error;
    ASSERT_EQ(output.size(),1u); EXPECT_NEAR(GeometryArea(output),128,1e-4);
    auto a=Rectangle(0,0,1,3),b=Rectangle(1.025f,0,1,3); ASSERT_TRUE(BuildComposite2D(std::vector<CompositePolygon2D>{a,b},{},output,error))<<error; EXPECT_EQ(output.size(),2u);
    EXPECT_NEAR(GeometryArea(output),6,0.001); ASSERT_TRUE(BuildComposite2D({}, {},output,error)); EXPECT_TRUE(output.empty());
}

TEST(PhysicsTilemapTests, AdjacentChunksMergeAcrossTheBoundaryAndDeletionRebuildsTheSeam)
{
    auto world=TileWorld(); auto source=TileSource(world); ASSERT_TRUE(source); std::string error;
    ASSERT_EQ(source->QueueChunk(Row(0,0,1),error),TilemapUpdateStatus2D::Queued); ASSERT_EQ(source->QueueChunk(Row(1,0,1),error),TilemapUpdateStatus2D::Queued);
    ASSERT_EQ(Commit(*source),TilemapPublishStatus2D::Applied); const auto body=source->GetBodyHandle(); const auto old=source->GetShapeHandles(); ASSERT_EQ(old.size(),1u);
    QueryHit2D hit; ASSERT_TRUE(world->Read()->Raycast({3.5f,3},{0,-1},5,hit)); EXPECT_NEAR(hit.position.y,1,1e-4); EXPECT_EQ(hit.owner,888u);
    EXPECT_EQ(Commit(*source),TilemapPublishStatus2D::Unchanged); EXPECT_EQ(source->GetShapeHandles(),old);
    const auto before=source->Capture(); ASSERT_EQ(source->QueueRemoval(1,0,2,error),TilemapUpdateStatus2D::Queued);
    const auto obsolete=TilemapCollision2D::Build(before,error); ASSERT_TRUE(obsolete); EXPECT_EQ(source->Publish(obsolete,error),TilemapPublishStatus2D::Stale);
    ASSERT_EQ(Commit(*source),TilemapPublishStatus2D::Applied); EXPECT_EQ(source->GetBodyHandle(),body); EXPECT_FALSE(world->IsValid(old.front()));
    EXPECT_FALSE(world->Read()->Raycast({3.5f,3},{0,-1},5,hit)); ASSERT_TRUE(world->Read()->Raycast({1.5f,3},{0,-1},5,hit)); EXPECT_EQ(source->GetShapeHandles().size(),1u);
    EXPECT_EQ(source->QueueChunk(Row(1,0,1),error),TilemapUpdateStatus2D::Stale); EXPECT_EQ(source->QueueChunk(Row(1,0,2),error),TilemapUpdateStatus2D::Stale);
    EXPECT_EQ(source->QueueChunk(Row(1,0,3),error),TilemapUpdateStatus2D::Queued); Commit(*source); EXPECT_TRUE(world->Read()->Raycast({3.5f,3},{0,-1},5,hit));
}

TEST(PhysicsTilemapTests, CellRingPreservesEmptyTilesAndSupportsARealFallingBody)
{
    auto world=TileWorld(); auto source=TileSource(world,3,3); ASSERT_TRUE(source); TileCollisionChunk2D chunk; chunk.revision=1;
    for(uint32_t y=0;y<3;++y) for(uint32_t x=0;x<3;++x) if(x!=1 || y!=1) { TileCollisionCell2D cell; cell.x=x; cell.y=y; chunk.cells.push_back(cell); }
    std::string error; ASSERT_EQ(source->QueueChunk(chunk,error),TilemapUpdateStatus2D::Queued); Commit(*source);
    EXPECT_TRUE(world->Read()->OverlapCircle({1.5f,1.5f},0.1f).empty()); EXPECT_FALSE(world->Read()->OverlapCircle({0.5f,1.5f},0.1f).empty());
    BodySettings2D settings; settings.type=BodyType2D::Dynamic; settings.position={1.5f,1.5f}; const auto body=world->CreateBody(settings); ASSERT_TRUE(world->AddCircle(body,0.1f).IsValid());
    for(int i=0;i<120;++i) world->Step(1.f/60); BodyState2D state; ASSERT_TRUE(world->GetState(body,state)); EXPECT_NEAR(state.position.y,1.1f,0.025f);
}

TEST(PhysicsTilemapTests, MaterialIdentityFilteringAndTriggersRemainSeparateMergeGroups)
{
    auto world=TileWorld(); auto source=TileSource(world,4,1); ASSERT_TRUE(source); TileCollisionChunk2D chunk; chunk.revision=1;
    for(uint32_t x=0;x<4;++x) { TileCollisionCell2D cell; cell.x=x; chunk.cells.push_back(cell); }
    chunk.cells[0].properties.material=NLS::Guid::New(); chunk.cells[1].properties.material=NLS::Guid::New();
    chunk.cells[2].properties.layers=4; chunk.cells[3].properties.trigger=true;
    std::string error; ASSERT_EQ(source->QueueChunk(chunk,error),TilemapUpdateStatus2D::Queued); Commit(*source); EXPECT_EQ(source->GetShapeHandles().size(),4u);
    QueryHit2D hit; EXPECT_FALSE(world->Read()->Raycast({3.5f,3},{0,-1},5,hit)); QueryFilter2D filter; filter.includeTriggers=true;
    ASSERT_TRUE(world->Read(filter)->Raycast({3.5f,3},{0,-1},5,hit)); filter.layers=4;
    ASSERT_TRUE(world->Read(filter)->Raycast({2.5f,3},{0,-1},5,hit)); EXPECT_FALSE(world->Read(filter)->Raycast({0.5f,3},{0,-1},5,hit));
    filter.layers=1; EXPECT_EQ(world->Read(filter)->OverlapCircle({2,0.5f},10).size(),3u);
}

TEST(PhysicsTilemapTests, ResolvedCellMaterialChangesActualReboundWithoutRecookingOtherSources)
{
    auto world=TileWorld(); auto source=TileSource(world,8,1); ASSERT_TRUE(source); auto chunk=Row(0,0,1,8);
    for(auto& cell:chunk.cells) { cell.properties.material=NLS::Guid::NewDeterministic("bounce"); cell.properties.restitution=0.9f; cell.properties.friction=0; cell.properties.materialRevision=2; }
    std::string error; ASSERT_EQ(source->QueueChunk(chunk,error),TilemapUpdateStatus2D::Queued); Commit(*source);
    BodySettings2D settings; settings.type=BodyType2D::Dynamic; settings.position={3.5f,4}; const auto body=world->CreateBody(settings); ShapeSettings2D shape; shape.restitution=0;
    ASSERT_TRUE(world->AddCircle(body,0.25f,shape).IsValid()); float rebound=0;
    for(int i=0;i<160;++i) { world->Step(1.f/120); BodyState2D state; ASSERT_TRUE(world->GetState(body,state)); rebound=(std::max)(rebound,state.velocity.y); }
    EXPECT_GT(rebound,4.f); EXPECT_EQ(source->GetShapeHandles().size(),1u);
}

TEST(PhysicsTilemapTests, CustomContoursAffineCellTransformsAndNegativeChunkCoordinatesUseMeters)
{
    auto world=TileWorld(); TilemapCollisionSettings2D settings; settings.source=NLS::Guid::New(); settings.owner=19; settings.chunkWidth=2; settings.chunkHeight=2;
    settings.cellSize={2,3}; settings.transform.position={10,0}; settings.transform.axisX={-1,0};
    std::string error; auto source=TilemapCollision2D::Create(world,settings,error); ASSERT_TRUE(source)<<error;
    TileCollisionChunk2D chunk; chunk.x=-1; chunk.revision=1; TileCollisionCell2D cell; cell.x=1;
    cell.polygons.push_back({{{0,0},{1,0},{0,2}}, {}}); cell.transform.position={0.25f,0.5f}; cell.transform.axisX={0,1}; cell.transform.axisY={-1,0}; chunk.cells.push_back(cell);
    ASSERT_EQ(source->QueueChunk(chunk,error),TilemapUpdateStatus2D::Queued); Commit(*source); QueryHit2D hit;
    ASSERT_TRUE(world->Read()->Raycast({12,5},{0,-1},8,hit)); EXPECT_NEAR(hit.position.y,1.375f,0.002f); EXPECT_EQ(hit.owner,19u);
    EXPECT_TRUE(world->Read()->OverlapCircle({12,0},0.01f).empty());
}

TEST(PhysicsTilemapTests, OwnedInputCopiesAndTaskGraphJobsRejectObsoletePublication)
{
    auto world=TileWorld(); auto source=TileSource(world); ASSERT_TRUE(source); auto chunk=Row(0,0,1); std::string error;
    ASSERT_EQ(source->QueueChunk(chunk,error),TilemapUpdateStatus2D::Queued); const auto captured=source->Capture(); chunk.cells.clear(); chunk.revision=99;
    NLS::Base::TaskGraphConfig config; config.workerCount=1; config.retainedTerminalTaskCount=0; NLS::Base::TaskGraph tasks(config); ASSERT_TRUE(tasks.Start());
    std::shared_ptr<const PreparedTilemapCollision2D> built; std::string buildError; NLS::Base::TaskDesc job;
    job.function=[&]{built=TilemapCollision2D::Build(captured,buildError);}; job.cancellable=false;
    auto work=tasks.SubmitTracked(std::move(job)); ASSERT_TRUE(work.handle.IsValid()); EXPECT_EQ(work.completion.Wait(),NLS::Base::TaskStatus::Succeeded); ASSERT_TRUE(built)<<buildError;
    ASSERT_EQ(source->QueueChunk(Row(0,0,2,1),error),TilemapUpdateStatus2D::Queued); EXPECT_EQ(source->Publish(built,error),TilemapPublishStatus2D::Stale); EXPECT_EQ(world->GetStatistics().shapeCount,0u);
    Commit(*source); QueryHit2D hit; EXPECT_FALSE(world->Read()->Raycast({1.5f,2},{0,-1},5,hit)); EXPECT_TRUE(world->Read()->Raycast({0.5f,2},{0,-1},5,hit)); tasks.Shutdown();
}

TEST(PhysicsTilemapTests, InvalidInputOneWayAndFailedBuildKeepTheWholePreviouslyPublishedWorld)
{
    auto world=TileWorld(); auto source=TileSource(world); ASSERT_TRUE(source); std::string error; ASSERT_EQ(source->QueueChunk(Row(0,0,1),error),TilemapUpdateStatus2D::Queued); Commit(*source);
    const auto body=source->GetBodyHandle(); const auto previous=source->GetShapeHandles(); const auto generation=source->GetGeneration();
    auto bad=Row(0,0,2); bad.cells.push_back(bad.cells.front()); EXPECT_EQ(source->QueueChunk(bad,error),TilemapUpdateStatus2D::Invalid); EXPECT_EQ(source->GetGeneration(),generation);
    bad=Row(0,0,2); bad.cells[0].properties.friction=std::numeric_limits<float>::quiet_NaN(); EXPECT_EQ(source->QueueChunk(bad,error),TilemapUpdateStatus2D::Invalid);
    bad=Row(0,0,2); bad.cells[0].x=2; EXPECT_EQ(source->QueueChunk(bad,error),TilemapUpdateStatus2D::Invalid);
    bad=Row(0,0,2); bad.cells[0].polygons={{{{0,0},{1,1},{0,1},{1,0}}, {}}}; ASSERT_EQ(source->QueueChunk(bad,error),TilemapUpdateStatus2D::Queued);
    EXPECT_FALSE(TilemapCollision2D::Build(source->Capture(),error)); EXPECT_EQ(source->GetBodyHandle(),body); EXPECT_EQ(source->GetShapeHandles(),previous);
    bad=Row(0,0,3); bad.cells[0].properties.oneWay=true; bad.cells[0].properties.trigger=true;
    EXPECT_EQ(source->QueueChunk(bad,error),TilemapUpdateStatus2D::Invalid); EXPECT_EQ(source->GetShapeHandles(),previous);
    auto outOfRange=Row(std::numeric_limits<int32_t>::max(),0,1); ASSERT_EQ(source->QueueChunk(outOfRange,error),TilemapUpdateStatus2D::Queued); EXPECT_FALSE(TilemapCollision2D::Build(source->Capture(),error));
    QueryHit2D hit; EXPECT_TRUE(world->Read()->Raycast({1,3},{0,-1},5,hit)); EXPECT_EQ(world->GetStatistics().shapeCount,1u);
}

TEST(PhysicsTilemapTests, OneWayChunksMergeAcrossSeamsAndSupportContinuousPassageLandingAndActiveDrop)
{
    auto world=TileWorld(); auto source=TileSource(world); ASSERT_TRUE(source); std::string error;
    for(int x=0;x<2;++x) { auto chunk=Row(x,0,1); for(auto& cell:chunk.cells) cell.properties.oneWay=true; ASSERT_EQ(source->QueueChunk(chunk,error),TilemapUpdateStatus2D::Queued); }
    ASSERT_EQ(Commit(*source),TilemapPublishStatus2D::Applied); ASSERT_EQ(source->GetShapeHandles().size(),1u);
    OneWaySurface2D surface; ASSERT_TRUE(world->GetOneWaySurface(source->GetShapeHandles()[0],surface)); EXPECT_TRUE(surface.enabled); EXPECT_EQ(surface.normal,NLS::Maths::Vector2(0,1));
    BodySettings2D settings; settings.type=BodyType2D::Dynamic; settings.position={2,-1}; settings.velocity={0,300}; settings.gravityScale=0; settings.bullet=true;
    const auto body=world->CreateBody(settings); ASSERT_TRUE(world->AddCircle(body,0.2f).IsValid()); world->Step(1.f/60); BodyState2D state; ASSERT_TRUE(world->GetState(body,state)); EXPECT_GT(state.position.y,2);
    ASSERT_TRUE(world->SetVelocity(body,{0,-4})); settings.gravityScale=1; ASSERT_TRUE(world->UpdateDynamics(body,settings)); for(int i=0;i<120;++i) world->Step(1.f/60);
    ASSERT_TRUE(world->GetState(body,state)); EXPECT_NEAR(state.position.y,1.2f,0.03f); ASSERT_TRUE(world->SetOneWayIgnored(body,true)); for(int i=0;i<60;++i) world->Step(1.f/60); ASSERT_TRUE(world->GetState(body,state)); EXPECT_LT(state.position.y,-1);
    EXPECT_GT(world->GetOneWayDiagnostics().rejectedContinuous,0u); source.reset(); EXPECT_EQ(world->GetOneWayDiagnostics().surfaceCount,0u); EXPECT_EQ(world->GetOneWayDiagnostics().recyclingDisabledBodies,0u);
}
TEST(PhysicsTilemapTests, OneWayOrientationIncludesCellRotationAndReflection)
{
    auto world=TileWorld(); auto source=TileSource(world,2,1); ASSERT_TRUE(source); auto chunk=Row(0,0,1); chunk.cells[0].properties.oneWay=true; chunk.cells[1].properties.oneWay=true;
    chunk.cells[0].transform.axisX={0,1}; chunk.cells[0].transform.axisY={-1,0}; chunk.cells[1].transform.axisX={1,0}; chunk.cells[1].transform.axisY={0,-1};
    std::string error; ASSERT_EQ(source->QueueChunk(chunk,error),TilemapUpdateStatus2D::Queued); ASSERT_EQ(Commit(*source),TilemapPublishStatus2D::Applied); ASSERT_EQ(source->GetShapeHandles().size(),2u);
    bool left=false,down=false; for(auto shape:source->GetShapeHandles()) { OneWaySurface2D surface; ASSERT_TRUE(world->GetOneWaySurface(shape,surface)); left|=surface.normal==NLS::Maths::Vector2(-1,0); down|=surface.normal==NLS::Maths::Vector2(0,-1); } EXPECT_TRUE(left); EXPECT_TRUE(down);
}
TEST(PhysicsTilemapTests, RotatedSourceOneWayFacesAllowPassageFromOnlyTheUnsupportedSide)
{
    auto world=TileWorld(); TilemapCollisionSettings2D settings; settings.source=NLS::Guid::New(); settings.chunkWidth=1; settings.chunkHeight=1; settings.transform.axisX={0,1}; settings.transform.axisY={-1,0}; std::string error;
    auto source=TilemapCollision2D::Create(world,settings,error); ASSERT_TRUE(source)<<error; auto chunk=Row(0,0,1,1); chunk.cells[0].properties.oneWay=true;
    ASSERT_EQ(source->QueueChunk(chunk,error),TilemapUpdateStatus2D::Queued); ASSERT_EQ(Commit(*source),TilemapPublishStatus2D::Applied);
    BodySettings2D visitor; visitor.type=BodyType2D::Dynamic; visitor.position={1,0.5f}; visitor.velocity={-5,0}; visitor.gravityScale=0; visitor.bullet=true; const auto body=world->CreateBody(visitor); ASSERT_TRUE(world->AddCircle(body,0.2f).IsValid());
    for(int i=0;i<40;++i) world->Step(1.f/60); BodyState2D state; ASSERT_TRUE(world->GetState(body,state)); EXPECT_LT(state.position.x,-2);
    ASSERT_TRUE(world->SetVelocity(body,{5,0})); for(int i=0;i<90;++i) world->Step(1.f/60); ASSERT_TRUE(world->GetState(body,state)); EXPECT_NEAR(state.position.x,-1.2f,0.03f); EXPECT_NEAR(state.position.y,0.5f,0.01f);
}

TEST(PhysicsTilemapTests, ReadViewsSeeCompleteOldOrNewSourceAndQueriesReportActualCapacity)
{
    auto world=TileWorld(); auto source=TileSource(world,3,1); ASSERT_TRUE(source); std::string error; ASSERT_EQ(source->QueueChunk(Row(0,0,1,3),error),TilemapUpdateStatus2D::Queued); Commit(*source);
    const auto body=source->GetBodyHandle(); auto next=Row(0,0,2,3); next.cells.erase(next.cells.begin()+1); ASSERT_EQ(source->QueueChunk(next,error),TilemapUpdateStatus2D::Queued);
    auto prepared=TilemapCollision2D::Build(source->Capture(),error); ASSERT_TRUE(prepared)<<error; auto held=world->Read(); std::promise<void> started;
    auto consumer=std::async(std::launch::async,[&]{started.set_value(); std::string e; return source->Publish(prepared,e);}); started.get_future().wait();
    EXPECT_EQ(consumer.wait_for(std::chrono::milliseconds(25)),std::future_status::timeout); EXPECT_EQ(held->OverlapCircle({1,0},10).size(),1u); held.reset(); ASSERT_EQ(consumer.get(),TilemapPublishStatus2D::Applied);
    EXPECT_EQ(source->GetBodyHandle(),body); std::array<QueryHit2D,1> buffer; const auto result=world->Read()->OverlapCircleNonAlloc({1,0},10,buffer); EXPECT_EQ(result.total,2u); EXPECT_TRUE(result.truncated); EXPECT_GT(buffer[0].subShapeId,0u);
}

TEST(PhysicsTilemapTests, MoreThanOneNativeBatchPublishesAllGroupsAndDestructorReleasesEveryShape)
{
    auto world=TileWorld(); auto source=TileSource(world,64,8); ASSERT_TRUE(source); TileCollisionChunk2D chunk; chunk.revision=1;
    for(uint32_t y=0;y<8;++y) for(uint32_t x=0;x<64;++x) if((x+y)%2==0) { TileCollisionCell2D cell; cell.x=x; cell.y=y; cell.transform.axisX={0.5f,0}; cell.transform.axisY={0,0.5f}; chunk.cells.push_back(cell); }
    // 256 cells plus a separate second chunk exercise publication across batches.
    std::string error; ASSERT_EQ(source->QueueChunk(chunk,error),TilemapUpdateStatus2D::Queued); ASSERT_EQ(source->QueueChunk(Row(2,0,1,2),error),TilemapUpdateStatus2D::Queued);
    Commit(*source); const auto handles=source->GetShapeHandles(); EXPECT_GT(handles.size(),256u); EXPECT_EQ(world->GetStatistics().shapeCount,handles.size());
    source.reset(); EXPECT_EQ(world->GetStatistics().bodyCount,0u); EXPECT_EQ(world->GetStatistics().shapeCount,0u); for(auto shape:handles) EXPECT_FALSE(world->IsValid(shape));
}

TEST(PhysicsTilemapTests, SourceInstanceIsolationExternalMemberRecoveryAndReleaseInvalidatePreparedResults)
{
    auto world=TileWorld(); auto source=TileSource(world); auto other=TileSource(world); ASSERT_TRUE(source); ASSERT_TRUE(other); std::string error;
    ASSERT_EQ(source->QueueChunk(Row(0,0,1),error),TilemapUpdateStatus2D::Queued); auto input=source->Capture(); auto prepared=TilemapCollision2D::Build(input,error); ASSERT_TRUE(prepared);
    EXPECT_EQ(other->Publish(prepared,error),TilemapPublishStatus2D::Invalid); ASSERT_EQ(source->Publish(prepared,error),TilemapPublishStatus2D::Applied); const auto old=source->GetShapeHandles();
    ASSERT_TRUE(world->Remove(old.front())); ASSERT_EQ(source->Publish(prepared,error),TilemapPublishStatus2D::Applied); EXPECT_EQ(source->GetShapeHandles().size(),1u); EXPECT_FALSE(world->IsValid(old.front()));
    source->Release(); EXPECT_EQ(world->GetStatistics().bodyCount,0u); EXPECT_EQ(source->Publish(prepared,error),TilemapPublishStatus2D::Stale); Commit(*source); EXPECT_EQ(world->GetStatistics().bodyCount,1u);
    ASSERT_EQ(source->QueueRemoval(0,0,2,error),TilemapUpdateStatus2D::Queued); Commit(*source); EXPECT_EQ(world->GetStatistics().bodyCount,0u); EXPECT_TRUE(source->GetShapeHandles().empty());
    source.reset(); other.reset(); EXPECT_EQ(world->GetStatistics().shapeCount,0u);
}

TEST(PhysicsTilemapTests, ExpiredWorldAndRevisionTombstonesNeverResurrectOldGeometry)
{
    auto world=TileWorld(); auto source=TileSource(world); ASSERT_TRUE(source); std::string error;
    EXPECT_EQ(source->QueueRemoval(5,5,10,error),TilemapUpdateStatus2D::Queued); EXPECT_EQ(source->QueueChunk(Row(5,5,9),error),TilemapUpdateStatus2D::Stale);
    EXPECT_EQ(source->QueueRemoval(5,5,0,error),TilemapUpdateStatus2D::Invalid); auto chunk=Row(0,0,1); ASSERT_EQ(source->QueueChunk(chunk,error),TilemapUpdateStatus2D::Queued);
    auto prepared=TilemapCollision2D::Build(source->Capture(),error); ASSERT_TRUE(prepared); world.reset(); EXPECT_EQ(source->Publish(prepared,error),TilemapPublishStatus2D::WorldExpired); source.reset();
}

TEST(PhysicsTilemapTests, SettingsAndSnapshotLimitsRejectUnsafeInputs)
{
    auto world=TileWorld(); std::string error; TilemapCollisionSettings2D settings;
    EXPECT_FALSE(TilemapCollision2D::Create(world,settings,error)); settings.source=NLS::Guid::New(); settings.cellSize={0,1}; EXPECT_FALSE(TilemapCollision2D::Create(world,settings,error));
    settings.cellSize={1,1}; settings.transform.axisX={0,0}; EXPECT_FALSE(TilemapCollision2D::Create(world,settings,error));
    auto source=TileSource(world,1,1); ASSERT_TRUE(source);
    for(int i=0;i<64;++i) EXPECT_EQ(source->QueueChunk(Row(i,0,1,1),error),TilemapUpdateStatus2D::Queued);
    EXPECT_EQ(source->QueueChunk(Row(64,0,1,1),error),TilemapUpdateStatus2D::Invalid); EXPECT_EQ(source->QueueRemoval(0,0,2,error),TilemapUpdateStatus2D::Queued);
    EXPECT_EQ(source->QueueChunk(Row(64,0,1,1),error),TilemapUpdateStatus2D::Queued);
    EXPECT_FALSE(TilemapCollision2D::Build({},error)); EXPECT_EQ(source->Publish({},error),TilemapPublishStatus2D::Invalid);
}
