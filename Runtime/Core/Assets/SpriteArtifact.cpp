#include "Assets/AssetReference.h"
#include "Assets/SpriteArtifact.h"
#include "Assets/NpakArchive.h"
#include "Assets/SpriteSheet.h"

#include <bit>
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace NLS::Core
{
namespace
{
constexpr uint32_t Magic = 0x5250534e; // NSPR, little endian
constexpr uint32_t PlayerSpriteVersion = 5u;
constexpr size_t MaxPayloadBytes = 2 * 1024 * 1024;
void WriteU32(std::vector<uint8_t>& out, uint32_t value)
{
    for (unsigned shift = 0; shift < 32; shift += 8) out.push_back(uint8_t(value >> shift));
}
void WriteString(std::vector<uint8_t>& out, const std::string& value)
{
    WriteU32(out, uint32_t(value.size()));
    out.insert(out.end(), value.begin(), value.end());
}
struct Reader
{
    std::span<const uint8_t> bytes;
    size_t cursor = 0;
    uint32_t U32()
    {
        if (bytes.size() - cursor < 4) throw std::runtime_error("Truncated sprite artifact");
        uint32_t value = 0;
        for (unsigned shift = 0; shift < 32; shift += 8) value |= uint32_t(bytes[cursor++]) << shift;
        return value;
    }
    std::string String()
    {
        const auto size = U32();
        if (size > 4096 || size > bytes.size() - cursor) throw std::runtime_error("Invalid sprite string size");
        std::string value(reinterpret_cast<const char*>(bytes.data() + cursor), size);
        cursor += size;
        return value;
    }
};
float Setting(const AssetMeta& meta, const char* key, float fallback)
{
    const auto found = meta.settings.find(key);
    if (found == meta.settings.end()) return fallback;
    size_t count = 0;
    const auto value = std::stof(found->second, &count);
    if (count != found->second.size()) throw std::runtime_error(std::string("Invalid sprite setting: ") + key);
    return value;
}
uint32_t BorderSetting(const AssetMeta& meta,const char* key)
{
    const auto found=meta.settings.find(key);if(found==meta.settings.end())return 0;
    size_t count=0;const auto value=std::stoull(found->second,&count);
    if(count!=found->second.size()||value>UINT32_MAX)throw std::runtime_error(std::string("Invalid Sprite border: ")+key);
    return uint32_t(value);
}
}

bool SpriteArtifact::Validate(std::string& error) const
{
    if(!ValidateRendering(error))return false;
    if(!hasPhysicsOutline&&!physicsPaths.empty()){error="Sprite physics paths require the outline flag";return false;}
    return ValidateSpriteOutlinePaths(physicsPaths,width,height,error);
}

bool SpriteArtifact::ValidateRendering(std::string& error) const
{
    error.clear();
    const auto identity = NLS::Guid::TryParse(id);
    const bool validTexture = textureFile.empty() ? textureAssetId.IsValid() : !textureAssetId.IsValid() && IsValidNpakPath(textureFile);
    if (!identity || !identity->IsValid() || !validTexture || textureSubAssetKey.empty())
        error = "Sprite requires a stable identity and source texture reference";
    else if (name.size() > 4096 || textureSubAssetKey.size() > 4096)
        error = "Sprite name or reference exceeds the format limit";
    else if (sourceWidth == 0 || sourceHeight == 0 || width == 0 || height == 0 ||
        x > sourceWidth || y > sourceHeight || width > sourceWidth - x || height > sourceHeight - y)
        error = "Sprite rectangle is outside the source image";
    else if(uint64_t(border[0])+border[2]>width||uint64_t(border[1])+border[3]>height)
        error = "Sprite borders must fit inside its rectangle";
    else if (!std::isfinite(pixelsPerUnit) || pixelsPerUnit < 0.0001f ||
        !std::isfinite(pivot[0]) || !std::isfinite(pivot[1]) ||
        pivot[0] < 0 || pivot[0] > 1 || pivot[1] < 0 || pivot[1] > 1)
        error = "Sprite PPU must be positive and pivot must be normalized";
    if (!error.empty()) return false;
    const auto fits = [&](const SpritePixelRect& rect, bool emptyAllowed)
    {
        return rect[0] <= width && rect[1] <= height && rect[2] <= width-rect[0] && rect[3] <= height-rect[1] &&
            ((rect[2] && rect[3]) || (emptyAllowed && !rect[2] && !rect[3]));
    };
    if (trim && !fits(*trim,true)) error = "Sprite trim must fit inside the original rectangle";
    else if (meshPatches.size() > MaxSpriteMeshPatches || (!hasTightMesh && !meshPatches.empty()))
        error = "Sprite tight mesh exceeds its patch limit or has no mesh flag";
    else for (const auto& rect : meshPatches)
    {
        const auto content = ContentRect();
        if (!fits(rect,false) || rect[0] < content[0] || rect[1] < content[1] ||
            uint64_t(rect[0])+rect[2] > uint64_t(content[0])+content[2] ||
            uint64_t(rect[1])+rect[3] > uint64_t(content[1])+content[3])
        { error = "Sprite mesh patch must fit inside its content rectangle"; break; }
    }
    return error.empty();
}

SpritePixelRect SpriteArtifact::ContentRect() const { return trim.value_or(SpritePixelRect{0,0,width,height}); }

std::array<float, 4> SpriteArtifact::LocalRect() const
{
    const auto rect = ContentRect();
    const auto left = (float(rect[0])-pivot[0]*width)/pixelsPerUnit;
    const auto top = (float(height-rect[1])-pivot[1]*height)/pixelsPerUnit;
    return {left,top-float(rect[3])/pixelsPerUnit,left+float(rect[2])/pixelsPerUnit,top};
}

std::array<float, 4> SpriteArtifact::UvRect() const
{
    const auto rect = ContentRect();
    return {float(uint64_t(x)+rect[0])/sourceWidth,float(uint64_t(y)+rect[1])/sourceHeight,
        float(uint64_t(x)+rect[0]+rect[2])/sourceWidth,float(uint64_t(y)+rect[1]+rect[3])/sourceHeight};
}

std::string SpriteArtifact::SubAssetKey() const { return "sprite:" + id; }

std::vector<SpriteOutlinePath> SpriteArtifact::PhysicsPathsInLocal(bool flipX,bool flipY) const
{
    auto paths=physicsPaths;
    for(auto& path:paths)
    {
        for(auto& point:path.points)
        {
            point[0]=(point[0]-pivot[0]*width)/pixelsPerUnit*(flipX?-1.f:1.f);
            point[1]=(height-point[1]-pivot[1]*height)/pixelsPerUnit*(flipY?-1.f:1.f);
        }
        if((SpriteOutlineSignedArea(path.points)>0)==path.hole)std::reverse(path.points.begin(),path.points.end());
    }
    return paths;
}

bool IsSpriteTexture(const AssetMeta& meta)
{
    const auto type = meta.settings.find("TEXTURE_TYPE");
    return meta.assetType == AssetType::Texture && type != meta.settings.end() && type->second == "sprite";
}

std::optional<SpriteArtifact> BuildSingleSpriteArtifact(const AssetMeta& meta, uint32_t sourceWidth,
    uint32_t sourceHeight, std::string textureSubAssetKey, std::string name, std::string& error)
{
    return BuildSingleSpriteArtifact(meta,sourceWidth,sourceHeight,std::move(textureSubAssetKey),std::move(name),error,{});
}

std::optional<SpriteArtifact> BuildSingleSpriteArtifact(const AssetMeta& meta, uint32_t sourceWidth,
    uint32_t sourceHeight, std::string textureSubAssetKey, std::string name, std::string& error,std::span<const uint8_t> sourceRgba)
{
    try
    {
        SpriteArtifact sprite;
        const auto identity = meta.settings.find("SPRITE_ID");
        sprite.id = identity == meta.settings.end()
            ? NLS::Guid::NewDeterministic(meta.id.ToString() + ":sprite:single").ToString() : identity->second;
        sprite.name = std::move(name);
        sprite.textureAssetId = meta.id;
        sprite.textureSubAssetKey = std::move(textureSubAssetKey);
        sprite.sourceWidth = sprite.width = sourceWidth;
        sprite.sourceHeight = sprite.height = sourceHeight;
        sprite.pixelsPerUnit = Setting(meta, "SPRITE_PIXELS_PER_UNIT", 100);
        sprite.pivot = {Setting(meta, "SPRITE_PIVOT_X", 0.5f), Setting(meta, "SPRITE_PIVOT_Y", 0.5f)};
        sprite.border={BorderSetting(meta,"SPRITE_BORDER_LEFT"),BorderSetting(meta,"SPRITE_BORDER_BOTTOM"),
            BorderSetting(meta,"SPRITE_BORDER_RIGHT"),BorderSetting(meta,"SPRITE_BORDER_TOP")};
        if (!sprite.Validate(error)) return {};
        SpriteAlphaSettings settings;
        if(!ReadSingleSpriteAlphaSettings(meta,settings,error)||!BuildSpriteAlphaGeometry(sprite,settings,sourceRgba,error))return {};
        if(const auto found=meta.settings.find("SPRITE_PHYSICS_OUTLINE");found!=meta.settings.end())
        {
            const auto physics=DeserializeSpriteOutlineSettings(found->second,error);
            if(!physics||!BuildSpritePhysicsOutline(sprite,*physics,sourceRgba,error))return {};
        }
        return sprite;
    }
    catch (const std::exception& exception) { error = exception.what(); return {}; }
}

std::vector<uint8_t> SerializeSpriteArtifact(const SpriteArtifact& sprite)
{
    std::string error;
    if (!sprite.Validate(error)) return {};
    std::vector<uint8_t> out;
    const bool bordered=sprite.border!=std::array<uint32_t,4>{};
    const bool packaged = !sprite.textureFile.empty();
    const bool extended = packaged || sprite.trim.has_value() || sprite.hasTightMesh || sprite.hasPhysicsOutline;
    WriteU32(out, Magic);
    WriteU32(out, packaged ? PlayerSpriteVersion : sprite.hasPhysicsOutline ? SpriteArtifactPayloadVersion :
                                               extended                     ? 3 :
                                               bordered                     ? 2 :
                                                                              1);
    WriteString(out, sprite.id); WriteString(out, sprite.name);
    WriteString(out, packaged ? sprite.textureFile : sprite.textureAssetId.ToString());
    WriteString(out, sprite.textureSubAssetKey);
    for (auto value : {sprite.sourceWidth, sprite.sourceHeight, sprite.x, sprite.y, sprite.width, sprite.height}) WriteU32(out, value);
    for (auto value : {sprite.pivot[0], sprite.pivot[1], sprite.pixelsPerUnit}) WriteU32(out, std::bit_cast<uint32_t>(value));
    if(bordered || extended)for(auto value:sprite.border)WriteU32(out,value);
    if(extended)
    {
        WriteU32(out,(sprite.trim?1u:0u)|(sprite.hasTightMesh?2u:0u)|(sprite.hasPhysicsOutline?4u:0u));
        if(sprite.trim)for(auto value:*sprite.trim)WriteU32(out,value);
        if(sprite.hasTightMesh)
        {
            WriteU32(out,uint32_t(sprite.meshPatches.size()));
            for(const auto& rect:sprite.meshPatches)for(auto value:rect)WriteU32(out,value);
        }
        if(sprite.hasPhysicsOutline)
        {
            WriteU32(out,uint32_t(sprite.physicsPaths.size()));
            for(const auto& path:sprite.physicsPaths)
            {
                WriteU32(out,path.hole?1u:0u);WriteU32(out,uint32_t(path.points.size()));
                for(const auto& point:path.points)for(auto coordinate:point)WriteU32(out,std::bit_cast<uint32_t>(coordinate));
            }
        }
    }
    return out;
}

std::optional<SpriteArtifact> DeserializeSpriteArtifact(std::span<const uint8_t> bytes, std::string& error)
{
    error.clear();
    if (bytes.size() > MaxPayloadBytes) { error = "Sprite artifact exceeds size limit"; return {}; }
    try
    {
        Reader in {bytes};
        if(in.U32()!=Magic){error="Unsupported sprite artifact format";return {};}
        const auto version=in.U32();
        if (version < 1 || version > PlayerSpriteVersion)
        {
            error = "Unsupported sprite artifact version";
            return {};
        }
        SpriteArtifact sprite;
        sprite.id = in.String(); sprite.name = in.String();
        if (version == PlayerSpriteVersion)
            sprite.textureFile = in.String();
        else
        {
            const auto guid = NLS::Guid::TryParse(in.String());
            if (!guid)
            {
                error = "Invalid source texture GUID";
                return {};
            }
            sprite.textureAssetId = AssetId(*guid);
        }
        sprite.textureSubAssetKey = in.String();
        sprite.sourceWidth = in.U32(); sprite.sourceHeight = in.U32();
        sprite.x = in.U32(); sprite.y = in.U32(); sprite.width = in.U32(); sprite.height = in.U32();
        sprite.pivot = {std::bit_cast<float>(in.U32()), std::bit_cast<float>(in.U32())};
        sprite.pixelsPerUnit = std::bit_cast<float>(in.U32());
        if(version>=2)for(auto& value:sprite.border)value=in.U32();
        if(version>=3)
        {
            const auto flags=in.U32();
            if(flags&~(version>=4?7u:3u)){error="Unsupported Sprite geometry flags";return {};}
            if(flags&1u){sprite.trim.emplace();for(auto& value:*sprite.trim)value=in.U32();}
            sprite.hasTightMesh=(flags&2u)!=0;
            if(sprite.hasTightMesh)
            {
                const auto count=in.U32();
                if(count>MaxSpriteMeshPatches||uint64_t(count)*16>bytes.size()-in.cursor)
                {error="Invalid Sprite mesh patch count";return {};}
                sprite.meshPatches.resize(count);
                for(auto& rect:sprite.meshPatches)for(auto& value:rect)value=in.U32();
            }
            sprite.hasPhysicsOutline=(flags&4u)!=0;
            if(sprite.hasPhysicsOutline)
            {
                const auto count=in.U32();size_t points=0;
                if(count>MaxSpriteOutlinePaths){error="Invalid Sprite physics path count";return {};}
                for(uint32_t i=0;i<count;++i)
                {
                    const auto hole=in.U32(),size=in.U32();
                    if(hole>1||size<3||size>MaxSpriteOutlinePoints-points||uint64_t(size)*8>bytes.size()-in.cursor)
                    {error="Invalid Sprite physics path flags or point count";return {};}
                    SpriteOutlinePath path;path.hole=hole!=0;path.points.resize(size);points+=size;
                    for(auto& point:path.points)for(auto& coordinate:point)coordinate=std::bit_cast<float>(in.U32());
                    sprite.physicsPaths.push_back(std::move(path));
                }
            }
        }
        if (in.cursor != bytes.size()) { error = "Unexpected trailing sprite data"; return {}; }
        if (!sprite.Validate(error)) return {};
        return sprite;
    }
    catch (const std::exception& exception) { error = exception.what(); return {}; }
}

}
