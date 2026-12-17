#include "Assets/Asset.h"

namespace NLS::Core
{
void Asset::Transfer(ObjectArchive& archive)
{
    meta::Variant value(this, meta::variant_policy::WrapObject {});
    archive.TransferObject(value);
}
}
