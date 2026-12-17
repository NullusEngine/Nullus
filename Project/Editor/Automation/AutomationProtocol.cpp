#include "AutomationProtocol.h"
#include <monocypher-ed25519.h>
#include <monocypher.h>
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstring>
#include <iomanip>
#include <limits>
#include <sstream>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <bcrypt.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace NLS::Editor
{
void Require(bool value, const char* code, const char* message) { if (!value) throw Failure(code, message); }
void ObjectKeys(const Json& value, std::initializer_list<const char*> required, std::initializer_list<const char*> optional)
{
    Require(value.is_object(), "InvalidSchema", "Expected object");
    std::set<std::string> keys;
    for (const auto* key : required) { Require(value.contains(key), "InvalidSchema", "Missing required field"); keys.insert(key); }
    for (const auto* key : optional) keys.insert(key);
    for (auto it=value.begin();it!=value.end();++it) Require(keys.count(it.key())!=0,"InvalidSchema","Unknown field");
}
static void Shape(const Json& value, size_t depth=0)
{
    Require(depth<=32,"InvalidSchema","JSON nesting limit");
    Require(!value.is_number() || std::isfinite(value.get<double>()),"InvalidSchema","Non-finite number");
    Require(!value.is_array()||value.size()<=1024,"InvalidSchema","Array limit");
    Require(!value.is_object()||value.size()<=256,"InvalidSchema","Object limit");
    if(value.is_structured())for(const auto& child:value)Shape(child,depth+1);
}
Json ParseMessage(std::string_view text)
{
    Require(text.size()<=MaxMessageBytes,"RequestTooLarge","Message size limit");
    try
    {
        std::vector<std::set<std::string>> objects;
        auto callback=[&](int depth,Json::parse_event_t event,Json& value){
            Require(depth<=32,"InvalidSchema","JSON nesting limit");
            if(event==Json::parse_event_t::object_start)objects.emplace_back();
            if(event==Json::parse_event_t::key){auto& keys=objects.back();Require(keys.insert(value.get<std::string>()).second,"InvalidSchema","Duplicate JSON key");Require(keys.size()<=256,"InvalidSchema","Object limit");}
            if(event==Json::parse_event_t::object_end)objects.pop_back();return true;
        };
        auto value=Json::parse(text.begin(),text.end(),callback);Shape(value);return value;
    }
    catch(const Failure&){throw;}
    catch(...){throw Failure("InvalidSchema","Invalid UTF-8 JSON");}
}
// UTF-16 sorting required by RFC8785; UTF-8 byte ordering differs for astral keys.
static std::u16string SortKey(std::string_view text)
{
    std::u16string out;
    for(size_t i=0;i<text.size();)
    {
        const auto first=static_cast<uint8_t>(text[i++]);uint32_t cp=first;int count=0;
        if(first>=0xf0){cp=first&7;count=3;}else if(first>=0xe0){cp=first&15;count=2;}else if(first>=0xc0){cp=first&31;count=1;}
        Require(first<0x80||count>0,"InvalidSchema","Invalid Unicode");
        for(int j=0;j<count;++j){Require(i<text.size(),"InvalidSchema","Invalid Unicode");const auto c=static_cast<uint8_t>(text[i++]);Require((c&0xc0)==0x80,"InvalidSchema","Invalid Unicode");cp=(cp<<6)|(c&63);}
        Require(cp<=0x10ffff&&!(cp>=0xd800&&cp<=0xdfff),"InvalidSchema","Invalid Unicode");
        if(cp<=0xffff)out.push_back(static_cast<char16_t>(cp));else{cp-=0x10000;out.push_back(static_cast<char16_t>(0xd800+(cp>>10)));out.push_back(static_cast<char16_t>(0xdc00+(cp&1023)));}
    }return out;
}
static std::string Number(double value)
{
    Require(std::isfinite(value),"InvalidSchema","Invalid number");if(value==0)return "0";
    std::array<char,128> buffer{};const auto result=std::to_chars(buffer.data(),buffer.data()+buffer.size(),value,std::chars_format::general);
    Require(result.ec==std::errc(),"InvalidSchema","Number conversion failed");
    std::string s(buffer.data(),result.ptr);bool negative=s[0]=='-';if(negative)s.erase(0,1);
    const auto e=s.find_first_of("eE");int exponent=0;
    if(e!=std::string::npos){exponent=std::stoi(s.substr(e+1));s.resize(e);}
    const auto dot=s.find('.');int point=dot==std::string::npos?static_cast<int>(s.size()):static_cast<int>(dot);
    if(dot!=std::string::npos)s.erase(dot,1);
    point+=exponent;
    while(s.size()>1&&s.front()=='0'){s.erase(0,1);--point;}
    while(s.size()>1&&s.back()=='0')s.pop_back();
    const int scientific=point-1;std::string out;
    if(scientific>=-6&&scientific<21)
    {
        if(point<=0)out="0."+std::string(static_cast<size_t>(-point),'0')+s;
        else if(point>=static_cast<int>(s.size()))out=s+std::string(static_cast<size_t>(point)-s.size(),'0');
        else out=s.substr(0,static_cast<size_t>(point))+"."+s.substr(static_cast<size_t>(point));
    }
    else{out=s.substr(0,1);if(s.size()>1)out+="."+s.substr(1);out+="e";if(scientific>=0)out+='+';out+=std::to_string(scientific);}
    return negative?"-"+out:out;
}
static std::string Encode(const Json& value)
{
    if(value.is_number())return Number(value.get<double>());
    if(value.is_array()){std::string out="[";for(size_t i=0;i<value.size();++i){if(i)out+=',';out+=Encode(value[i]);}return out+"]";}
    if(value.is_object())
    {
        std::vector<std::string> keys;for(auto it=value.begin();it!=value.end();++it)keys.push_back(it.key());
        std::sort(keys.begin(),keys.end(),[](const auto&a,const auto&b){return SortKey(a)<SortKey(b);});
        std::string out="{";for(size_t i=0;i<keys.size();++i){if(i)out+=',';out+=Json(keys[i]).dump()+":"+Encode(value.at(keys[i]));}return out+"}";
    }
    if(value.is_string())(void)SortKey(value.get_ref<const std::string&>());
    return value.dump(-1,' ',false,Json::error_handler_t::strict);
}
std::string CanonicalJson(const Json& value){Shape(value);const auto text=Encode(value);Require(text.size()<=MaxMessageBytes/2,"RequestTooLarge","Canonical payload limit");return text;}
std::string HashJson(const Json& value){return Sha256(CanonicalJson(value));}
std::string SigningBytes(std::string_view domain,const Json& value){return "Nullus-AI/"+std::string(domain)+"/v2\n"+CanonicalJson(value);}
static constexpr std::string_view Alphabet="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
std::string Encode64(const uint8_t* data,size_t size)
{
    std::string out;uint32_t bits=0;int count=0;for(size_t i=0;i<size;++i){bits=(bits<<8)|data[i];count+=8;while(count>=6){count-=6;out+=Alphabet[(bits>>count)&63];}}if(count)out+=Alphabet[(bits<<(6-count))&63];return out;
}
std::vector<uint8_t> Decode64(std::string_view value)
{
    Require(value.size()<=256,"InvalidSchema","Base64 limit");std::vector<uint8_t> out;uint32_t bits=0;int count=0;
    for(char c:value){const auto index=Alphabet.find(c);Require(index!=std::string_view::npos,"InvalidSchema","Invalid base64url");bits=(bits<<6)|static_cast<uint32_t>(index);count+=6;if(count>=8){count-=8;out.push_back(static_cast<uint8_t>(bits>>count));}}
    Require(Encode64(out.data(),out.size())==value,"InvalidSchema","Noncanonical base64url");return out;
}
static std::array<uint8_t,32> Public(std::string_view spki)
{
    static constexpr uint8_t prefix[]={0x30,0x2a,0x30,0x05,0x06,0x03,0x2b,0x65,0x70,0x03,0x21,0x00};
    const auto bytes=Decode64(spki);Require(bytes.size()==44&&std::memcmp(bytes.data(),prefix,12)==0,"PermitInvalid","Invalid Ed25519 SPKI");
    std::array<uint8_t,32> out{};std::copy(bytes.begin()+12,bytes.end(),out.begin());return out;
}
bool VerifySignature(std::string_view publicKey,std::string_view domain,const Json& payload,std::string_view signature)
{
    try{const auto key=Public(publicKey);const auto sig=Decode64(signature);if(sig.size()!=64)return false;const auto bytes=SigningBytes(domain,payload);return crypto_ed25519_check(sig.data(),key.data(),reinterpret_cast<const uint8_t*>(bytes.data()),bytes.size())==0;}catch(...){return false;}
}
std::string Sign(const Json& credential,std::string_view domain,const Json& payload)
{
    ObjectKeys(credential,{"schemaVersion","publicKey","privateKey"});Require(credential.at("schemaVersion")==2,"InvalidSchema","Credential version");
    const auto bytes=Decode64(credential.at("privateKey").get<std::string>());
    static constexpr uint8_t prefix[]={0x30,0x2e,0x02,0x01,0x00,0x30,0x05,0x06,0x03,0x2b,0x65,0x70,0x04,0x22,0x04,0x20};
    Require(bytes.size()==48&&std::memcmp(bytes.data(),prefix,16)==0,"AuthenticationFailed","Invalid Ed25519 PKCS8");
    std::array<uint8_t,32> seed{},pub{};std::array<uint8_t,64> secret{},sig{};std::copy(bytes.begin()+16,bytes.end(),seed.begin());
    crypto_ed25519_key_pair(secret.data(),pub.data(),seed.data());Require(pub==Public(credential.at("publicKey").get<std::string>()),"AuthenticationFailed","Credential key mismatch");
    const auto message=SigningBytes(domain,payload);crypto_ed25519_sign(sig.data(),secret.data(),reinterpret_cast<const uint8_t*>(message.data()),message.size());crypto_wipe(secret.data(),secret.size());return Encode64(sig.data(),sig.size());
}
Json Unsigned(Json value){Require(value.is_object()&&value.contains("signature"),"InvalidSchema","Missing signature");value.erase("signature");return value;}
int64_t UtcMillis(){return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();}
std::string Timestamp(int64_t millis)
{
    const auto whole=std::chrono::sys_time<std::chrono::milliseconds>(std::chrono::milliseconds(millis));const auto days=std::chrono::floor<std::chrono::days>(whole);
    const std::chrono::year_month_day ymd{days};const auto time=std::chrono::hh_mm_ss(whole-days);
    std::ostringstream out;out<<std::setfill('0')<<std::setw(4)<<int(ymd.year())<<'-'<<std::setw(2)<<unsigned(ymd.month())<<'-'<<std::setw(2)<<unsigned(ymd.day())<<'T'<<std::setw(2)<<time.hours().count()<<':'<<std::setw(2)<<time.minutes().count()<<':'<<std::setw(2)<<time.seconds().count()<<'.'<<std::setw(3)<<time.subseconds().count()<<'Z';return out.str();
}
int64_t ParseTime(const Json& value)
{
    Require(value.is_string(),"InvalidSchema","Timestamp must be a string");const auto&s=value.get_ref<const std::string&>();
    Require(s.size()==24&&s[4]=='-'&&s[7]=='-'&&s[10]=='T'&&s[13]==':'&&s[16]==':'&&s[19]=='.'&&s[23]=='Z',"InvalidSchema","Invalid timestamp");
    auto num=[&](size_t at,size_t n){int result=0;for(size_t i=at;i<at+n;++i){Require(s[i]>='0'&&s[i]<='9',"InvalidSchema","Invalid timestamp");result=result*10+s[i]-'0';}return result;};
    const std::chrono::year_month_day ymd{std::chrono::year(num(0,4)),std::chrono::month(unsigned(num(5,2))),std::chrono::day(unsigned(num(8,2)))};
    Require(ymd.ok()&&num(11,2)<24&&num(14,2)<60&&num(17,2)<60,"InvalidSchema","Invalid calendar timestamp");
    const auto point=std::chrono::sys_days(ymd)+std::chrono::hours(num(11,2))+std::chrono::minutes(num(14,2))+std::chrono::seconds(num(17,2))+std::chrono::milliseconds(num(20,3));
    return std::chrono::duration_cast<std::chrono::milliseconds>(point.time_since_epoch()).count();
}
void Deadline(const Json& time,int64_t now){const auto deadline=ParseTime(time);Require(deadline>now,"DeadlineExceeded","Deadline expired");Require(deadline-now<=86400000,"InvalidSchema","Deadline exceeds limit");}
std::string RandomHex(size_t count)
{
    Require(count<=64,"InvalidSchema","Random size limit");std::vector<uint8_t> bytes(count);
#ifdef _WIN32
    Require(BCryptGenRandom(nullptr,bytes.data(),static_cast<ULONG>(count),BCRYPT_USE_SYSTEM_PREFERRED_RNG)==0,"InternalError","OS RNG failed");
#else
    const int fd=open("/dev/urandom",O_RDONLY);Require(fd>=0,"InternalError","OS RNG unavailable");size_t offset=0;while(offset<count){const auto n=read(fd,bytes.data()+offset,count-offset);if(n<=0){close(fd);throw Failure("InternalError","OS RNG failed");}offset+=static_cast<size_t>(n);}close(fd);
#endif
    const char* hex="0123456789abcdef";std::string out;for(auto b:bytes){out+=hex[b>>4];out+=hex[b&15];}return out;
}
std::string NewId(){auto hex=RandomHex(16);hex[12]='4';hex[16]="89ab"[(std::string_view("0123456789abcdef").find(hex[16])&3)];return hex.substr(0,8)+"-"+hex.substr(8,4)+"-"+hex.substr(12,4)+"-"+hex.substr(16,4)+"-"+hex.substr(20);}
Json Handshake(){return {{"schemaVersion",1},{"component","editor-bridge"},{"componentVersion",ComponentVersion},{"protocol",{{"major",2},{"minor",0}}},{"schemaVersions",{2,1}}};}
Json StructuredError(std::string_view code){return {{"code",code},{"message","Editor Automation request failed"},{"retryable",false},{"correlationId",NewId()}};}

EditorGrantVerifier::EditorGrantVerifier(Json trust,Json target):m_trust(std::move(trust)),m_target(std::move(target))
{
    ObjectKeys(m_trust,{"schemaVersion","issuerId","publicKey"});Require(m_trust.at("schemaVersion")==2,"InvalidSchema","Trust version");(void)Public(m_trust.at("publicKey").get<std::string>());
    ObjectKeys(m_target,{"schemaVersion","issuerId","hostEpoch","principalId","taskId","grantId","toolId","resource","projectId","workspaceId","editorInstanceId","sessionGeneration","connectionNonce","operationId","idempotencyKey"});
    Require(m_target.at("schemaVersion")==2&&m_target.at("issuerId")==m_trust.at("issuerId"),"ScopeMismatch","Verifier trust target mismatch");
}
void EditorGrantVerifier::ApplyRevocation(const Json& status,std::string_view challenge,int64_t now)
{
    ObjectKeys(status,{"schemaVersion","issuerId","hostEpoch","connectionNonce","challenge","sequence","policyRevision","issuedAt","expiresAt","revokedPrincipals","revokedGrants","activeKey","signature"});
    Require(VerifySignature(m_trust.at("publicKey").get<std::string>(),"revocations",Unsigned(status),status.at("signature").get<std::string>()),"PermitInvalid","Status signature failed");
    Require(status.at("schemaVersion")==2&&status.at("issuerId")==m_trust.at("issuerId")&&status.at("hostEpoch")==m_target.at("hostEpoch")&&status.at("connectionNonce")==m_target.at("connectionNonce")&&status.at("challenge").get<std::string>()==challenge,"PermitInvalid","Status binding mismatch");
    const auto issued=ParseTime(status.at("issuedAt")),expiry=ParseTime(status.at("expiresAt"));
    Require(issued<=now&&expiry>now&&expiry-issued<=3000,"PermitInvalid","Status is stale");
    Require(m_status.is_null()||status.at("sequence").get<uint64_t>()>=m_status.at("sequence").get<uint64_t>(),"PermitInvalid","Status sequence rolled back");
    ObjectKeys(status.at("activeKey"),{"keyId","publicKey"});(void)Public(status.at("activeKey").at("publicKey").get<std::string>());
    Require(status.at("revokedPrincipals").is_array()&&status.at("revokedGrants").is_array(),"InvalidSchema","Invalid revocation lists");m_status=status;
}
void EditorGrantVerifier::VerifyGrant(const Json& grant,int64_t now)const
{
    ObjectKeys(grant,{"schemaVersion","grantId","issuerId","principalId","taskId","scope","effectiveAt","issuedAt","expiresAt","policyRevision","revocationReference","approvalId","signature"});
    Require(VerifySignature(m_trust.at("publicKey").get<std::string>(),"grant",Unsigned(grant),grant.at("signature").get<std::string>()),"PermitInvalid","Grant signature failed");
    Require(grant.at("schemaVersion")==2&&grant.at("issuerId")==m_target.at("issuerId")&&grant.at("grantId")==m_target.at("grantId")&&grant.at("principalId")==m_target.at("principalId")&&grant.at("taskId")==m_target.at("taskId"),"ScopeMismatch","Grant identity mismatch");
    Require(ParseTime(grant.at("effectiveAt"))<=now&&ParseTime(grant.at("expiresAt"))>now,"GrantUnavailable","Grant validity failed");
    Require(m_online&&!m_status.is_null()&&ParseTime(m_status.at("expiresAt"))>now&&grant.at("policyRevision")==m_status.at("policyRevision"),"PermissionDenied","Online policy status required");
    for(const auto&id:m_status.at("revokedPrincipals"))Require(id!=grant.at("principalId"),"PermissionDenied","Principal revoked");
    for(const auto&id:m_status.at("revokedGrants"))Require(id!=grant.at("grantId"),"PermissionDenied","Grant revoked");
    const auto& scope=grant.at("scope");ObjectKeys(scope,{"projectId","workspaceId","editorInstanceId","sessionGeneration","toolIds","resources","permissionClass"});
    for(const char*key:{"projectId","workspaceId","editorInstanceId","sessionGeneration"})Require(scope.at(key)==m_target.at(key),"ScopeMismatch","Grant target mismatch");
    bool tool=false,resource=false;for(const auto&t:scope.at("toolIds"))tool|=t==m_target.at("toolId");for(const auto&r:scope.at("resources"))resource|=r==m_target.at("resource");Require(tool&&resource,"ScopeMismatch","Grant tool/resource scope mismatch");
}
void EditorGrantVerifier::VerifyInvocation(const Json& permit,const Json& parameters,int64_t now)
{
    ObjectKeys(permit,{"schemaVersion","permitId","issuerId","hostEpoch","grantId","principalId","taskId","scope","resource","toolId","parametersHash","operationId","idempotencyKey","connectionNonce","issuedAt","expiresAt","policyRevision","revocationSequence","keyId","signature"});
    Require(m_online&&!m_status.is_null()&&ParseTime(m_status.at("expiresAt"))>now,"PermitInvalid","Fresh online status required");
    Require(permit.at("keyId")==m_status.at("activeKey").at("keyId")&&VerifySignature(m_status.at("activeKey").at("publicKey").get<std::string>(),"permit",Unsigned(permit),permit.at("signature").get<std::string>()),"PermitInvalid","Permit signature/key failed");
    const auto expiry=ParseTime(permit.at("expiresAt")),issued=ParseTime(permit.at("issuedAt"));Require(expiry>now,"PermitExpired","Permit expired");Require(issued<=now&&expiry-issued<=10000,"PermitInvalid","Invalid permit window");
    Require(permit.at("schemaVersion")==2&&permit.at("revocationSequence")==m_status.at("sequence")&&permit.at("policyRevision")==m_status.at("policyRevision"),"PermissionDenied","Policy changed");
    for(const auto&id:m_status.at("revokedPrincipals"))Require(id!=permit.at("principalId"),"PermissionDenied","Principal revoked");
    for(const auto&id:m_status.at("revokedGrants"))Require(id!=permit.at("grantId"),"PermissionDenied","Grant revoked");
    for(const char* key:{"issuerId","hostEpoch","principalId","taskId","grantId","toolId","connectionNonce","operationId","idempotencyKey"})Require(permit.at(key)==m_target.at(key),"ScopeMismatch","Permit target mismatch");
    const auto&scope=permit.at("scope");ObjectKeys(scope,{"projectId","workspaceId","editorInstanceId","sessionGeneration","toolIds","resources","permissionClass"});
    Require(permit.at("resource")==m_target.at("resource"),"ScopeMismatch","Resource mismatch");bool resource=false,tool=false;
    for(const auto&r:scope.at("resources"))resource|=r==m_target.at("resource");for(const auto&t:scope.at("toolIds"))tool|=t==m_target.at("toolId");Require(resource&&tool,"ScopeMismatch","Tool/resource outside Grant");
    for(const char*key:{"projectId","workspaceId","editorInstanceId","sessionGeneration"})Require(scope.at(key)==m_target.at(key),"ScopeMismatch","Project/Editor generation mismatch");
    Require(HashJson(parameters)==permit.at("parametersHash").get<std::string>(),"PermitInvalid","Parameter hash mismatch");
    const auto id=permit.at("permitId").get<std::string>(),operation=permit.at("operationId").get<std::string>();Require(!m_consumed.count(id)&&!m_consumed.count(operation),"ReplayDetected","Invocation already consumed");
    Require(m_consumed.size()<2048,"HostBusy","Replay budget exhausted");m_consumed.insert(id);m_consumed.insert(operation);
}
void EditorGrantVerifier::Disconnect(){m_online=false;m_status=Json();}
}
