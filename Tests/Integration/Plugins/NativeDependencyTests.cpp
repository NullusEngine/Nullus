#include <gtest/gtest.h>
#include "Platform/Modules/NativeLibrary.h"
#include "Guid.h"
#include <fstream>
#include <cstring>

namespace
{
using NLS::Platform::NativeLibrary;
void Put(std::vector<uint8_t>& bytes,size_t at,uint64_t value,size_t width)
{ for (size_t i=0;i<width;++i) bytes.at(at+i)=static_cast<uint8_t>(value>>(8*i)); }
std::vector<uint8_t> Elf(const std::string& identity,const std::vector<std::string>& imports,
    const std::string& rpath="$ORIGIN")
{
    std::vector<uint8_t> bytes(4096); Put(bytes,0,0x464c457f,4); bytes[4]=2; bytes[5]=1;
    Put(bytes,16,3,2); Put(bytes,18,62,2); Put(bytes,32,64,8); Put(bytes,54,56,2); Put(bytes,56,2,2);
    Put(bytes,64,1,4); Put(bytes,64+16,0x400000,8); Put(bytes,64+32,bytes.size(),8);
    Put(bytes,120,2,4); Put(bytes,120+8,256,8); Put(bytes,120+16,0x400100,8);
    size_t dynamic=256,strings=1025;
    const auto entry=[&](uint64_t tag,uint64_t value) { Put(bytes,dynamic,tag,8); Put(bytes,dynamic+8,value,8); dynamic+=16; };
    const auto text=[&](const std::string& value) { const auto index=strings-1024; std::memcpy(bytes.data()+strings,value.c_str(),value.size()+1); strings+=value.size()+1; return index; };
    entry(5,0x400400);
    for (const auto& value : imports) entry(1,text(value));
    if (!identity.empty()) entry(14,text(identity));
    if (!rpath.empty()) entry(29,text(rpath));
    entry(10,strings-1024); entry(0,0); Put(bytes,120+32,dynamic-256,8); return bytes;
}
std::vector<uint8_t> Mach(const std::string& identity,const std::vector<std::string>& imports,
    const std::string& rpath="@loader_path")
{
    std::vector<uint8_t> bytes(4096); Put(bytes,0,0xfeedfacf,4); Put(bytes,4,0x01000007,4); Put(bytes,12,identity.empty() ? 8 : 6,4);
    size_t at=32; uint32_t count=0;
    const auto command=[&](uint32_t type,const std::string& text) {
        const auto minimum=type==0x8000001c ? 12u : 24u;
        const auto length=(minimum+text.size()+1+7)&~size_t{7};
        Put(bytes,at,type,4); Put(bytes,at+4,length,4); Put(bytes,at+8,minimum,4);
        std::memcpy(bytes.data()+at+minimum,text.c_str(),text.size()+1); at+=length; ++count;
    };
    if (!identity.empty()) command(0xd,identity);
    if (!rpath.empty()) command(0x8000001c,rpath);
    for (const auto& value : imports) command(0xc,value);
    Put(bytes,16,count,4); Put(bytes,20,at-32,4); bytes.resize((std::max)(at,size_t{64})); return bytes;
}
struct Images
{
    std::filesystem::path root=std::filesystem::temp_directory_path()/("NullusNativeAudit-"+NLS::Guid::New().ToString());
    Images() { std::filesystem::create_directories(root); }
    ~Images() { std::error_code ignored; std::filesystem::remove_all(root,ignored); }
    std::filesystem::path Write(const std::string& name,const std::vector<uint8_t>& bytes)
    {
        const auto file=root/name; std::ofstream output(file,std::ios::binary);
        output.write(reinterpret_cast<const char*>(bytes.data()),bytes.size()); output.close(); return file;
    }
};
}
TEST(NativeDependencyAudit, ElfReadsVirtualStringTableAndOrdersRealPrivateFiles)
{
    Images files;
    auto main=files.Write("Plugin.so",Elf("",{"libHelper.so","libc.so.6"}));
    auto helper=files.Write("libHelper.so",Elf("libHelper.so",{"libLeaf.so"}));
    auto leaf=files.Write("libLeaf.so",Elf("libLeaf.so",{}));
    const auto info=NativeLibrary::InspectDependencies(main,"Linux");
    ASSERT_EQ(info.imports.size(),2u); EXPECT_EQ(info.searchPaths,std::vector<std::string>{"$ORIGIN"});
    const auto closure=NativeLibrary::AuditDependencies(main,"Linux","x64",{helper,leaf},files.root);
    ASSERT_EQ(closure.size(),2u); EXPECT_EQ(closure[0],std::filesystem::canonical(leaf)); EXPECT_EQ(closure[1],std::filesystem::canonical(helper));
    EXPECT_THROW(NativeLibrary::AuditDependencies(main,"Linux","x64",{helper},files.root),std::runtime_error);
    EXPECT_THROW(NativeLibrary::AuditDependencies(main,"Linux","arm64",{helper,leaf},files.root),std::runtime_error);
}
TEST(NativeDependencyAudit, ElfRejectsAmbientPathsCyclesAndInvalidVirtualAddresses)
{
    Images files;
    auto bad=files.Write("Absolute.so",Elf("",{},"/developer/build/lib"));
    EXPECT_THROW(NativeLibrary::AuditDependencies(bad,"Linux","x64",{},files.root),std::runtime_error);
    bad=files.Write("Escape.so",Elf("",{},"$ORIGIN/../../outside"));
    EXPECT_THROW(NativeLibrary::AuditDependencies(bad,"Linux","x64",{},files.root),std::runtime_error);
    bad=files.Write("EmptyPath.so",Elf("",{},"$ORIGIN:"));
    EXPECT_THROW(NativeLibrary::AuditDependencies(bad,"Linux","x64",{},files.root),std::runtime_error);
    auto main=files.Write("Main.so",Elf("",{"A.so"}));
    auto a=files.Write("A.so",Elf("A.so",{"B.so"})); auto b=files.Write("B.so",Elf("B.so",{"A.so"}));
    EXPECT_THROW(NativeLibrary::AuditDependencies(main,"Linux","x64",{a,b},files.root),std::runtime_error);
    auto bytes=Elf("",{"libc.so.6"}); Put(bytes,256+8,UINT64_MAX-3,8); bad=files.Write("Invalid.so",bytes);
    EXPECT_THROW(NativeLibrary::InspectDependencies(bad,"Linux"),std::runtime_error);
}
TEST(NativeDependencyAudit, ElfRejectsEngineImportsMissingSonameAndSystemShadowing)
{
    Images files;
    auto main=files.Write("Engine.so",Elf("",{"libNLS_Core.so"}));
    EXPECT_THROW(NativeLibrary::AuditDependencies(main,"Linux","x64",{},files.root),std::runtime_error);
    main=files.Write("Plugin.so",Elf("",{"Helper.so"})); auto helper=files.Write("Helper.so",Elf("",{}));
    EXPECT_THROW(NativeLibrary::AuditDependencies(main,"Linux","x64",{helper},files.root),std::runtime_error);
    main=files.Write("System.so",Elf("",{"libc.so.6"})); files.Write("libc.so.6",{0});
    EXPECT_THROW(NativeLibrary::AuditDependencies(main,"Linux","x64",{},files.root),std::runtime_error);
}
TEST(NativeDependencyAudit, MachReadsInstallNamesAndAuditsTransitiveClosure)
{
    Images files;
    auto main=files.Write("Plugin.dylib",Mach("",{"@rpath/Helper.dylib","/usr/lib/libSystem.B.dylib"}));
    auto helper=files.Write("Helper.dylib",Mach("@rpath/Helper.dylib",{"@rpath/Leaf.dylib"}));
    auto leaf=files.Write("Leaf.dylib",Mach("@rpath/Leaf.dylib",{}));
    EXPECT_EQ(NativeLibrary::InspectDependencies(helper,"macOS").identity,"@rpath/Helper.dylib");
    auto closure=NativeLibrary::AuditDependencies(main,"macOS","x64",{helper,leaf},files.root);
    ASSERT_EQ(closure.size(),2u); EXPECT_EQ(closure[0],std::filesystem::canonical(leaf));
    EXPECT_THROW(NativeLibrary::AuditDependencies(main,"macOS","x64",{helper},files.root),std::runtime_error);
    auto absolute=files.Write("Absolute.dylib",Mach("",{},"/Users/developer/build"));
    EXPECT_THROW(NativeLibrary::AuditDependencies(absolute,"macOS","x64",{},files.root),std::runtime_error);
    auto bytes=Mach("",{"@rpath/Helper.dylib"}); Put(bytes,32+4,UINT32_MAX,4); auto corrupt=files.Write("Corrupt.dylib",bytes);
    EXPECT_THROW(NativeLibrary::InspectDependencies(corrupt,"macOS"),std::runtime_error);
}
