#include "Core/SceneViewCameraInteractionStateMachine.h"

#include <array>

namespace NLS::Editor
{
static_assert(static_cast<int>(SceneViewCameraInteractionStateId::Count) == 6,
    "Update SceneViewCameraInteractionStateMachine transitions when adding camera interaction states.");

namespace
{
SceneViewCameraInteractionTransition MakeTransition(
    const SceneViewCameraInteractionStateId p_previousState,
    const SceneViewCameraInteractionStateId p_nextState)
{
    SceneViewCameraInteractionTransition transition;
    transition.previousState = p_previousState;
    transition.nextState = p_nextState;
    transition.stateChanged = p_previousState != p_nextState;
    return transition;
}

SceneViewCameraInteractionTransition MakeActiveEntryTransition(
    const SceneViewCameraInteractionStateId p_previousState,
    const SceneViewCameraInteractionStateId p_nextState,
    const NLS::Cursor::ECursorShape p_cursorShape)
{
    auto transition = MakeTransition(p_previousState, p_nextState);
    if (transition.stateChanged)
    {
        transition.shouldAcquireCursorControl = true;
        transition.shouldEnableInfiniteWrap = true;
        transition.shouldSuppressInitialMouseDelta = true;
        transition.cursorShape = p_cursorShape;
    }
    return transition;
}

SceneViewCameraInteractionTransition MakeNavigationStateSwitchTransition(
    const SceneViewCameraInteractionStateId p_previousState,
    const SceneViewCameraInteractionStateId p_nextState,
    const NLS::Cursor::ECursorShape p_cursorShape)
{
    auto transition = MakeTransition(p_previousState, p_nextState);
    if (transition.stateChanged)
        transition.cursorShape = p_cursorShape;
    return transition;
}

SceneViewCameraInteractionTransition MakeNavigationExitTransition(
    const SceneViewCameraInteractionStateId p_previousState,
    const SceneViewCameraInteractionStateId p_nextState)
{
    auto transition = MakeTransition(p_previousState, p_nextState);
    if (SceneViewCameraInteractionStateMachine::IsNavigationState(p_previousState) && transition.stateChanged)
    {
        transition.shouldReleaseCursorControl = true;
        transition.shouldDisableInfiniteWrap = true;
        transition.shouldResetTransientMouseState = true;
    }
    return transition;
}
}

SceneViewCameraInteractionTransition SceneViewCameraInteractionStateMachine::EvaluateTransition(
    const SceneViewCameraInteractionStateId p_currentState,
    const SceneViewCameraInteractionInputSnapshot& p_input)
{
    if (!p_input.windowFocused)
        return MakeNavigationExitTransition(p_currentState, SceneViewCameraInteractionStateId::Neutral);

    if (p_input.cameraInputBlocked || p_input.wantTextInput)
    {
        auto transition = MakeTransition(p_currentState, SceneViewCameraInteractionStateId::Blocked);
        if (p_currentState != SceneViewCameraInteractionStateId::Blocked)
        {
            transition.shouldReleaseCursorControl = SceneViewCameraInteractionStateMachine::IsNavigationState(p_currentState);
            transition.shouldDisableInfiniteWrap = SceneViewCameraInteractionStateMachine::IsNavigationState(p_currentState);
            transition.shouldResetTransientMouseState = true;
        }
        return transition;
    }

    switch (p_currentState)
    {
    case SceneViewCameraInteractionStateId::Blocked:
        // A fresh press can also be the event that restores viewport focus.
        // Evaluate it in this update; held buttons without a new edge still
        // return to Neutral below and cannot acquire navigation implicitly.
        break;

    case SceneViewCameraInteractionStateId::Fly:
        if (!p_input.rightDown)
            return MakeNavigationExitTransition(p_currentState, SceneViewCameraInteractionStateId::Neutral);
        return MakeTransition(p_currentState, SceneViewCameraInteractionStateId::Fly);

    case SceneViewCameraInteractionStateId::Pan:
        if (!p_input.middleDown)
            return MakeNavigationExitTransition(p_currentState, SceneViewCameraInteractionStateId::Neutral);
        if (p_input.altDown)
            return MakeNavigationStateSwitchTransition(
                p_currentState,
                SceneViewCameraInteractionStateId::Orbit,
                NLS::Cursor::ECursorShape::ORBIT_VIEW);
        return MakeTransition(p_currentState, SceneViewCameraInteractionStateId::Pan);

    case SceneViewCameraInteractionStateId::Orbit:
        if (!p_input.middleDown)
            return MakeNavigationExitTransition(p_currentState, SceneViewCameraInteractionStateId::Neutral);
        if (!p_input.altDown)
            return MakeNavigationStateSwitchTransition(
                p_currentState,
                SceneViewCameraInteractionStateId::Pan,
                NLS::Cursor::ECursorShape::PAN_VIEW);
        return MakeTransition(p_currentState, SceneViewCameraInteractionStateId::Orbit);

    case SceneViewCameraInteractionStateId::Neutral:
        break;

    case SceneViewCameraInteractionStateId::Zoom:
    case SceneViewCameraInteractionStateId::Count:
        return MakeTransition(p_currentState, SceneViewCameraInteractionStateId::Neutral);
    }

    if (!p_input.sceneInputAllowed)
        return MakeTransition(p_currentState, SceneViewCameraInteractionStateId::Neutral);

    if (p_input.rightPressed)
    {
        return MakeActiveEntryTransition(
            p_currentState,
            SceneViewCameraInteractionStateId::Fly,
            NLS::Cursor::ECursorShape::FPS_VIEW);
    }

    if (p_input.middlePressed)
    {
        return MakeActiveEntryTransition(
            p_currentState,
            p_input.altDown ? SceneViewCameraInteractionStateId::Orbit : SceneViewCameraInteractionStateId::Pan,
            p_input.altDown ? NLS::Cursor::ECursorShape::ORBIT_VIEW : NLS::Cursor::ECursorShape::PAN_VIEW);
    }

    return MakeTransition(p_currentState, SceneViewCameraInteractionStateId::Neutral);
}

SceneViewCameraInteractionStateId ResolveSceneViewNavigation(
    SceneViewNavigationButton button, bool alt, bool viewTool, bool rotationLocked, bool orthographic)
{
    using State = SceneViewCameraInteractionStateId;
    switch (button)
    {
    case SceneViewNavigationButton::Middle: return State::Pan;
    case SceneViewNavigationButton::Left:
        if (alt && !rotationLocked) return State::Orbit;
        return alt || viewTool ? State::Pan : State::Neutral;
    case SceneViewNavigationButton::Right:
        if (alt) return State::Zoom;
        return rotationLocked ? State::Pan : (orthographic ? State::Orbit : State::Fly);
    }
    return State::Neutral;
}

SceneViewCameraInteractionTransition SceneViewCameraInteractionStateMachine::EvaluateCapturedNavigation(
    SceneViewCameraInteractionStateId current, SceneViewCameraInteractionStateId requested,
    bool canStart, bool buttonHeld)
{
    using State = SceneViewCameraInteractionStateId;
    using Cursor::ECursorShape;
    if (IsNavigationState(current))
        return buttonHeld ? MakeTransition(current, current) : MakeNavigationExitTransition(current, State::Neutral);
    if (!canStart || !IsNavigationState(requested)) return MakeTransition(current, State::Neutral);
    constexpr std::array shapes{ECursorShape::FPS_VIEW, ECursorShape::PAN_VIEW,
        ECursorShape::ORBIT_VIEW, ECursorShape::ZOOM};
    return MakeActiveEntryTransition(current, requested,
        shapes[static_cast<size_t>(requested) - static_cast<size_t>(State::Fly)]);
}

bool SceneViewCameraInteractionStateMachine::IsNavigationState(const SceneViewCameraInteractionStateId p_state)
{
    return p_state == SceneViewCameraInteractionStateId::Fly ||
        p_state == SceneViewCameraInteractionStateId::Pan ||
        p_state == SceneViewCameraInteractionStateId::Orbit ||
        p_state == SceneViewCameraInteractionStateId::Zoom;
}
} // namespace NLS::Editor
