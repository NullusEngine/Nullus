#include "EditorAiBridge.h"
#include "Core/Filesystem/FileSystemQuery.h"
#include <algorithm>
#include <array>
#include <cerrno>
#include <filesystem>
#include <fstream>
#include <Debug/Logger.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <aclapi.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <poll.h>
#include <unistd.h>
#include <Tools/AI/contracts/native/NativeProcessEvidence.h>
#endif

namespace NLS::Editor
{
namespace
{
std::atomic<uint64_t> Generation{0};
#ifdef _WIN32
using NativeSocket=SOCKET;constexpr auto InvalidSocket=INVALID_SOCKET;
void CloseSocket(NativeSocket s){closesocket(s);}
struct SocketRuntime{SocketRuntime(){WSADATA data{};Require(WSAStartup(MAKEWORD(2,2),&data)==0,"HostUnavailable","Socket initialization failed");}~SocketRuntime(){WSACleanup();}};
#else
using NativeSocket=int;constexpr auto InvalidSocket=-1;
void CloseSocket(NativeSocket s){close(s);}
struct SocketRuntime{};
#endif
class Rpc
{
public:
    Rpc(const Json& config,std::atomic<bool>& stop):m_config(config),m_stop(stop),m_session(NewId())
    {
        const auto port=m_config.at("port").get<int>();Require(port>0&&port<=65535,"InvalidSchema","Loopback port required");
        m_socket=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);Require(m_socket!=InvalidSocket,"HostUnavailable","Socket unavailable");
#ifdef _WIN32
        u_long mode=1;ioctlsocket(m_socket,FIONBIO,&mode);
#else
        fcntl(m_socket,F_SETFL,O_NONBLOCK);
        fcntl(m_socket,F_SETFD,FD_CLOEXEC);
#ifdef __APPLE__
        int noSignal=1;setsockopt(m_socket,SOL_SOCKET,SO_NOSIGPIPE,&noSignal,sizeof(noSignal));
#endif
#endif
        sockaddr_in address{};address.sin_family=AF_INET;address.sin_addr.s_addr=htonl(INADDR_LOOPBACK);address.sin_port=htons(static_cast<uint16_t>(port));
#ifdef __APPLE__
        address.sin_len=sizeof(address);
#endif
        connect(m_socket,reinterpret_cast<sockaddr*>(&address),sizeof(address));
        try{Wait(false,UtcMillis()+1500);int error=0;
#ifdef _WIN32
            int size=sizeof(error);
#else
            socklen_t size=sizeof(error);
#endif
            Require(getsockopt(m_socket,SOL_SOCKET,SO_ERROR,reinterpret_cast<char*>(&error),&size)==0&&error==0,"HostUnavailable","Host connection failed");
            const auto nonce=RandomHex(32);m_challenge=Call("hello",{{"component",Handshake()},{"clientNonce",nonce}});
            ObjectKeys(m_challenge,{"schemaVersion","component","issuerId","hostEpoch","connectionNonce","clientNonce","sessionId","expiresAt"});
            Require(m_challenge.at("schemaVersion")==2&&m_challenge.at("issuerId")==m_config.at("trust").at("issuerId")&&m_challenge.at("clientNonce")==nonce&&m_challenge.at("sessionId")==m_session,"HostIdentityMismatch","Host challenge mismatch");Deadline(m_challenge.at("expiresAt"),UtcMillis());
            const auto&component=m_challenge.at("component");Require(component.at("component")=="control-host"&&component.at("componentVersion").get<std::string>()==ComponentVersion&&component.at("protocol")==Json({{"major",2},{"minor",0}}),"ComponentIncompatible","Host version mismatch");
            Json parameters={{"role","editor"},{"publicKey",m_config.at("credential").at("publicKey")},{"clientName",nullptr},{"expiresAt",nullptr}};
            const auto proof=Sign(m_config.at("credential"),"authenticate",{{"challenge",m_challenge},{"parameters",parameters}});parameters["proof"]=proof;
            const auto auth=Call("authenticate",parameters);Require(auth.at("access")=="editor","AuthenticationFailed","Editor role not accepted");m_authenticated=true;
        }catch(...){CloseSocket(m_socket);m_socket=InvalidSocket;throw;}
    }
    ~Rpc(){if(m_socket!=InvalidSocket){if(!m_selector.is_null())try{Call("editor_unregister",m_selector);}catch(...){}CloseSocket(m_socket);}}
    Json Call(const std::string&method,Json parameters)
    {
        m_exiting=method=="editor_unregister";const auto requestId=NewId();const auto deadline=UtcMillis()+(m_exiting?200:method=="editor_register"?9000:1500);
        Json body={{"protocol",{{"major",2},{"minor",0}}},{"method",method},{"context",{{"requestId",requestId},{"sessionId",m_session},{"taskId",nullptr},{"deadline",Timestamp(deadline)},{"idempotencyKey",nullptr}}},{"params",std::move(parameters)}};
        if(m_authenticated)body["proof"]=Sign(m_config.at("credential"),"request",{{"challenge",m_challenge},{"request",body}});
        const auto line=CanonicalJson(body)+"\n";size_t sent=0;
        while(sent<line.size()){Wait(false,deadline);
#ifdef __linux__
            const auto n=send(m_socket,line.data()+sent,line.size()-sent,MSG_NOSIGNAL);
#else
            const auto n=send(m_socket,line.data()+sent,static_cast<int>(line.size()-sent),0);
#endif
            Require(n>0,"HostUnavailable","Socket send failed");sent+=static_cast<size_t>(n);}
        std::string bytes;bytes.reserve(4096);
        while(bytes.find('\n')==std::string::npos){Wait(true,deadline);std::array<char,4096> buffer{};const auto n=recv(m_socket,buffer.data(),static_cast<int>(buffer.size()),0);Require(n>0,"HostUnavailable","Host disconnected");bytes.append(buffer.data(),static_cast<size_t>(n));Require(bytes.size()<=MaxMessageBytes,"RequestTooLarge","Host frame too large");}
        Require(bytes.find('\n')==bytes.size()-1,"InvalidSchema","Unexpected pipelined Host response");const auto response=ParseMessage(bytes);ObjectKeys(response,{"body","hostEpoch","signature"});
        Require(VerifySignature(m_config.at("trust").at("publicKey").get<std::string>(),"response",Unsigned(response),response.at("signature").get<std::string>()),"HostIdentityMismatch","Host response signature failed");
        if(!m_challenge.is_null())Require(response.at("hostEpoch")==m_challenge.at("hostEpoch"),"HostIdentityMismatch","Host epoch changed");
        const auto&result=response.at("body");Require(result.at("requestId")==requestId,"InvalidSchema","Response correlation mismatch");
        if(result.at("ok")!=true)throw Failure(result.at("error").at("code").get<std::string>(),"Host rejected Editor request");
        if(method=="editor_register")m_selector={{"instanceId",body.at("params").at("identity").at("instanceId")},{"sessionGeneration",body.at("params").at("identity").at("sessionGeneration")}};
        return result.at("result");
    }
private:
    void Wait(bool read,int64_t deadline)
    {
        while(true){Require(m_exiting||!m_stop.load(),"Cancelled","Bridge stopped");Require(UtcMillis()<deadline,"DeadlineExceeded","Host request timeout");
#ifdef _WIN32
            fd_set set;FD_ZERO(&set);FD_SET(m_socket,&set);timeval delay{0,100000};const auto count=select(static_cast<int>(m_socket+1),read?&set:nullptr,read?nullptr:&set,nullptr,&delay);
#else
            pollfd descriptor{m_socket,static_cast<short>(read?POLLIN:POLLOUT),0};const auto count=poll(&descriptor,1,100);if(count<0&&errno==EINTR)continue;
            Require((descriptor.revents&(POLLERR|POLLNVAL))==0,"HostUnavailable","Socket failed");
#endif
            Require(count>=0,"HostUnavailable","Socket poll failed");if(count>0)return;
        }
    }
    const Json&m_config;std::atomic<bool>&m_stop;std::string m_session;NativeSocket m_socket=InvalidSocket;Json m_challenge,m_selector;bool m_authenticated=false,m_exiting=false;
};
Json Envelope(const Json&reply){ObjectKeys(reply,{"schemaVersion","kind","data"});Require(reply.at("schemaVersion")==2&&reply.at("kind")=="EditorReply","InvalidSchema","Editor reply required");return reply.at("data");}
}
Json ReadBridgeConfiguration(const std::string&path)
{
    std::string bytes;
#ifdef _WIN32
    // Credential + trust pin must not be inherited by unrelated accounts.
    const auto native=std::filesystem::path(path).wstring();PSECURITY_DESCRIPTOR descriptor=nullptr;PSID owner=nullptr;PACL acl=nullptr;
    const auto attributes=GetFileAttributesW(native.c_str());Require(attributes!=INVALID_FILE_ATTRIBUTES&&(attributes&FILE_ATTRIBUTE_REPARSE_POINT)==0,"StatePermissionsUnsafe","Config links are forbidden");
    Require(GetNamedSecurityInfoW(native.c_str(),SE_FILE_OBJECT,OWNER_SECURITY_INFORMATION|DACL_SECURITY_INFORMATION,&owner,nullptr,&acl,nullptr,&descriptor)==ERROR_SUCCESS,"StatePermissionsUnsafe","Config ACL unavailable");
    struct DescriptorGuard{PSECURITY_DESCRIPTOR value;~DescriptorGuard(){LocalFree(value);}} guard{descriptor};
    HANDLE token=nullptr;Require(OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&token)!=0,"StatePermissionsUnsafe","User identity unavailable");
    DWORD count=0;GetTokenInformation(token,TokenUser,nullptr,0,&count);std::vector<uint8_t> buffer(count);const auto ok=GetTokenInformation(token,TokenUser,buffer.data(),count,&count);CloseHandle(token);Require(ok!=0,"StatePermissionsUnsafe","User identity unavailable");
    PSID user=reinterpret_cast<TOKEN_USER*>(buffer.data())->User.Sid;SECURITY_DESCRIPTOR_CONTROL control{};DWORD revision=0;
    Require(EqualSid(owner,user)&&GetSecurityDescriptorControl(descriptor,&control,&revision)&&bool(control&SE_DACL_PROTECTED)&&acl,"StatePermissionsUnsafe","Config owner/ACL is unsafe");
    for(DWORD i=0;i<acl->AceCount;++i){void* raw=nullptr;Require(GetAce(acl,i,&raw)!=0,"StatePermissionsUnsafe","Invalid ACL");const auto*header=static_cast<ACE_HEADER*>(raw);if(header->AceType==ACCESS_ALLOWED_ACE_TYPE){auto*ace=static_cast<ACCESS_ALLOWED_ACE*>(raw);PSID sid=&ace->SidStart;Require(EqualSid(sid,user)||IsWellKnownSid(sid,WinLocalSystemSid)||IsWellKnownSid(sid,WinBuiltinAdministratorsSid),"StatePermissionsUnsafe","Config is accessible to an unrelated account");}else Require(header->AceType==ACCESS_DENIED_ACE_TYPE,"StatePermissionsUnsafe","Unsupported config ACL");}
    Require(NLS::Core::FilesystemQuery::IsRegularFile(path).value&&std::filesystem::file_size(path)<=8192,"InvalidSchema","Bridge config unavailable");std::ifstream input(path,std::ios::binary);bytes.assign(std::istreambuf_iterator<char>(input),std::istreambuf_iterator<char>());
