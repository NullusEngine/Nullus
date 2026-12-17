#pragma once

#include "UI/UIDef.h"

#include <cstdint>

namespace NLS::UI
{
/**
 * @brief Process-wide modal input counter: a modal popup or dialog pushes it while it is open.
 *
 * A modal popup or dialog pushes this counter while it is open. The dock consults it and refuses
 * tab interaction (drag, close, menus, scroll) while a modal owns input. The counter is a stack
 * depth rather than a bool so nested popups cannot clear the state early.
 */
class NLS_UI_API UIModalState
{
public:
    /** @brief Push one modal owner onto the stack. */
    static void Push();
    /** @brief Pop one modal owner; extra pops are ignored. */
    static void Pop();
    /** @brief Return true while at least one modal owner is active. */
    [[nodiscard]] static bool IsModal();
    /** @brief Return the current modal stack depth. */
    [[nodiscard]] static uint32_t GetDepth();
};

/** @brief RAII helper that owns one modal input scope. */
class NLS_UI_API UIModalScope
{
public:
    UIModalScope() { UIModalState::Push(); }
    ~UIModalScope() { UIModalState::Pop(); }

    UIModalScope(const UIModalScope&) = delete;
    UIModalScope& operator=(const UIModalScope&) = delete;

    UIModalScope(UIModalScope&&) = delete;
    UIModalScope& operator=(UIModalScope&&) = delete;
};
} // namespace NLS::UI
