#pragma once
#include "Animation.h"
#include "Assets/Asset.h"
#include <functional>
#include <map>
#include <memory>
#include <variant>
#include <Reflection/Macros.h>
#include <Reflection/RuntimeMetaProperties.h>
#include "Graph.generated.h"

namespace NLS::Animation
{
ENUM(ParameterType) : uint8_t {Float, Bool, Vector, Trigger};
STRUCT(Parameter)
{
    GENERATED_BODY()
    PROPERTY() uint64_t id = 0;
    PROPERTY() std::string name;
    PROPERTY() ParameterType type = ParameterType::Float;
    Value initial{};
};
ENUM(Compare) : uint8_t {True, False, Less, LessEqual, Greater, GreaterEqual, Equal, NotEqual, All, Any, Not};
STRUCT(Condition)
{
    GENERATED_BODY()
    PROPERTY() std::string parameter;
    PROPERTY() Compare operation = Compare::True;
    PROPERTY() float value = 0;
    PROPERTY() std::vector<Condition> children;
    int32_t parameterIndex = -1; // Compiled, never serialized by the authoring frontend.
};
ENUM(NodeKind) : uint8_t
{
    ReferencePose, SequencePlayer, SequenceEvaluator, BlendSpacePlayer,
    Blend, MultiBlend, LayeredBlend, Additive, StateMachine, SaveCachedPose, UseCachedPose, OutputPose
};
STRUCT(Node)
{
    GENERATED_BODY()
    PROPERTY() uint64_t id = 0;
    PROPERTY() NodeKind kind = NodeKind::ReferencePose;
    PROPERTY() std::string name;
    PROPERTY(::NLS::meta::AssetReference()) std::string clip;
    PROPERTY(::NLS::meta::AssetReference()) std::string blendSpace;
    PROPERTY(::NLS::meta::AssetReference()) std::string mask;
    PROPERTY() std::string parameter;
    PROPERTY() std::string xParameter;
    PROPERTY() std::string yParameter;
    PROPERTY() std::vector<uint64_t> inputs;
    PROPERTY() std::vector<float> weights;
    PROPERTY() float weight = .5f;
    PROPERTY() double sampleTime = 0;
    PROPERTY() uint64_t machine = 0;
    PROPERTY() bool loop = true;
    std::array<float,2> position{};
};
STRUCT(State)
{
    GENERATED_BODY()
    PROPERTY() uint64_t id = 0;
    PROPERTY() std::string name;
    PROPERTY() uint64_t pose = 0;
};
ENUM(BlendCurve) : uint8_t {Linear, SmoothStep};
STRUCT(Transition)
{
    GENERATED_BODY()
    PROPERTY() uint64_t id=0;
    PROPERTY() uint64_t from=0;
    PROPERTY() uint64_t to=0; // from == 0 means Any State.
    PROPERTY() Condition condition;
    PROPERTY() double duration = .2;
    PROPERTY() double exitTime = -1;
    PROPERTY() int32_t priority = 0;
    PROPERTY() bool interruptible = true;
    PROPERTY() BlendCurve curve=BlendCurve::Linear;
};
STRUCT(StateMachine)
{
    GENERATED_BODY()
    PROPERTY() uint64_t id=0;
    PROPERTY() uint64_t initial=0;
    PROPERTY() std::string name;
    PROPERTY() std::vector<State> states;
    PROPERTY() std::vector<Transition> transitions;
};
STRUCT(GraphAsset) : Core::BuiltinAsset<Core::AssetType::AnimationGraph>
{
    GENERATED_BODY()

    GraphAsset() { name = "Animation Graph"; }
    NLS_ANIMATION_API void Transfer(Core::ObjectArchive& archive) override;

    PROPERTY() uint32_t version = 1;
    PROPERTY() std::string id;
    PROPERTY(::NLS::meta::AssetReference()) std::string skeleton;
    PROPERTY() uint64_t output=0;
    PROPERTY() std::vector<Parameter> parameters;
    PROPERTY() std::vector<Node> nodes;
    PROPERTY() std::vector<StateMachine> machines;
};
STRUCT(BlendSample)
{
    GENERATED_BODY()
    PROPERTY(::NLS::meta::AssetReference()) std::string clip;
    PROPERTY() float x = 0;
    PROPERTY() float y = 0;
};

STRUCT(BlendSpaceAsset) : Core::BuiltinAsset<Core::AssetType::BlendSpace>
{
    GENERATED_BODY()

    BlendSpaceAsset() { name = "Blend Space"; }
    PROPERTY() uint32_t version = 1;
    PROPERTY() std::string id;
    PROPERTY() std::string skeleton;
    PROPERTY() uint32_t dimensions = 1;
    PROPERTY() std::vector<BlendSample> samples;
};
STRUCT(BoneMaskAsset) : Core::BuiltinAsset<Core::AssetType::BoneMask>
{
    GENERATED_BODY()

    BoneMaskAsset() { name = "Bone Mask"; }
    NLS_ANIMATION_API void Transfer(Core::ObjectArchive& archive) override;

    PROPERTY() uint32_t version = 1;
    PROPERTY() std::string id;
    PROPERTY(::NLS::meta::AssetReference()) std::string skeleton;
    PROPERTY() float defaultWeight = 0;
    std::map<std::string,float> weights;
};
STRUCT(ClipAsset) : Core::BuiltinAsset<Core::AssetType::AnimationClip>
{
    GENERATED_BODY()

    ClipAsset() { name = "Animation Clip"; }
    NLS_ANIMATION_API void Transfer(Core::ObjectArchive& archive) override;

    PROPERTY() uint32_t version = 1;
    PROPERTY() std::string id;
    PROPERTY(::NLS::meta::AssetReference()) std::string source;
    PROPERTY() std::string skeleton;
    PROPERTY() double start = 0;
    PROPERTY() double end = -1;
    PROPERTY() bool loop = true;
    std::vector<Curve> curves;
    PROPERTY() std::vector<Notify> notifies;
};
struct BlendSpace
{
    std::shared_ptr<const BlendSpaceAsset> source;
    std::vector<std::shared_ptr<const Clip>> clips;
    std::vector<std::array<uint32_t,3>> triangles;
};
struct CompiledNode
{
    Node source;
    std::vector<uint32_t> inputs;
    std::shared_ptr<const Clip> clip;
    std::shared_ptr<const BlendSpace> blendSpace;
    std::vector<float> mask;
    int32_t parameter=-1,xParameter=-1,yParameter=-1,machine=-1;
};
struct AnimationProgram
{
    uint32_t version=1;
    std::string id,dependencySnapshot;
    std::shared_ptr<const Skeleton> skeleton;
    std::vector<Parameter> parameters;
    std::vector<CompiledNode> nodes;
    std::vector<StateMachine> machines;
    uint32_t output=0;
};
struct AnimationFrameResult
{
    std::string skeletonSignature;
    uint64_t revision=0,historyGeneration=0;
    double age=0;
    Pose local;
    std::vector<Maths::Matrix4> model;
    std::map<std::string,float> curves;
    std::vector<NotifyEvent> notifies;
    std::vector<float> nodeWeights;
    std::vector<uint64_t> activeStates;
};
struct BlendWeight {uint32_t sample=0;float weight=0;};
NLS_ANIMATION_API std::vector<BlendWeight> CalculateBlendWeights(const BlendSpace& blend,float x,float y);

class NLS_ANIMATION_API AnimationInstance
{
public:
    AnimationInstance();
    ~AnimationInstance();
    AnimationInstance(const AnimationInstance&)=delete;
    AnimationInstance& operator=(const AnimationInstance&)=delete;
    bool SetProgram(std::shared_ptr<const AnimationProgram> program,std::string& error);
    bool PlayClip(std::shared_ptr<const Skeleton> skeleton,std::shared_ptr<const Clip> clip,std::string& error);
    bool SetFloat(uint64_t id,float value);
    bool SetBool(uint64_t id,bool value);
    bool SetVector(uint64_t id,Value value);
    bool SetTrigger(uint64_t id);
    bool SetFloat(std::string_view name,float value);
    bool SetBool(std::string_view name,bool value);
    bool SetVector(std::string_view name,Value value);
    bool SetTrigger(std::string_view name);
    void Play();
    void Pause(bool paused=true);
    void Stop();
    void Seek(double seconds);
    void SetLooping(bool loop);
    void SetSpeed(float speed);
    bool IsPaused() const;
    double Age() const;
    bool Tick(double deltaTime,std::string& error);
    std::shared_ptr<const AnimationFrameResult> Capture() const;
    const std::shared_ptr<const AnimationProgram>& Program() const;
private:
    struct Impl;
    std::unique_ptr<Impl> m;
};

// Scene-owned serial scheduler. The snapshot/evaluate/publish boundary is shared
// with editor previews and can later be scheduled across independent instances.
class NLS_ANIMATION_API AnimationSystem
{
public:
    void Register(AnimationInstance& instance);
    void Unregister(AnimationInstance& instance);
    bool Update(double deltaTime,std::string& error);
    void Finalize(const std::function<void(AnimationInstance&,const NotifyEvent&)>& sink);
private:
    std::vector<AnimationInstance*> m_instances;
    std::map<AnimationInstance*,uint64_t> m_dispatched;
};
}
