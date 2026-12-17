#include "Automation/AutomationProtocol.h"
#include <array>
#include <iomanip>
#include <sstream>
#ifdef _WIN32
#include <windows.h>
#include <bcrypt.h>
#elif defined(__APPLE__)
#include <CommonCrypto/CommonDigest.h>
#else
#include <openssl/sha.h>
#endif
namespace NLS::Editor
{
// Tests use the OS crypto provider; actual Editor uses existing Core SHA-256.
std::string Sha256(std::string_view bytes)
{
    std::array<uint8_t,32> digest{};
#ifdef _WIN32
    Require(BCryptHash(BCRYPT_SHA256_ALG_HANDLE,nullptr,0,reinterpret_cast<PUCHAR>(const_cast<char*>(bytes.data())),static_cast<ULONG>(bytes.size()),digest.data(),static_cast<ULONG>(digest.size()))==0,"InternalError","OS SHA-256 failed");
#elif defined(__APPLE__)
    CC_SHA256(bytes.data(),static_cast<CC_LONG>(bytes.size()),digest.data());
#else
    SHA256(reinterpret_cast<const unsigned char*>(bytes.data()),bytes.size(),digest.data());
#endif
    std::ostringstream out;out<<"sha256:"<<std::hex<<std::setfill('0');for(auto byte:digest)out<<std::setw(2)<<static_cast<unsigned>(byte);return out.str();
}
}
