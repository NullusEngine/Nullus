#pragma once
#include <array>
#include <cstdint>

namespace NLS::Physics
{
struct CollisionLayerMatrix
{
    std::array<uint32_t,32> rows=[] { std::array<uint32_t,32> result; result.fill(~0u); return result; }();
    bool operator==(const CollisionLayerMatrix&) const = default;
    bool Set(uint32_t first,uint32_t second,bool enabled)
    {
        if(first>=32 || second>=32) return false;
        if(enabled) { rows[first]|=uint32_t{1}<<second; rows[second]|=uint32_t{1}<<first; }
        else { rows[first]&=~(uint32_t{1}<<second); rows[second]&=~(uint32_t{1}<<first); }
        return true;
    }
    bool IsValid() const
    {
        for(uint32_t i=0;i<32;++i) for(uint32_t j=0;j<32;++j)
            if(bool(rows[i]&(uint32_t{1}<<j))!=bool(rows[j]&(uint32_t{1}<<i))) return false;
        return true;
    }
    bool Allows(uint32_t first,uint32_t second) const
    {
        for(uint32_t i=0;i<32;++i) if((first&(uint32_t{1}<<i)) && (rows[i]&second)) return true;
        return false;
    }
};
enum class ContactPhase : uint8_t { Enter,Stay,Exit };
template<class Handle>
struct ActivationEvent
{
    Handle body;
    uint64_t stepIndex=0;
    bool awake=false;
};
}