#else
    const int fd=open(path.c_str(),O_RDONLY|O_CLOEXEC|O_NOFOLLOW);Require(fd>=0,"StatePermissionsUnsafe","Private config unavailable");
    struct FileGuard{int value;~FileGuard(){close(value);}} guard{fd};struct stat info{};
    Require(fstat(fd,&info)==0&&S_ISREG(info.st_mode)&&info.st_uid==getuid()&&getuid()==geteuid()&&(info.st_mode&077)==0,"StatePermissionsUnsafe","Config owner/mode is unsafe");
    Require(info.st_size>=0&&info.st_size<=8192,"RequestTooLarge","Config exceeds limit");std::array<char,1024> buffer{};
    while(true){const auto count=read(fd,buffer.data(),buffer.size());if(count<0&&errno==EINTR)continue;Require(count>=0,"InvalidSchema","Config read failed");if(!count)break;bytes.append(buffer.data(),static_cast<size_t>(count));Require(bytes.size()<=8192,"RequestTooLarge","Config exceeds limit");}
#endif
    auto config=ParseMessage(bytes);ObjectKeys(config,{"schemaVersion","port","trust","credential"});Require(config.at("schemaVersion")==2,"ComponentIncompatible","Bridge config version mismatch");
    Require(config.at("port").is_number_integer()&&config.at("port").get<int64_t>()>=1&&config.at("port").get<int64_t>()<=65535,"InvalidSchema","Loopback port required");
    ObjectKeys(config.at("trust"),{"schemaVersion","issuerId","publicKey"});(void)Sign(config.at("credential"),"configuration",Json::object());return config;
}
Json ProcessIdentity(std::string projectId)
{
    static const auto instanceId=NewId(),launchNonce=RandomHex(32);
#ifdef _WIN32
    std::wstring path(32768,L'\0');const auto length=GetModuleFileNameW(nullptr,path.data(),static_cast<DWORD>(path.size()));Require(length>0&&length<path.size(),"InternalError","Executable identity unavailable");path.resize(length);
    FILETIME created{},exit{},kernel{},user{};Require(GetProcessTimes(GetCurrentProcess(),&created,&exit,&kernel,&user)!=0,"InternalError","Process start unavailable");ULARGE_INTEGER ticks{};ticks.LowPart=created.dwLowDateTime;ticks.HighPart=created.dwHighDateTime;
    const auto started=static_cast<int64_t>(ticks.QuadPart/10000-11644473600000ULL);const auto pid=GetCurrentProcessId();
#else
    const auto process=NativeEvidence::Read(static_cast<int>(getpid()));const auto&path=process.executable;const auto started=process.startedMillis;const auto pid=process.pid;
#endif
    std::ifstream file(std::filesystem::path(path),std::ios::binary);Require(file.good(),"InternalError","Executable unavailable");const std::string image((std::istreambuf_iterator<char>(file)),{});
    Json identity={{"schemaVersion",2},{"instanceId",instanceId},{"sessionGeneration",++Generation},{"projectId",std::move(projectId)},{"workspaceId",nullptr},{"buildId",nullptr},{"buildVerification","Unverified"},{"processId",pid},{"processStartedAt",Timestamp(started)},{"imageHash",Sha256(image)},{"capabilityVersion",{{"major",2},{"minor",0}}},{"bridgeProtocolVersion",{{"major",2},{"minor",0}}},{"launchNonce",launchNonce}};
#ifndef _WIN32
    identity["processStartToken"]=process.startIdentity;
#endif
    return identity;
}
EditorAiBridge::EditorAiBridge(Json config,Json identity,std::shared_ptr<EditorSceneQueries> sceneReads):m_config(std::move(config)),m_identity(std::move(identity)),m_hasSceneReads(sceneReads!=nullptr),m_dispatcher(m_config.at("trust"),std::move(sceneReads))
{
    m_facts={{"heartbeat",0},{"readiness",{{"state","Starting"},{"projectLoaded",false},{"servicesReady",false},{"sceneLoaded",false},{"rendererAvailable",false},{"resourcesReady",false},{"windowShown",false},{"pendingResources",0},{"reasons",Json::array({"AwaitingMainThread"})}}}};m_worker=std::thread([this]{Run();});
}
EditorAiBridge::~EditorAiBridge(){Stop();}
Json EditorAiBridge::Identity()const{std::lock_guard lock(m_mutex);return m_identity;}
void EditorAiBridge::Tick(Json readiness)
{
    Json facts;{std::lock_guard lock(m_mutex);facts={{"heartbeat",++m_heartbeat},{"readiness",std::move(readiness)}};m_facts=facts;}
    m_dispatcher.Tick(facts,CapabilityManifest(m_hasSceneReads));
}
void EditorAiBridge::Stop(){if(m_stopping.exchange(true))return;m_connected=false;m_dispatcher.Stop();m_wake.notify_all();if(m_worker.joinable())m_worker.join();}
void EditorAiBridge::Run()
{
    std::string lastError;
    try{SocketRuntime sockets;
    while(!m_stopping.load())
    {
        try
        {
            Rpc rpc(m_config,m_stopping);Json identity;{std::lock_guard lock(m_mutex);m_identity["sessionGeneration"]=++Generation;identity=m_identity;}
            Envelope(rpc.Call("editor_register",{{"identity",identity},{"manifest",CapabilityManifest(m_hasSceneReads)}}));
            if(m_stopping.load())break;m_dispatcher.Connect(identity);m_connected=true;lastError.clear();Json selector={{"instanceId",identity.at("instanceId")},{"sessionGeneration",identity.at("sessionGeneration")}};
            while(!m_stopping.load())
            {
                for(auto request:m_dispatcher.TakeRechecks())
                {
                    const auto id=request.at("deliveryId").get<std::string>(),challenge=request.at("challenge").get<std::string>();request.update(selector);
                    try{auto status=Envelope(rpc.Call("editor_recheck",request));m_dispatcher.Rechecked(id,status.at("snapshot"),challenge);}catch(const Failure&error){m_dispatcher.Cancel(id,error.code);}
                }
                for(auto completed:m_dispatcher.TakeCompletions()){completed.update(selector);try{Envelope(rpc.Call("editor_complete",completed));}catch(const Failure&error){if(error.code!="Cancelled"&&error.code!="GrantUnavailable"&&error.code!="PermitInvalid"&&error.code!="PermissionDenied")throw;}}
                Json poll;{std::lock_guard lock(m_mutex);poll=m_facts;}poll.update(selector);auto data=Envelope(rpc.Call("editor_poll",poll));Require(data.at("commands").is_array()&&data.at("commands").size()<=4,"InvalidSchema","Invalid command batch");
                for(const auto&command:data.at("commands"))
                {
                    auto check=selector;const auto challenge=RandomHex(32);check["deliveryId"]=command.at("deliveryId");check["challenge"]=challenge;
                    try{const auto snapshot=Envelope(rpc.Call("editor_recheck",check));m_dispatcher.Enqueue(command,snapshot.at("snapshot"),challenge);}
                    catch(const Failure&error){
                        auto completion=selector;completion["deliveryId"]=command.at("deliveryId");completion["outcome"]={{"ok",false},{"result",nullptr},{"error",StructuredError(error.code)}};try{rpc.Call("editor_complete",completion);}catch(...) {}}
                }
                std::unique_lock lock(m_mutex);m_wake.wait_for(lock,std::chrono::milliseconds(100),[this]{return m_stopping.load();});
            }
            // Stop's cancellation flag intentionally aborts all IO. Socket close
            // is the authoritative cleanup if graceful unregister cannot send.
        }catch(const Failure&error){if(!m_stopping.load()&&lastError!=error.code){lastError=error.code;NLS_LOG_WARNING("[AI Bridge] Connection unavailable: "+lastError);}}
        catch(...){if(!m_stopping.load()&&lastError!="InvalidSchema"){lastError="InvalidSchema";NLS_LOG_WARNING("[AI Bridge] Connection unavailable: InvalidSchema");}}
        m_connected=false;m_dispatcher.Disconnect();std::unique_lock lock(m_mutex);m_wake.wait_for(lock,std::chrono::milliseconds(500),[this]{return m_stopping.load();});
    }}catch(...){}m_connected=false;m_dispatcher.Disconnect();
}
}
