#pragma once
#include <Json/json.hpp>
#include <chrono>
#include <cstdint>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace NLS::Editor
{
using Json = nlohmann::json;
inline constexpr size_t MaxMessageBytes = 65536;
inline constexpr std::string_view ComponentVersion = "0.4.0";
struct Failure : std::runtime_error
{
    std::string code;
    Failure(std::string codeValue, std::string message) : std::runtime_error(std::move(message)), code(std::move(codeValue)) {}
};
void Require(bool value, const char* code, const char* message);
void ObjectKeys(const Json& value, std::initializer_list<const char*> required, std::initializer_list<const char*> optional = {});
Json ParseMessage(std::string_view text);
std::string CanonicalJson(const Json& value);
std::string SigningBytes(std::string_view domain, const Json& payload);
std::string Sha256(std::string_view bytes); // existing Core provider in Editor; OS crypto in standalone tests
std::string HashJson(const Json& value);
std::vector<uint8_t> Decode64(std::string_view value);
std::string Encode64(const uint8_t* data, size_t size);
bool VerifySignature(std::string_view publicKey, std::string_view domain, const Json& payload, std::string_view signature);
std::string Sign(const Json& credential, std::string_view domain, const Json& payload);
Json Unsigned(Json value);
int64_t UtcMillis();
std::string Timestamp(int64_t millis);
int64_t ParseTime(const Json& value);
void Deadline(const Json& value, int64_t now);
std::string RandomHex(size_t bytes);
std::string NewId();
Json Handshake();
Json StructuredError(std::string_view code);

// Reference-v2-compatible public-key verifier. No Editor private authority key.
class EditorGrantVerifier
{
public:
    EditorGrantVerifier(Json trust, Json expectedTarget);
    void ApplyRevocation(const Json& snapshot, std::string_view expectedChallenge, int64_t now);
    void VerifyGrant(const Json& grant, int64_t now) const;
    void VerifyInvocation(const Json& permit, const Json& parameters, int64_t now);
    void Disconnect();
private:
    Json m_trust, m_target, m_status;
    std::set<std::string> m_consumed;
    bool m_online = true;
};
}
