#pragma once
// Pure C++ OS contract shared by Editor and the standalone attestation helper.
// This is process/socket identity, not an execution sandbox or a build ID.
#ifndef _WIN32
#include <arpa/inet.h>
#include <unistd.h>
#include <sys/stat.h>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>
#ifdef __APPLE__
#include <libproc.h>
#include <sys/proc_info.h>
#endif

namespace NLS::Editor
{
struct Process
{
    int pid=0;
    uint32_t uid=0;
    uint64_t startToken=0;
    std::string startIdentity;
    int64_t startedMillis=0;
    std::filesystem::path executable;
};
inline void Check(bool value){if(!value)throw std::runtime_error("Native process evidence unavailable");}
inline Process Read(int pid)
{
    Check(pid>0);Process value;value.pid=pid;
#if defined(__linux__)
    const auto directory=std::filesystem::path("/proc")/std::to_string(pid);
    struct stat owner{};Check(stat(directory.c_str(),&owner)==0);value.uid=static_cast<uint32_t>(owner.st_uid);
    std::ifstream input(directory/"stat");std::string line;Check(bool(std::getline(input,line)));
    // comm is parenthesized and may contain spaces or ')'. Fields after the
    // final ')' start with field 3; starttime is field 22 (index 19 here).
    const auto end=line.rfind(')');Check(end!=std::string::npos&&end+2<line.size());
    std::istringstream fields(line.substr(end+2));std::string token;
    for(int index=0;index<=19;++index)Check(bool(fields>>token));
    Check(token.find_first_not_of("0123456789")==std::string::npos);value.startToken=std::stoull(token);
    std::ifstream bootFile("/proc/sys/kernel/random/boot_id");std::string bootId;Check(bool(std::getline(bootFile,bootId))&&bootId.size()==36&&bootId.find_first_not_of("0123456789abcdef-")==std::string::npos);
    value.startIdentity="linux:"+bootId+":"+std::to_string(value.startToken);
    std::ifstream system("/proc/stat");uint64_t boot=0;
    while(std::getline(system,line))if(line.rfind("btime ",0)==0){boot=std::stoull(line.substr(6));break;}
    const auto ticks=sysconf(_SC_CLK_TCK);Check(boot>0&&ticks>0&&value.startToken<=UINT64_MAX/1000);
    value.startedMillis=static_cast<int64_t>(boot*1000+value.startToken*1000/static_cast<uint64_t>(ticks));
    // Opening this procfs link hashes the running inode, including an unlinked
    // executable, rather than trusting argv[0] or an Agent-supplied pathname.
    value.executable=directory/"exe";
#elif defined(__APPLE__)
    proc_bsdinfo info{};Check(proc_pidinfo(pid,PROC_PIDTBSDINFO,0,&info,sizeof(info))==sizeof(info));
    value.uid=info.pbi_uid;value.startToken=info.pbi_start_tvsec*1000000+info.pbi_start_tvusec;
    value.startIdentity="darwin:"+std::to_string(value.startToken);
    value.startedMillis=static_cast<int64_t>(value.startToken/1000);
    std::vector<char> path(PROC_PIDPATHINFO_MAXSIZE);Check(proc_pidpath(pid,path.data(),static_cast<uint32_t>(path.size()))>0);
    value.executable=path.data();
#else
    throw std::runtime_error("Unsupported native process evidence backend");
#endif
    Check(value.uid==static_cast<uint32_t>(getuid()));return value;
}
inline bool SameProcess(const Process&left,const Process&right)
{return left.pid==right.pid&&left.uid==right.uid&&left.startToken==right.startToken&&left.startIdentity==right.startIdentity;}

inline bool OwnsLoopbackTcp(const Process&process,uint16_t clientPort,uint16_t hostPort)
{
    Check(clientPort!=0&&hostPort!=0);
#if defined(__linux__)
    std::ifstream table(std::filesystem::path("/proc")/std::to_string(process.pid)/"net/tcp");Check(bool(table));
    std::string line;std::vector<std::string> inodes;
    auto tuple=[](const std::string&text,uint16_t port){const auto split=text.find(':');if(split==std::string::npos)return false;
        return std::stoul(text.substr(0,split),nullptr,16)==inet_addr("127.0.0.1")&&std::stoul(text.substr(split+1),nullptr,16)==port;};
    std::getline(table,line);
    while(std::getline(table,line)){
        std::istringstream input(line);std::vector<std::string> parts;std::string field;while(input>>field)parts.push_back(field);
        if(parts.size()>9&&parts[3]=="01"&&tuple(parts[1],clientPort)&&tuple(parts[2],hostPort))inodes.push_back("socket:["+parts[9]+"]");
    }
    if(inodes.empty())return false;
    std::error_code error;const auto directory=std::filesystem::path("/proc")/std::to_string(process.pid)/"fd";
    std::filesystem::directory_iterator iterator(directory,error);if(error)return false;
    for(const auto&entry:iterator){const auto link=std::filesystem::read_symlink(entry.path(),error);if(error){error.clear();continue;}for(const auto&inode:inodes)if(link.native()==inode)return true;}
    return false;
#elif defined(__APPLE__)
    const int size=proc_pidinfo(process.pid,PROC_PIDLISTFDS,0,nullptr,0);if(size<=0)return false;
    std::vector<proc_fdinfo> descriptors(static_cast<size_t>(size)/sizeof(proc_fdinfo)+16);
    const auto read=proc_pidinfo(process.pid,PROC_PIDLISTFDS,0,descriptors.data(),static_cast<int>(descriptors.size()*sizeof(proc_fdinfo)));if(read<=0)return false;
    for(size_t index=0;index<static_cast<size_t>(read)/sizeof(proc_fdinfo);++index){
        const auto&descriptor=descriptors[index];if(descriptor.proc_fdtype!=PROX_FDTYPE_SOCKET)continue;
        socket_fdinfo info{};if(proc_pidfdinfo(process.pid,descriptor.proc_fd,PROC_PIDFDSOCKETINFO,&info,sizeof(info))!=sizeof(info))continue;
        const auto&socket=info.psi;if(socket.soi_family!=AF_INET||socket.soi_kind!=SOCKINFO_TCP||socket.soi_proto.pri_tcp.tcpsi_state!=TSI_S_ESTABLISHED)continue;
        const auto&internet=socket.soi_proto.pri_tcp.tcpsi_ini;
        if(ntohs(static_cast<uint16_t>(internet.insi_lport))==clientPort&&ntohs(static_cast<uint16_t>(internet.insi_fport))==hostPort&&internet.insi_laddr.ina_46.i46a_addr4.s_addr==htonl(INADDR_LOOPBACK)&&internet.insi_faddr.ina_46.i46a_addr4.s_addr==htonl(INADDR_LOOPBACK))return true;
    }
    return false;
#else
    return false;
#endif
}
}
#endif
