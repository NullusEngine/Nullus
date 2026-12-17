// Included after the private 2D world records. Callbacks read immutable step data.
namespace
{
float ShapeProjection2D(b2ShapeId shape,b2Vec2 axis,bool maximum)
{
    const auto dot=[&](b2Vec2 p){return b2Dot(p,axis);};
    const auto choose=[&](float a,float b){return maximum?(std::max)(a,b):(std::min)(a,b);};
    const float sign=maximum?1.f:-1.f;
    switch(b2Shape_GetType(shape))
    {
    case b2_circleShape: { const auto s=b2Shape_GetCircle(shape); return dot(s.center)+sign*s.radius; }
    case b2_capsuleShape: { const auto s=b2Shape_GetCapsule(shape); return choose(dot(s.center1),dot(s.center2))+sign*s.radius; }
    case b2_polygonShape:
    {
        const auto s=b2Shape_GetPolygon(shape); float result=dot(s.vertices[0]);
        for(int i=1;i<s.count;++i) result=choose(result,dot(s.vertices[i]));
        return result+sign*s.radius;
    }
    case b2_segmentShape: { const auto s=b2Shape_GetSegment(shape); return choose(dot(s.point1),dot(s.point2)); }
    case b2_chainSegmentShape: { const auto s=b2Shape_GetChainSegment(shape).segment; return choose(dot(s.point1),dot(s.point2)); }
    default: return 0;
    }
}
}
void PhysicsWorld2D::State::CaptureOneWayStarts()
{
    if(oneWays.empty()) return;
    oneWayStarts.resize(bodies.size());
    for(size_t i=0;i<bodies.size();++i) if(const auto* body=bodies[i].get())
    {
        auto& start=oneWayStarts[i]; start.transform={b2ToVec2(b2Body_GetPosition(body->native)),b2Body_GetRotation(body->native)};
        start.center=b2ToVec2(b2Body_GetWorldCenter(body->native)); start.generation=body->handle.generation;
        start.dropping=oneWayIgnored.contains(body->handle);
        if(const auto* character=Find(body->character)) start.dropping=start.dropping || character->dropRemaining>0;
    }
}
bool PhysicsWorld2D::State::OneWayAllows(const ShapeRecord2D& surface,const ShapeRecord2D& visitor,b2Vec2 normal) const
{
    const auto found=oneWays.find(surface.handle); if(found==oneWays.end()) return true;
    if(surface.body.index>=oneWayStarts.size() || visitor.body.index>=oneWayStarts.size()) return false;
    const auto& a=oneWayStarts[surface.body.index]; const auto& b=oneWayStarts[visitor.body.index];
    if(a.generation!=surface.body.generation || b.generation!=visitor.body.generation || b.dropping) return false;
    const auto& settings=found->second;
    const auto expected=b2RotateVector(a.transform.q,b2RotateVector(b2MakeRot(surface.settings.rotation),b2Normalize(Native(settings.normal))));
    if(b2Dot(expected,normal)<settings.minimumNormalDot) return false;
    const float plane=b2Dot(a.transform.p,normal)+ShapeProjection2D(surface.native,b2InvRotateVector(a.transform.q,normal),true);
    const float bottom=b2Dot(b.transform.p,normal)+ShapeProjection2D(visitor.native,b2InvRotateVector(b.transform.q,normal),false);
    return bottom>=plane-settings.margin;
}
void PhysicsWorld2D::State::PreSolve(b2ShapeId a,b2ShapeId b,b2Manifold* manifold,void* context)
{
    auto& state=*static_cast<State*>(context); if(state.oneWays.empty()) return;
    state.preSolveCalls.fetch_add(1,std::memory_order_relaxed);
    const auto* first=state.NativeShape(a); const auto* second=state.NativeShape(b);
    if(!first || !second) return;
    if(!state.OneWayAllows(*first,*second,manifold->normal) || !state.OneWayAllows(*second,*first,b2MulSV(-1,manifold->normal)))
    { manifold->pointCount=0; state.rejectedContacts.fetch_add(1,std::memory_order_relaxed); }
}
bool PhysicsWorld2D::State::PreContinuous(b2ShapeId a,b2ShapeId b,b2Pos,b2Vec2 normal,void* context)
{
    auto& state=*static_cast<State*>(context); if(state.oneWays.empty()) return true;
    state.preContinuousCalls.fetch_add(1,std::memory_order_relaxed);
    const auto* first=state.NativeShape(a); const auto* second=state.NativeShape(b);
    const bool allowed=first && second && state.OneWayAllows(*first,*second,normal) && state.OneWayAllows(*second,*first,b2MulSV(-1,normal));
    if(!allowed) state.rejectedContinuous.fetch_add(1,std::memory_order_relaxed);
    return allowed;
}
void PhysicsWorld2D::State::RefreshOneWayFlags()
{
    const bool enabled=!oneWays.empty();
    for(const auto& body:bodies) if(body)
    {
        b2Body_EnableContactRecycling(body->native,enabled?false:body->originalContactRecycling);
        Refilter(*body);
    }
    for(const auto& shape:shapes) if(shape) b2Shape_EnablePreSolveEvents(shape->native,enabled);
}
bool PhysicsWorld2D::SetOneWaySurface(ShapeHandle2D handle,const OneWaySurface2D& settings,std::string& error)
{
    if(!ValidateOneWaySurface(settings,error)) return false;
    std::unique_lock lock(m_state->mutex); const auto* shape=m_state->Find(handle);
    if(!shape || (settings.enabled && (shape->settings.trigger || m_state->Find(shape->body)->character.IsValid()))) { error="One-way surfaces require a valid non-Trigger environment shape in this world."; return false; }
    const auto old=m_state->oneWays.find(handle);
    if((old==m_state->oneWays.end() && !settings.enabled) || (old!=m_state->oneWays.end() && old->second==settings)) { error.clear(); return true; }
    const bool previouslyEnabled=!m_state->oneWays.empty();
    if(settings.enabled) m_state->oneWays[handle]=settings; else m_state->oneWays.erase(handle);
    ++m_state->topologyRevision;
    if(previouslyEnabled!=!m_state->oneWays.empty()) m_state->RefreshOneWayFlags();
    else m_state->Refilter(*m_state->Find(shape->body));
    error.clear(); return true;
}
bool PhysicsWorld2D::GetOneWaySurface(ShapeHandle2D handle,OneWaySurface2D& output) const
{
    std::shared_lock lock(m_state->mutex); if(!m_state->Find(handle)) return false;
    const auto found=m_state->oneWays.find(handle); output=found==m_state->oneWays.end()?OneWaySurface2D{}:found->second; return true;
}
bool PhysicsWorld2D::SetOneWayIgnored(BodyHandle2D handle,bool ignored)
{
    std::unique_lock lock(m_state->mutex); auto* body=m_state->Find(handle); if(!body) return false;
    const bool changed=ignored?m_state->oneWayIgnored.insert(handle).second:m_state->oneWayIgnored.erase(handle)!=0;
    if(changed) { ++m_state->topologyRevision; m_state->Refilter(*body); }
    return true;
}
bool PhysicsWorld2D::IsOneWayIgnored(BodyHandle2D handle) const
{ std::shared_lock lock(m_state->mutex); return m_state->Find(handle) && m_state->oneWayIgnored.contains(handle); }
OneWayDiagnostics2D PhysicsWorld2D::GetOneWayDiagnostics() const
{
    std::shared_lock lock(m_state->mutex); OneWayDiagnostics2D result;
    result.preSolveCalls=m_state->preSolveCalls.load(); result.preContinuousCalls=m_state->preContinuousCalls.load();
    result.rejectedContacts=m_state->rejectedContacts.load(); result.rejectedContinuous=m_state->rejectedContinuous.load(); result.surfaceCount=uint32_t(m_state->oneWays.size());
    for(const auto& body:m_state->bodies) if(body && !b2Body_IsContactRecyclingEnabled(body->native)) ++result.recyclingDisabledBodies;
    return result;
}
