#include "OneWaySurface2D.h"
#include <cmath>
namespace NLS::Physics
{
bool ValidateOneWaySurface(const OneWaySurface2D& s,std::string& error)
{
    const double length=std::hypot(double(s.normal.x),double(s.normal.y));
    if(!std::isfinite(length) || length<1e-6 || length>1e6 || !std::isfinite(s.margin) || s.margin<0 || s.margin>1 ||
        !std::isfinite(s.minimumNormalDot) || s.minimumNormalDot<0 || s.minimumNormalDot>1)
    { error="One-way surfaces require a finite nonzero normal, margin in [0,1] meters and normal dot in [0,1]."; return false; }
    error.clear(); return true;
}
}
