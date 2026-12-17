#pragma once

#include "UI/Layout/UICommon.h"
#include "UI/UIDef.h"

#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace NLS::UI
{
// Pointer only in this header: a drag session names elements without needing their
// definition, so including UIElement.h here would make every include site pay.
class UIElement;

// What a drag carries, addressed by a type tag rather than a C++ type.
//
// A tag rather than RTTI on purpose: a source and a target are usually in different
// translation units and sometimes in different DLLs, so they cannot compare
// type_info pointers reliably. The tag is a string the two sides agree on -- an
// asset id, a node handle, a palette entry -- and the payload bytes carry the
// detail.
//
// Trivially copyable is a requirement, not a preference. A drag payload is
// snapshotted when the drag starts and delivered when it ends, often across frames
// and trees; anything holding a heap pointer would point at whatever the source did
// with that memory in between.
using DragPayloadBytes = std::vector<std::uint8_t>;

struct DragPayload
{
    // Tag shared by the source and the target. Empty means "no payload".
    std::string type;
    DragPayloadBytes bytes;

    // Copy of the source element's identity, so a target can tell itself apart from
    // the element being dragged -- reordering a list onto itself is a no-op the
    // caller usually wants to skip.
    uint64_t sourceIdentity = 0u;

    [[nodiscard]] bool IsEmpty() const { return type.empty(); }

    // Copies a trivially copyable value into the payload.
    //
    // The static_assert is the whole point: a caller that passes a std::string or a
    // std::vector learns at compile time rather than at the first drop.
    template <typename T>
        requires std::is_trivially_copyable_v<T>
    static DragPayload From(const char* tag, const T& value, uint64_t sourceIdentity = 0u)
    {
        DragPayload payload{};
        payload.type = tag;
        payload.bytes.resize(sizeof(T));
        std::memcpy(payload.bytes.data(), &value, sizeof(T));
        payload.sourceIdentity = sourceIdentity;
        return payload;
    }

    // Reads the value back out, or nullopt when the type tag or the byte count
    // disagrees. The size check is deliberate: a target that reinterpreted a shorter
    // payload would read past it.
    template <typename T>
        requires std::is_trivially_copyable_v<T>
    [[nodiscard]] std::optional<T> As(const char* tag) const
    {
        if (type != tag || bytes.size() != sizeof(T))
            return std::nullopt;
        T value{};
        std::memcpy(&value, bytes.data(), sizeof(T));
        return value;
    }
};

// What the drop half of a gesture is allowed to do.
enum class EDragAcceptPolicy : uint8_t
{
    // A drop onto the element that was pressed changes nothing; only a release on a
    // different element counts. Reordering a list onto its own row is the case this
    // exists for.
    RejectSource,
    // Any matching target accepts, including one inside the source.
    AcceptAny
};

// The rule set for one drag session: which tags a target takes, and what it wants
// done with a hit.
//
// A target declares this rather than matching tag strings inline, because the two
// halves that matter -- "do I take this type" and "what do I do about a drop on
// myself" -- are the same question asked twice across a codebase, and getting the
// second one wrong is a list row that reorders onto itself.
struct DragTargetRules
{
    // Tags this target accepts. Empty means "accept anything", which is what a
    // container that delegates to its children wants.
    std::vector<std::string> acceptedTypes;
    EDragAcceptPolicy sourcePolicy = EDragAcceptPolicy::RejectSource;

    [[nodiscard]] bool Accepts(std::string_view type) const
    {
        if (acceptedTypes.empty())
            return !type.empty();
        for (const auto& accepted : acceptedTypes)
            if (accepted == type)
                return true;
        return false;
    }
};

// What a target reported about the pointer over it. The visual feedback a host draws
// (a highlighted row, an insertion line) keys off this rather than re-deriving it.
enum class EDragTargetResponse : uint8_t
{
    // The pointer is not over this target, or the tag does not match.
    Rejected,
    // The target would accept the drop here.
    Accepted,
    // The target would accept it, but at one specific position -- reordering needs
    // "between row 3 and row 4", not "somewhere in the list".
    AcceptedAtPosition
};

// Where a rejected or accepted drop landed, for a target that reorders.
struct DragHit
{
    EDragTargetResponse response = EDragTargetResponse::Rejected;
    // Element that produced the response. Null for a rejected hit.
    UIElement* target = nullptr;
    // Insertion index the target would use, meaningful only for AcceptedAtPosition.
    int32_t insertionIndex = -1;
};

// Output of a drop.
enum class EDragResult : uint8_t
{
    // No drag was active, so there is nothing to report.
    None,
    // The pointer never left the source. This is a click, not a failed drag.
    CancelledByThreshold,
    // Released outside any accepting target, or over a target that rejected the
    // type. A host may animate the payload back to the source.
    Rejected,
    Dropped
};

struct DragOutcome
{
    EDragResult result = EDragResult::None;
    DragPayload payload{};
    UIElement* source = nullptr;
    UIElement* target = nullptr;
    int32_t insertionIndex = -1;
};

// Runs one drag gesture at a time.
//
// Why a session object rather than free functions: a drag is a state that spans
// many frames -- the pointer moves, many targets get a chance to answer, and only
// one of them is remembered for the drop. Spreading that across call sites is how
// two drags end up active at once, or a drop fires twice because the release frame
// was sampled twice.
//
// The session does not hit-test on its own. It asks the host for the element under
// the pointer, because that is the router's answer to give and a second hit-test
// path would eventually disagree with the one that draws the highlight.
class NLS_UI_API DragSession final
{
public:
    DragSession();
    ~DragSession();

    DragSession(const DragSession&) = delete;
    DragSession& operator=(const DragSession&) = delete;

    // Starts a drag. Returns false when a drag is already active -- only one can be,
    // because two payloads following one pointer is not a gesture any target can
    // resolve. `source` is the element the press landed on.
    [[nodiscard]] bool Begin(DragPayload payload, UIElement* source);

    // Records that the pointer is currently over `candidate`, which answered with
    // `hit`. The last accepting answer wins, which is why this is called during the
    // move samples rather than once at release: a target that is no longer under the
    // pointer must not receive the drop.
    void ObserveCandidate(UIElement* candidate, const DragHit& hit);

    // Ends the drag and reports what happened. `releasedOn` is the element under the
    // pointer at release, or null when it was released outside the tree.
    //
    // A release on nothing is a cancelled drag, not a drop onto nothing: a host can
    // animate the payload back rather than pretending something was accepted.
    [[nodiscard]] DragOutcome End(UIElement* releasedOn, bool draggedPastThreshold);

    // Drops everything without reporting, for when the host loses focus or the tree
    // is replaced. Without it a press that began a drag would stay active across the
    // transition.
    void Cancel();

    [[nodiscard]] bool IsActive() const { return m_active; }
    [[nodiscard]] const DragPayload& GetPayload() const { return m_payload; }
    [[nodiscard]] UIElement* GetSource() const { return m_source; }

    // The target the pointer is currently over, or null. A host draws its drop
    // highlight from this rather than tracking the candidate itself.
    [[nodiscard]] UIElement* GetHoveredTarget() const { return m_hoveredTarget; }
    [[nodiscard]] const DragHit& GetHoveredHit() const { return m_hoveredHit; }
    [[nodiscard]] bool HasAcceptingTarget() const
    {
        return m_hoveredTarget != nullptr &&
            m_hoveredHit.response != EDragTargetResponse::Rejected;
    }

    // Bumped whenever the hovered target or the payload changes, so a host can skip
    // rebuilding drag feedback on frames where nothing moved.
    [[nodiscard]] uint64_t GetRevision() const { return m_revision; }

private:
    void Reset();

    DragPayload m_payload{};
    UIElement* m_source = nullptr;
    UIElement* m_hoveredTarget = nullptr;
    DragHit m_hoveredHit{};
    bool m_active = false;
    uint64_t m_revision = 0u;
};
} // namespace NLS::UI
