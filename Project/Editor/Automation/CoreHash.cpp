#include "AutomationProtocol.h"
#include <Assets/ArtifactManifest.h>
namespace NLS::Editor
{
std::string Sha256(std::string_view bytes)
{
    return "sha256:"+NLS::Core::ToHexString(NLS::Core::ComputeSha256(reinterpret_cast<const uint8_t*>(bytes.data()),bytes.size()));
}
}
