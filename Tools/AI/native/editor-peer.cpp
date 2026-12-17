// Fixed local OS query. No shell, project path, key, token or environment data
// is accepted or printed. This executable is not an Agent tool.
#include "../contracts/native/NativeProcessEvidence.h"
#include <array>
#include <cstdio>
#include <ctime>
#include <iomanip>
#include <iostream>
#include <memory>
#ifdef __APPLE__
#include <CommonCrypto/CommonDigest.h>
#else
#include <openssl/evp.h>
#endif
using namespace NLS::Editor;
static std::string Hash(const std::filesystem::path&path)
{
    std::ifstream file(path,std::ios::binary);NativeEvidence::Check(bool(file));std::array<char,65536> buffer{};std::array<unsigned char,32> digest{};
#ifdef __APPLE__
    CC_SHA256_CTX context{};NativeEvidence::Check(CC_SHA256_Init(&context)==1);
    while(file){file.read(buffer.data(),buffer.size());const auto count=file.gcount();if(count>0)NativeEvidence::Check(CC_SHA256_Update(&context,buffer.data(),static_cast<CC_LONG>(count))==1);}
    NativeEvidence::Check(file.eof()&&CC_SHA256_Final(digest.data(),&context)==1);
#else
    std::unique_ptr<EVP_MD_CTX,decltype(&EVP_MD_CTX_free)> context(EVP_MD_CTX_new(),EVP_MD_CTX_free);NativeEvidence::Check(bool(context));NativeEvidence::Check(EVP_DigestInit_ex(context.get(),EVP_sha256(),nullptr)==1);
    while(file){file.read(buffer.data(),buffer.size());const auto count=file.gcount();if(count>0)NativeEvidence::Check(EVP_DigestUpdate(context.get(),buffer.data(),static_cast<size_t>(count))==1);}
    unsigned int size=0;NativeEvidence::Check(file.eof()&&EVP_DigestFinal_ex(context.get(),digest.data(),&size)==1&&size==digest.size());
#endif
    std::ostringstream out;out<<"sha256:"<<std::hex<<std::setfill('0');for(auto byte:digest)out<<std::setw(2)<<static_cast<unsigned>(byte);return out.str();
}
static uint32_t Number(const char*text,uint32_t maximum){const std::string value=text;NativeEvidence::Check(!value.empty()&&value.find_first_not_of("0123456789")==std::string::npos);const auto result=std::stoull(value);NativeEvidence::Check(result>0&&result<=maximum);return static_cast<uint32_t>(result);}
static std::string Timestamp(int64_t millis){const time_t seconds=static_cast<time_t>(millis/1000);std::tm calendar{};NativeEvidence::Check(gmtime_r(&seconds,&calendar)!=nullptr);char text[32]{};NativeEvidence::Check(std::snprintf(text,sizeof(text),"%04d-%02d-%02dT%02d:%02d:%02d.%03dZ",calendar.tm_year+1900,calendar.tm_mon+1,calendar.tm_mday,calendar.tm_hour,calendar.tm_min,calendar.tm_sec,static_cast<int>(millis%1000))==24);return text;}
int main(int argc,char**argv)
{
    try{
        NativeEvidence::Check(argc==4);const auto pid=Number(argv[1],2147483647),client=Number(argv[2],65535),host=Number(argv[3],65535);
        const auto before=NativeEvidence::Read(static_cast<int>(pid));NativeEvidence::Check(NativeEvidence::OwnsLoopbackTcp(before,static_cast<uint16_t>(client),static_cast<uint16_t>(host)));
        const auto hash=Hash(before.executable),started=Timestamp(before.startedMillis);const auto after=NativeEvidence::Read(static_cast<int>(pid));
        NativeEvidence::Check(NativeEvidence::SameProcess(before,after)&&NativeEvidence::OwnsLoopbackTcp(after,static_cast<uint16_t>(client),static_cast<uint16_t>(host)));
        std::cout<<"{\"schemaVersion\":2,\"processId\":"<<pid<<",\"processStartedAt\":\""<<started<<"\",\"processStartToken\":\""<<before.startIdentity<<"\",\"imageHash\":\""<<hash<<"\"}\n";return 0;
    }catch(...){std::cerr<<"Native Editor peer verification failed\n";return 1;}
}
