#pragma once

#include "UI/Layout/LayoutDirtyTracker.h"
#include "UI/Layout/UICommon.h"
#include "UI/UIDef.h"

#include <memory>

struct YGNode;

namespace NLS::UI
{
class UIElement;
class LayoutNode;

// Drives Yoga for one surface.
//
// Yoga is the layout engine. Nothing in this framework computes a box itself: an element's UILayoutParams are
// translated into Yoga style values, Yoga resolves the tree, and the resulting boxes are read back. That is
// what makes layout behave the same in the editor, in a runtime canvas and in a UI document preview -- they
// all go through this class rather than each carrying its own arithmetic.
//
// One engine owns one Yoga tree. A surface with several panels has one engine and several roots, not one
// engine per panel: Yoga's node ownership is per tree, and a node cannot belong to two.
class NLS_UI_API YogaLayoutEngine
{
public:
    YogaLayoutEngine();
    ~YogaLayoutEngine();

    YogaLayoutEngine(const YogaLayoutEngine&) = delete;
    YogaLayoutEngine& operator=(const YogaLayoutEngine&) = delete;

    // Attaches a root element and its subtree to this engine's Yoga tree, creating nodes for any element that
    // does not have one yet and translating each element's layout params into Yoga style.
    //
    // Safe to call every frame: an element that already has a node keeps it, so a caller that rebuilds its
    // tree each frame does not pay for a new Yoga tree each frame. Rebuilding only what changed is the whole
    // point of the dirty tracker.
    void Attach(const UIElement& root);

    // Resolves the layout for `surfaceWidth` by `surfaceHeight`, in the same units the content was built in.
    //
    // Returns false when the root is not attached or the surface has no usable extent. A caller that lays out
    // twice with the same surface and nothing dirty gets a cheap no-op rather than a recompute.
    bool Calculate(float surfaceWidth, float surfaceHeight, float scale);

    // The engine's dirty flags. A caller marks what it changed before the next Calculate.
    [[nodiscard]] LayoutDirtyTracker& GetDirtyTracker() { return m_dirty; }

    // The box the root resolved to. Zero before the first Calculate.
    [[nodiscard]] float GetRootWidth() const;
    [[nodiscard]] float GetRootHeight() const;

    // The scale the last Calculate ran at, so a caller can tell that a scale change invalidated everything.
    [[nodiscard]] float GetScale() const { return m_scale; }

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
    LayoutDirtyTracker m_dirty;
    float m_scale = 1.0f;
    float m_surfaceWidth = 0.0f;
    float m_surfaceHeight = 0.0f;
    bool m_hasLayout = false;
};
} // namespace NLS::UI
