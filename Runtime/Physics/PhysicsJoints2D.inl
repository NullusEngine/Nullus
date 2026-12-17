// Included by PhysicsWorld2D.cpp after its private records.
namespace
{
b2Transform JointFrame2D(Maths::Vector2 position,float rotation)
{ return {Native(position),b2MakeRot(rotation)}; }
void ConfigureJoint2D(b2JointId id,const JointSettings2D& s)
{
    b2Joint_SetLocalFrameA(id,JointFrame2D(s.anchor,s.rotation));
    b2Joint_SetLocalFrameB(id,JointFrame2D(s.connectedAnchor,s.connectedRotation));
    b2Joint_SetCollideConnected(id,s.collideConnected);
    b2Joint_SetForceThreshold(id,s.breakForce); b2Joint_SetTorqueThreshold(id,s.breakTorque);
    switch(s.type)
    {
    case JointType2D::Distance: case JointType2D::Rope:
    {
        const bool rope=s.type==JointType2D::Rope;
        b2DistanceJoint_SetRestLength(id,s.distance);
        b2DistanceJoint_EnableSpring(id,rope || s.enableSpring || s.enableLimit || s.enableMotor);
        b2DistanceJoint_SetSpringHertz(id,!rope && s.enableSpring?s.hertz:0);
        b2DistanceJoint_SetSpringDampingRatio(id,s.dampingRatio);
        const float maximum=std::numeric_limits<float>::max();
        b2DistanceJoint_SetSpringForceRange(id,rope?0:-maximum,rope?0:maximum);
        b2DistanceJoint_SetLimits(id,rope?0.005f:s.minDistance,s.maxDistance);
        b2DistanceJoint_EnableLimit(id,rope || s.enableLimit);
        b2DistanceJoint_EnableMotor(id,!rope && s.enableMotor);
        b2DistanceJoint_SetTargetMotorSpeed(id,s.motorSpeed); b2DistanceJoint_SetMaxMotorForce(id,s.maxMotorForce);
        break;
    }
    case JointType2D::Revolute:
        b2RevoluteJoint_EnableSpring(id,s.enableSpring); b2RevoluteJoint_SetSpringHertz(id,s.hertz);
        b2RevoluteJoint_SetSpringDampingRatio(id,s.dampingRatio); b2RevoluteJoint_SetTargetAngle(id,s.target);
        b2RevoluteJoint_SetLimits(id,s.lowerLimit,s.upperLimit); b2RevoluteJoint_EnableLimit(id,s.enableLimit);
        b2RevoluteJoint_SetTargetMotorSpeed(id,s.motorSpeed); b2RevoluteJoint_SetMaxMotorTorque(id,s.maxMotorTorque);
        b2RevoluteJoint_EnableMotor(id,s.enableMotor); break;
    case JointType2D::Prismatic:
        b2PrismaticJoint_EnableSpring(id,s.enableSpring); b2PrismaticJoint_SetSpringHertz(id,s.hertz);
        b2PrismaticJoint_SetSpringDampingRatio(id,s.dampingRatio); b2PrismaticJoint_SetTargetTranslation(id,s.target);
        b2PrismaticJoint_SetLimits(id,s.lowerLimit,s.upperLimit); b2PrismaticJoint_EnableLimit(id,s.enableLimit);
        b2PrismaticJoint_SetTargetMotorSpeed(id,s.motorSpeed); b2PrismaticJoint_SetMaxMotorForce(id,s.maxMotorForce);
        b2PrismaticJoint_EnableMotor(id,s.enableMotor); break;
    case JointType2D::Weld:
        b2WeldJoint_SetLinearHertz(id,s.enableSpring?s.linearHertz:0); b2WeldJoint_SetLinearDampingRatio(id,s.linearDampingRatio);
        b2WeldJoint_SetAngularHertz(id,s.enableSpring?s.angularHertz:0); b2WeldJoint_SetAngularDampingRatio(id,s.angularDampingRatio); break;
    case JointType2D::Motor: case JointType2D::Drag:
    {
        const bool drag=s.type==JointType2D::Drag;
        b2MotorJoint_SetLinearVelocity(id,!drag && s.enableMotor?Native(s.linearVelocity):b2Vec2{});
        b2MotorJoint_SetAngularVelocity(id,!drag && s.enableMotor?s.angularVelocity:0);
        b2MotorJoint_SetMaxVelocityForce(id,!drag && s.enableMotor?s.maxMotorForce:0);
        b2MotorJoint_SetMaxVelocityTorque(id,!drag && s.enableMotor?s.maxMotorTorque:0);
        b2MotorJoint_SetLinearHertz(id,drag || s.enableSpring?s.linearHertz:0);
        b2MotorJoint_SetLinearDampingRatio(id,s.linearDampingRatio);
        b2MotorJoint_SetAngularHertz(id,!drag && s.enableSpring?s.angularHertz:0);
        b2MotorJoint_SetAngularDampingRatio(id,s.angularDampingRatio);
        b2MotorJoint_SetMaxSpringForce(id,drag || s.enableSpring?s.maxSpringForce:0);
        b2MotorJoint_SetMaxSpringTorque(id,!drag && s.enableSpring?s.maxSpringTorque:0); break;
    }
    case JointType2D::Wheel:
        b2WheelJoint_EnableSpring(id,s.enableSpring); b2WheelJoint_SetSpringHertz(id,s.hertz);
        b2WheelJoint_SetSpringDampingRatio(id,s.dampingRatio);
        b2WheelJoint_SetLimits(id,s.lowerLimit,s.upperLimit); b2WheelJoint_EnableLimit(id,s.enableLimit);
        b2WheelJoint_SetTargetMotorSpeed(id,s.motorSpeed); b2WheelJoint_SetMaxMotorTorque(id,s.maxMotorTorque);
        b2WheelJoint_EnableMotor(id,s.enableMotor); break;
    }
    b2Joint_WakeBodies(id);
}
b2JointId MakeJoint2D(b2WorldId world,b2BodyId a,b2BodyId b,const JointSettings2D& s,void* owner)
{
    const auto base=[&](b2JointDef& def)
    {
        def.bodyIdA=a; def.bodyIdB=b; def.userData=owner;
        def.localFrameA=JointFrame2D(s.anchor,s.rotation); def.localFrameB=JointFrame2D(s.connectedAnchor,s.connectedRotation);
        def.collideConnected=s.collideConnected; def.forceThreshold=s.breakForce; def.torqueThreshold=s.breakTorque;
    };
    b2JointId result{};
    switch(s.type)
    {
    case JointType2D::Distance: case JointType2D::Rope:
    { auto def=b2DefaultDistanceJointDef(); base(def.base); result=b2CreateDistanceJoint(world,&def); break; }
    case JointType2D::Revolute:
    { auto def=b2DefaultRevoluteJointDef(); base(def.base); result=b2CreateRevoluteJoint(world,&def); break; }
    case JointType2D::Prismatic:
    { auto def=b2DefaultPrismaticJointDef(); base(def.base); result=b2CreatePrismaticJoint(world,&def); break; }
    case JointType2D::Weld:
    { auto def=b2DefaultWeldJointDef(); base(def.base); result=b2CreateWeldJoint(world,&def); break; }
    case JointType2D::Motor: case JointType2D::Drag:
    { auto def=b2DefaultMotorJointDef(); base(def.base); result=b2CreateMotorJoint(world,&def); break; }
    case JointType2D::Wheel:
    { auto def=b2DefaultWheelJointDef(); base(def.base); result=b2CreateWheelJoint(world,&def); break; }
    }
    if(B2_IS_NON_NULL(result)) ConfigureJoint2D(result,s);
    return result;
}
}
void PhysicsWorld2D::State::SetJointSuppression(BodyHandle2D first,BodyHandle2D second,bool suppress)
{
    if(!second.IsValid()) return;
    if(second<first) std::swap(first,second);
    if(suppress) ++jointSuppressed[{first,second}];
    else if(auto found=jointSuppressed.find({first,second}); found!=jointSuppressed.end() && --found->second==0) jointSuppressed.erase(found);
}
bool PhysicsWorld2D::State::RemoveJoint(JointHandle2D handle)
{
    const auto* record=Find(handle); if(!record) return false;
    const auto first=record->first,second=record->second; const bool refilter=!record->settings.collideConnected;
    if(refilter && !record->sample.broken) SetJointSuppression(first,second,false);
    joints[handle.index].reset(); if(++jointGenerations[handle.index]==0) ++jointGenerations[handle.index];
    if(refilter) for(auto body:{first,second}) if(auto* value=Find(body)) Refilter(*value);
    freeJoints.push_back(handle.index); --jointCount; ++topologyRevision; return true;
}
void PhysicsWorld2D::State::CollectJointEvents()
{
    // Copy all threshold identities before destruction invalidates native arrays.
    std::set<JointHandle2D> exceeded; const auto nativeEvents=b2World_GetJointEvents(native);
    for(int i=0;i<nativeEvents.count;++i)
    {
        const auto* record=static_cast<const JointRecord2D*>(nativeEvents.jointEvents[i].userData);
        if(record && Find(record->handle)==record && B2_ID_EQUALS(record->native,nativeEvents.jointEvents[i].jointId)) exceeded.insert(record->handle);
    }
    for(const auto& record:joints) if(record)
    {
        auto& sample=record->sample; sample.stepIndex=statistics.stepIndex; sample.hasReactionData=false; sample.force={}; sample.torque=0;
        if(sample.broken) continue;
        const auto* a=Find(record->first); const auto* b=Find(record->second);
        sample.anchor=Engine(b2Body_GetWorldPoint(a->native,Native(record->settings.anchor)));
        sample.connectedAnchor=b?Engine(b2Body_GetWorldPoint(b->native,Native(record->settings.connectedAnchor))):record->settings.connectedAnchor;
        const auto awake=[](const BodyRecord2D* body) { return body && body->settings.type==BodyType2D::Dynamic && b2Body_IsAwake(body->native); };
        if(awake(a) || awake(b))
        {
            sample.force=Engine(b2Joint_GetConstraintForce(record->native)); sample.torque=b2Joint_GetConstraintTorque(record->native);
            sample.hasReactionData=Finite(sample.force) && std::isfinite(sample.torque);
        }
        if(exceeded.contains(record->handle))
        {
            sample.broken=true; jointEvents.push_back(sample); b2DestroyJoint(record->native); record->native={}; ++topologyRevision;
            if(!record->settings.collideConnected) SetJointSuppression(record->first,record->second,false);
            for(auto body:{record->first,record->second}) if(auto* value=Find(body)) Refilter(*value);
        }
    }
}
JointHandle2D PhysicsWorld2D::CreateJoint(BodyHandle2D first,BodyHandle2D second,const JointSettings2D& settings,std::string& error)
{
    if(!ValidateJointSettings(settings,error)) return {};
    std::unique_lock lock(m_state->mutex); auto* a=m_state->Find(first); auto* b=m_state->Find(second);
    if(!a || (second!=BodyHandle2D{} && !b) || first==second ||
        (a->settings.type!=BodyType2D::Dynamic && !(b && b->settings.type==BodyType2D::Dynamic)))
    { error="Joint endpoints must belong to this world and include a dynamic body; only the second may be the world anchor."; return {}; }
    if(!b && B2_IS_NULL(m_state->jointGround))
    { auto def=b2DefaultBodyDef(); m_state->jointGround=b2CreateBody(m_state->native,&def); }
    if(!b && B2_IS_NULL(m_state->jointGround)) { error="Cannot create the internal joint world anchor."; return {}; }
    auto record=std::make_unique<JointRecord2D>(); record->first=first; record->second=second; record->settings=settings;
    record->native=MakeJoint2D(m_state->native,a->native,b?b->native:m_state->jointGround,settings,record.get());
    if(B2_IS_NULL(record->native)) { error="Box2D rejected the joint."; return {}; }
    uint32_t index;
    if(m_state->freeJoints.empty())
    {
        index=uint32_t(m_state->joints.size()); m_state->joints.reserve(size_t(index)+1); m_state->jointGenerations.reserve(size_t(index)+1);
        m_state->joints.push_back(nullptr); m_state->jointGenerations.push_back(1);
    }
    else { index=m_state->freeJoints.back(); m_state->freeJoints.pop_back(); }
    const JointHandle2D handle{m_state->world,index,m_state->jointGenerations[index]}; record->handle=handle;
    record->sample.joint=handle; record->sample.first=first; record->sample.second=second;
    record->sample.owner=settings.owner; record->sample.stepIndex=m_state->statistics.stepIndex;
    m_state->joints[index]=std::move(record); ++m_state->jointCount; ++m_state->topologyRevision;
    if(!settings.collideConnected) m_state->SetJointSuppression(first,second,true);
    for(auto* body:{a,b}) if(body) m_state->Refilter(*body);
    error.clear(); return handle;
}
bool PhysicsWorld2D::UpdateJoint(JointHandle2D handle,const JointSettings2D& settings,std::string& error)
{
    if(!ValidateJointSettings(settings,error)) return false;
    std::unique_lock lock(m_state->mutex); auto* record=m_state->Find(handle);
    if(!record || record->sample.broken || record->settings.type!=settings.type)
    { error="Joint is stale, foreign, broken or has a different type; create a replacement to change type."; return false; }
    if(settings==record->settings) { error.clear(); return true; }
    const bool refilter=record->settings.collideConnected!=settings.collideConnected;
    if(refilter) m_state->SetJointSuppression(record->first,record->second,!settings.collideConnected);
    ConfigureJoint2D(record->native,settings); record->settings=settings; record->sample.owner=settings.owner;
    if(refilter) for(auto body:{record->first,record->second}) if(auto* value=m_state->Find(body)) m_state->Refilter(*value);
    record->sample.hasReactionData=false; ++m_state->topologyRevision; error.clear(); return true;
}
bool PhysicsWorld2D::Remove(JointHandle2D handle) { std::unique_lock lock(m_state->mutex); return m_state->RemoveJoint(handle); }
bool PhysicsWorld2D::IsValid(JointHandle2D handle) const { std::shared_lock lock(m_state->mutex); return m_state->Find(handle)!=nullptr; }
bool PhysicsWorld2D::GetJointState(JointHandle2D handle,JointState2D& output) const
{
    std::shared_lock lock(m_state->mutex); const auto* record=m_state->Find(handle); if(!record) return false;
    auto value=record->sample; const auto* first=m_state->Find(record->first); const auto* second=m_state->Find(record->second);
    value.anchor=Engine(b2Body_GetWorldPoint(first->native,Native(record->settings.anchor)));
    value.connectedAnchor=second?Engine(b2Body_GetWorldPoint(second->native,Native(record->settings.connectedAnchor))):record->settings.connectedAnchor;
    output=value; return true;
}
bool PhysicsWorld2D::GetJointSettings(JointHandle2D handle,JointSettings2D& output) const
{ std::shared_lock lock(m_state->mutex); const auto* record=m_state->Find(handle); if(!record) return false; output=record->settings; return true; }
uint32_t PhysicsWorld2D::GetJointCount() const { std::shared_lock lock(m_state->mutex); return m_state->jointCount; }
std::vector<JointState2D> PhysicsWorld2D::TakeJointBreakEvents()
{ std::unique_lock lock(m_state->mutex); auto events=std::move(m_state->jointEvents); m_state->jointEvents.clear(); return events; }
