#pragma once

#include "UI/UIDef.h"

#include <cstdint>
#include <string>

namespace NLS::UI
{
// What a tree was built from, so a rebuild that would produce the same tree can be skipped.
//
// The pattern this replaces: every panel decides for itself whether its content changed, and the panels that
// answered "always" rebuild every element every frame -- correct, and wasteful in a way nobody can see. The
// panels that answered with a hand-written signature (Hierarchy was the only one that got to it) show what the
// others should have: a string of everything the tree is built from, compared against last frame's.
//
// What goes in the signature is the whole design decision. It has to include everything the builder reads --
// labels, depths, expanded flags, selection, the surface size it was given, the filter text -- and nothing it
// does not. Too little and the tree goes stale; too much and the rebuild is skipped when it should not be, or
// run when it should not be, and both are invisible until something on screen is wrong.
//
// Deliberately a value a caller composes rather than a set of fields this type knows about: only the panel
// knows what its builder reads, and a type that guessed would guess wrong.
class NLS_UI_API BuildSignature
{
public:
    BuildSignature() = default;
    ~BuildSignature() = default;

    // Starts a new signature. Called once at the top of a build, or at the top of the part of it that decides
    // whether to build.
    void Reset();

    // Folds a value into the signature.
    //
    // Each overload appends the value and a separator, so "ab" + "c" cannot collide with "a" + "bc". That is the
    // one property a signature needs and the one a naive string concatenation lacks -- a tree that skipped a
    // rebuild because two different contents produced the same string is a bug that only shows up as content
    // that stopped updating.
    void Append(std::string_view value);
    void Append(uint64_t value);
    void Append(int64_t value);
    void Append(double value, uint32_t precision = 3u);
    void Append(bool value);

    // Whether this signature differs from the one stored last time it was committed.
    [[nodiscard]] bool Changed() const;

    // Records this signature as the one the tree was built from. Called after the tree is built, not before:
    // a build that fails or returns early must not claim it produced the tree the signature describes.
    void Commit();

    // Forces the next build to happen. What a panel does when something invalidated its tree for a reason the
    // signature cannot see -- a model reload that keeps the same labels, a theme change, a host resize.
    void Invalidate();

    // The signature being composed, for a caller that wants to log what changed.
    [[nodiscard]] const std::string& Get() const { return m_signature; }
    [[nodiscard]] const std::string& GetLastCommitted() const { return m_lastCommitted; }

private:
    std::string m_signature;
    // Empty means "nothing has been built yet", which is a change by definition -- the first frame of any panel
    // has no tree to compare against.
    std::string m_lastCommitted;
    bool m_forced = false;
};
} // namespace NLS::UI
