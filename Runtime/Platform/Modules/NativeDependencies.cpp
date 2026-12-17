#include "NativeLibrary.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <fstream>
#include <functional>
#include <map>
#include <set>
#include <stdexcept>

namespace NLS::Platform
{
namespace
{
// ELF gABI dynamic table and Apple's mach-o/loader.h. Parse bytes explicitly so
// the build host needs neither target headers nor a target executable tool.
class Reader
{
public:
    explicit Reader(const std::filesystem::path& path) : input(path,std::ios::binary), size(std::filesystem::file_size(path)) {}
    std::vector<uint8_t> Read(uint64_t at, uint64_t count)
    {
        if (at > size || count > size-at || count > 16*1024*1024) throw std::runtime_error("native dependency table range is invalid");
        std::vector<uint8_t> result(static_cast<size_t>(count)); input.clear(); input.seekg(at);
        if (count && !input.read(reinterpret_cast<char*>(result.data()),static_cast<std::streamsize>(count)))
            throw std::runtime_error("native dependency table is unreadable");
        return result;
    }
    std::string String(uint64_t at, uint64_t capacity)
    {
        auto bytes=Read(at,(std::min)(capacity,UINT64_C(4096)));
        auto end=std::find(bytes.begin(),bytes.end(),0);
        if (end==bytes.end() || end==bytes.begin()) throw std::runtime_error("native dependency string is invalid");
        return {bytes.begin(),end};
    }
    uint64_t size;
private:
    std::ifstream input;
};
uint64_t UInt(const std::vector<uint8_t>& bytes,size_t at,size_t width)
{
    if (at>bytes.size() || width>bytes.size()-at) throw std::runtime_error("incomplete native dependency header");
    uint64_t result=0; for (size_t i=0;i<width;++i) result|=uint64_t(bytes[at+i])<<(8*i); return result;
}
std::string Lower(std::string value)
{
    std::transform(value.begin(),value.end(),value.begin(),[](unsigned char c) { return c>='A' && c<='Z' ? c+'a'-'A' : c; }); return value;
}
std::string Utf8(const std::filesystem::path& path)
{ const auto value=path.generic_u8string(); return {reinterpret_cast<const char*>(value.data()),value.size()}; }
bool Within(const std::filesystem::path& file,const std::filesystem::path& root)
{
    const auto relative=file.lexically_relative(root);
    return !relative.empty() && !relative.is_absolute() && *relative.begin()!="..";
}
bool System(const std::string& name,const std::string& platform)
{
    if (platform=="Windows") return NativeLibrary::IsWindowsSystemLibrary(name);
    if (platform=="macOS") return Utf8(std::filesystem::u8path(name).lexically_normal())==name &&
        (name.rfind("/usr/lib/",0)==0 || name.rfind("/System/Library/Frameworks/",0)==0 ||
        name.rfind("/System/Library/PrivateFrameworks/",0)==0);
    static const std::set<std::string> libraries{"libc.so.6","libm.so.6","libdl.so.2","libpthread.so.0","librt.so.1",
        "libstdc++.so.6","libgcc_s.so.1","libc++.so.1","libc++abi.so.1","libunwind.so.1",
        "ld-linux-x86-64.so.2","ld-linux-aarch64.so.1"};
    return libraries.count(name)!=0;
}
std::filesystem::path Expand(const std::string& value,const std::filesystem::path& owner,
    const std::filesystem::path& root,const std::string& platform)
{
    const std::vector<std::string> tokens=platform=="Linux" ? std::vector<std::string>{"${ORIGIN}","$ORIGIN"} :
        std::vector<std::string>{"@loader_path"};
    for (const auto& token : tokens)
        if (value==token || value.rfind(token+"/",0)==0)
        {
            auto path=std::filesystem::weakly_canonical(owner.parent_path()/std::filesystem::u8path(value.substr(token.size()+ (value==token ? 0 : 1))));
            if (!Within(path,root) && path!=root) throw std::runtime_error("native search path escapes plugin root: "+value);
            return path;
        }
    throw std::runtime_error("native search path must be relative to its loader: "+value);
}
NativeDependencyInfo Elf(Reader& file)
{
    const auto header=file.Read(0,64);
    if (UInt(header,0,4)!=0x464c457f || header[4]!=2 || header[5]!=1 || UInt(header,16,2)!=3)
        throw std::runtime_error("dependency inspection requires a little-endian ELF64 shared object");
    const auto offset=UInt(header,32,8), stride=UInt(header,54,2), count=UInt(header,56,2);
    if (stride!=56 || count>4096 || offset>file.size || count>(file.size-offset)/stride)
        throw std::runtime_error("ELF program headers are invalid");
    struct Segment { uint64_t address,offset,size; };
    std::vector<Segment> loads; uint64_t dynamicOffset=0,dynamicSize=0; bool hasDynamic=false;
    const auto program=file.Read(offset,count*stride);
    for (size_t i=0;i<count;++i)
    {
        const auto at=i*stride, type=UInt(program,at,4), raw=UInt(program,at+8,8), size=UInt(program,at+32,8);
        if (raw>file.size || size>file.size-raw) throw std::runtime_error("ELF segment has no file backing");
        if (type==1) loads.push_back({UInt(program,at+16,8),raw,size});
        if (type==2) { if (hasDynamic) throw std::runtime_error("multiple ELF dynamic tables"); hasDynamic=true; dynamicOffset=raw; dynamicSize=size; }
        if (type==3) throw std::runtime_error("a native plugin cannot declare an ELF interpreter");
    }
    NativeDependencyInfo result;
    if (!hasDynamic) return result;
    if (dynamicSize%16 || dynamicSize>1024*1024) throw std::runtime_error("ELF dynamic table limit exceeded");
    const auto table=file.Read(dynamicOffset,dynamicSize);
    std::vector<uint64_t> needed,paths; uint64_t strings=0,stringSize=0,identity=0; bool hasIdentity=false,ended=false;
    for (size_t at=0;at<table.size();at+=16)
    {
        const auto tag=UInt(table,at,8),value=UInt(table,at+8,8);
        if (!tag) { ended=true; break; }
        if (tag==1) needed.push_back(value);
        else if (tag==5) strings=value;
        else if (tag==10) stringSize=value;
        else if (tag==14) { identity=value; hasIdentity=true; }
        else if (tag==15 || tag==29) paths.push_back(value);
        else if (tag==0x6ffffefb || tag==0x6ffffefc || tag==0x7fffffff || tag==0x7ffffffd)
            throw std::runtime_error("ELF audit/filter dependencies are not supported for plugins");
    }
    if (!ended) throw std::runtime_error("unterminated ELF dynamic table");
    if (needed.empty() && paths.empty() && !hasIdentity) return result;
    uint64_t stringOffset=0; bool mapped=false;
    for (const auto& segment : loads)
        if (strings>=segment.address && strings-segment.address<=segment.size && stringSize<=segment.size-(strings-segment.address))
        { if (mapped) throw std::runtime_error("ambiguous ELF string table mapping"); mapped=true; stringOffset=segment.offset+strings-segment.address; }
    if (!mapped || !stringSize) throw std::runtime_error("ELF dynamic string table has no file backing");
    const auto text=[&](uint64_t index) {
        if (index>=stringSize) throw std::runtime_error("ELF string index is outside its table");
        return file.String(stringOffset+index,stringSize-index);
    };
    for (auto index : needed) result.imports.push_back(text(index));
    if (hasIdentity) result.identity=text(identity);
    for (auto index : paths)
    {
        const auto value=text(index); size_t begin=0;
        do { const auto end=value.find(':',begin); result.searchPaths.push_back(value.substr(begin,end==std::string::npos ? end : end-begin));
            if (end==std::string::npos) break; begin=end+1; } while (begin<=value.size());
    }
    return result;
}
NativeDependencyInfo Mach(Reader& file)
{
    const auto header=file.Read(0,32);
    if (UInt(header,0,4)!=0xfeedfacf) throw std::runtime_error("dependency inspection requires thin little-endian Mach-O64");
    const auto count=UInt(header,16,4), size=UInt(header,20,4);
    if (count>65536 || size>16*1024*1024) throw std::runtime_error("Mach-O load command limit exceeded");
    const auto commands=file.Read(32,size); size_t at=0; NativeDependencyInfo result;
    for (uint64_t i=0;i<count;++i)
    {
        const auto command=UInt(commands,at,4), length=UInt(commands,at+4,4);
        if (length<8 || length%8 || length>commands.size()-at) throw std::runtime_error("invalid Mach-O load command");
        const auto type=command & 0x7fffffffu;
        if (type==0xc || type==0xd || type==0x18 || type==0x1f || type==0x20 || type==0x23 || type==0x1c)
        {
            const size_t minimum=type==0x1c ? 12 : 24;
            if (length<minimum) throw std::runtime_error("incomplete Mach-O library command");
            const auto index=UInt(commands,at+8,4);
            if (index<minimum || index>=length) throw std::runtime_error("invalid Mach-O library string offset");
            auto value=file.String(32+at+index,length-index);
            if (type==0xd) result.identity=std::move(value);
            else if (type==0x1c) result.searchPaths.push_back(std::move(value));
            else result.imports.push_back(std::move(value));
        }
        if (type==0x27 || type==0x6 || type==0x7) throw std::runtime_error("Mach-O loader environment/fixed-address libraries are unsupported");
        at+=static_cast<size_t>(length);
    }
    if (at!=commands.size()) throw std::runtime_error("Mach-O load command count/size mismatch");
    return result;
}
}
NativeDependencyInfo NativeLibrary::InspectDependencies(const std::filesystem::path& path,const std::string& platform)
{
    if (platform=="Windows") return {WindowsImports(path),{}, {}};
    Reader reader(path);
    if (platform=="Linux") return Elf(reader);
    if (platform=="macOS") return Mach(reader);
    throw std::runtime_error("unsupported native dependency platform: "+platform);
}
std::vector<std::filesystem::path> NativeLibrary::AuditDependencies(const std::filesystem::path& binary,
    const std::string& platform,const std::string& architecture,const std::vector<std::filesystem::path>& declared,
    const std::filesystem::path& pluginRoot,bool release)
{
    const auto root=std::filesystem::canonical(pluginRoot.empty() ? binary.parent_path() : pluginRoot);
    const auto main=std::filesystem::canonical(binary);
    std::map<std::string,std::filesystem::path> aliases; std::map<std::filesystem::path,NativeDependencyInfo> images;
    auto add=[&](const std::filesystem::path& path,bool dependency) {
        if (std::filesystem::is_symlink(path)) throw std::runtime_error("native dependency symbolic links are unsupported");
        const auto canonical=std::filesystem::canonical(path);
        if (!Within(canonical,root)) throw std::runtime_error("native dependency is outside plugin root");
        ValidateTarget(canonical,platform,architecture);
        auto info=InspectDependencies(canonical,platform);
        if (dependency && platform=="Linux" && info.identity!=Utf8(canonical.filename()))
            throw std::runtime_error("private ELF dependency needs a matching SONAME: "+canonical.generic_string());
        const auto alias=[&](std::string name) {
            if (platform=="Windows") name=Lower(std::move(name));
            const auto [at,inserted]=aliases.emplace(name,canonical);
            if (!inserted && at->second!=canonical) throw std::runtime_error("conflicting native dependency identity: "+name);
        };
        if (!info.identity.empty() && System(info.identity,platform)) throw std::runtime_error("private native library impersonates a system identity");
        alias(Utf8(canonical.filename())); if (!info.identity.empty()) alias(info.identity);
        images.emplace(canonical,std::move(info));
    };
    add(main,false);
    for (const auto& dependency : declared) add(dependency,true);
    std::map<std::filesystem::path,int> state; std::vector<std::filesystem::path> ordered;
    std::function<void(const std::filesystem::path&)> visit=[&](const auto& path) {
        if (state[path]==2) return;
        if (state[path]==1) throw std::runtime_error("cyclic private native dependency closure");
        state[path]=1; const auto& image=images.at(path);
        for (const auto& entry : image.searchPaths) (void)Expand(entry,path,root,platform);
        for (const auto& dependency : image.imports)
        {
            if (dependency.find('\\')!=std::string::npos) throw std::runtime_error("native dependency must use portable path separators");
            const auto filename=Lower(Utf8(std::filesystem::u8path(dependency).filename()));
            if (filename.rfind("nls_",0)==0 || filename.rfind("libnls_",0)==0)
                throw std::runtime_error("Binary Plugin imports an engine implementation: "+dependency);
            if (platform=="Windows" && release && (filename=="ucrtbased.dll" ||
                ((filename.rfind("vcruntime",0)==0 || filename.rfind("msvcp",0)==0 || filename.rfind("msvcr",0)==0) && filename.ends_with("d.dll"))))
                throw std::runtime_error("Shipping plugin imports a debug C/C++ runtime: "+dependency);
            const auto key=platform=="Windows" ? Lower(dependency) : dependency;
            auto found=aliases.find(key);
            if (System(key,platform))
            {
                if (found!=aliases.end() && found->second!=path) throw std::runtime_error("private dependency shadows a system library: "+dependency);
                if (platform=="Windows" && std::filesystem::exists(path.parent_path()/std::filesystem::u8path(dependency)))
                    throw std::runtime_error("plugin directory shadows a system library: "+dependency);
                for (const auto& search : image.searchPaths)
                    if (std::filesystem::exists(Expand(search,path,root,platform)/std::filesystem::u8path(dependency).filename()))
                        throw std::runtime_error("plugin search path shadows a system library: "+dependency);
                continue;
            }
            if (platform!="Windows" && dependency.find('/')!=std::string::npos)
            {
                if (dependency.rfind("@rpath/",0)==0 && platform=="macOS")
                {
                    if (found==aliases.end()) for (const auto& search : image.searchPaths)
                    {
                        const auto candidate=std::filesystem::weakly_canonical(Expand(search,path,root,platform)/std::filesystem::u8path(dependency.substr(7)));
                        if (images.count(candidate)) { found=aliases.find(images.at(candidate).identity); break; }
                    }
                }
                else
                {
                    const auto candidate=Expand(dependency,path,root,platform);
                    found=aliases.end();
                    if (images.count(candidate)) found=aliases.find(Utf8(candidate.filename()));
                }
            }
            if (found==aliases.end()) throw std::runtime_error("undeclared/missing native dependency: "+dependency);
            if (platform=="macOS" && images.at(found->second).identity!=dependency)
                throw std::runtime_error("private Mach-O dependency install_name does not match import: "+dependency);
            visit(found->second);
        }
        state[path]=2; if (path!=main) ordered.push_back(path);
    };
    visit(main);
    // Also audit declared helpers not referenced directly by the main image.
    for (const auto& [path,info] : images) visit(path);
    return ordered;
}
}
