#include "UI/Documents/BuildSignature.h"

#include <cmath>
#include <cstdio>

namespace NLS::UI
{
namespace
{
    // The separator between folded values. A unit separator rather than a printable character: a panel's
    // signature folds labels, and a label containing the separator would otherwise let two different contents
    // produce the same string. \x1f cannot appear in a label a user typed by accident, and a caller that
    // genuinely needs one can fold a counter alongside it.
    constexpr char kSeparator = '\x1f';
}

void BuildSignature::Reset()
{
    m_signature.clear();
    m_forced = false;
}

void BuildSignature::Append(const std::string_view value)
{
    // Length-prefixed rather than merely separated. "ab\x1fc" and "a\x1fbc" are different strings and the
    // separator alone would tell them apart, but "1\x1f23" and "12\x1f3" fold the same -- the prefix makes the
    // fold unambiguous for concatenations as well as for single values.
    m_signature += std::to_string(value.size());
    m_signature += kSeparator;
    m_signature.append(value);
}

void BuildSignature::Append(const uint64_t value)
{
    m_signature += std::to_string(value);
    m_signature += kSeparator;
}

void BuildSignature::Append(const int64_t value)
{
    m_signature += std::to_string(value);
    m_signature += kSeparator;
}

void BuildSignature::Append(const double value, const uint32_t precision)
{
    // Formatted rather than folded as its bytes: a double that differs in the last bit of its mantissa is not a
    // change a builder can act on, and folding the bits would rebuild a tree for a value that prints the same.
    char buffer[64] = {};
    std::snprintf(buffer, sizeof(buffer), "%.*f", static_cast<int>(precision), value);
    m_signature += buffer;
    m_signature += kSeparator;
}

void BuildSignature::Append(const bool value)
{
    m_signature += value ? '1' : '0';
    m_signature += kSeparator;
}

bool BuildSignature::Changed() const
{
    // A forced invalidation means the tree is not what the signature describes, whatever the strings say.
    if (m_forced)
        return true;
    // The first build has nothing to compare against, so it always runs.
    if (m_lastCommitted.empty())
        return true;
    return m_signature != m_lastCommitted;
}

void BuildSignature::Commit()
{
    m_lastCommitted = m_signature;
    m_forced = false;
}

void BuildSignature::Invalidate()
{
    m_forced = true;
}
} // namespace NLS::UI
