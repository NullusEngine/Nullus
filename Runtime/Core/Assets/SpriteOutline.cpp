#include "SpriteOutline.h"
#include "SpriteArtifact.h"

#include <Json/json.hpp>
#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <numeric>

namespace NLS::Core
{
namespace
{
constexpr size_t MaxOutlineMetadataBytes=512*1024;
constexpr size_t MaxBoundaryEdges=262144;
constexpr size_t MaxIntersectionChecks=4*1024*1024;
constexpr double Epsilon=1e-7;
double Cross(const SpriteOutlinePoint& a,const SpriteOutlinePoint& b,const SpriteOutlinePoint& c)
{return (double(b[0])-a[0])*(double(c[1])-a[1])-(double(b[1])-a[1])*(double(c[0])-a[0]);}
bool OnSegment(const SpriteOutlinePoint& p,const SpriteOutlinePoint& a,const SpriteOutlinePoint& b)
{
    return std::abs(Cross(a,b,p))<=Epsilon&&p[0]>=std::min(a[0],b[0])-Epsilon&&p[0]<=std::max(a[0],b[0])+Epsilon&&
        p[1]>=std::min(a[1],b[1])-Epsilon&&p[1]<=std::max(a[1],b[1])+Epsilon;
}
int Contains(std::span<const SpriteOutlinePoint> ring,const SpriteOutlinePoint& p)
{
    bool inside=false;
    for(size_t i=0,j=ring.size()-1;i<ring.size();j=i++)
    {
        const auto& a=ring[j];const auto& b=ring[i];
        if(OnSegment(p,a,b))return 2;
        if((a[1]>p[1])!=(b[1]>p[1])&&p[0]<(double(b[0])-a[0])*(double(p[1])-a[1])/(double(b[1])-a[1])+a[0])inside=!inside;
    }
    return inside?1:0;
}
bool Intersects(const SpriteOutlinePoint& a,const SpriteOutlinePoint& b,const SpriteOutlinePoint& c,const SpriteOutlinePoint& d)
{
    const auto abC=Cross(a,b,c),abD=Cross(a,b,d),cdA=Cross(c,d,a),cdB=Cross(c,d,b);
    return ((abC>Epsilon&&abD<-Epsilon)||(abC<-Epsilon&&abD>Epsilon))&&
        ((cdA>Epsilon&&cdB<-Epsilon)||(cdA<-Epsilon&&cdB>Epsilon));
}
bool SharedEndpointOnly(const SpriteOutlinePoint& a,const SpriteOutlinePoint& b,const SpriteOutlinePoint& c,const SpriteOutlinePoint& d)
{
    // Corner-touching four-connected islands are distinct paths. An endpoint
    // meeting an edge is also allowed when their interiors remain disjoint.
    if(std::abs(Cross(a,b,c))>Epsilon||std::abs(Cross(a,b,d))>Epsilon)return true;
    const size_t axis=std::abs(double(b[0])-a[0])>=std::abs(double(b[1])-a[1])?0:1;
    return std::min(std::max(a[axis],b[axis]),std::max(c[axis],d[axis]))-
        std::max(std::min(a[axis],b[axis]),std::min(c[axis],d[axis]))<=Epsilon;
}
}

double SpriteOutlineSignedArea(std::span<const SpriteOutlinePoint> points)
{
    if(points.empty())return 0;
    double area=0;
    for(size_t i=0,j=points.size()-1;i<points.size();j=i++)
        area+=double(points[j][0])*points[i][1]-double(points[i][0])*points[j][1];
    return area*.5;
}

bool BuildSpritePhysicsOutline(SpriteArtifact& sprite,const SpriteOutlineSettings& settings,
    std::span<const uint8_t> sourceRgba,std::string& error)
{
    if(!sprite.Validate(error))return false;
    if(!ValidateSpriteOutlineSettings(settings,sprite.width,sprite.height,error))return false;
    auto paths=settings.paths;
    if(settings.mode==SpriteOutlineMode::Alpha)
    {
        auto generated=GenerateSpriteOutlinePaths(sourceRgba,sprite.sourceWidth,sprite.sourceHeight,
            sprite.x,sprite.y,sprite.width,sprite.height,settings.threshold,error);
        if(!generated)return false;
        paths=std::move(*generated);
    }
    sprite.hasPhysicsOutline=settings.mode!=SpriteOutlineMode::Disabled;
    sprite.physicsPaths=std::move(paths);return true;
}

bool ValidateSpriteOutlinePaths(std::span<const SpriteOutlinePath> paths,uint32_t width,uint32_t height,std::string& error)
{
    error.clear();size_t total=0;
    if(paths.size()>MaxSpriteOutlinePaths){error="Sprite physics outline exceeds 1,024 paths";return false;}
    struct Edge {SpriteOutlinePoint a,b;size_t path,index;float left,right,bottom,top;};
    std::vector<Edge> edges;std::vector<double> areas;
    for(size_t path=0;path<paths.size();++path)
    {
        const auto& points=paths[path].points;
        if(points.size()<3||points.size()>MaxSpriteOutlinePoints-total)
        {error="Sprite physics paths need at least three points and at most 8,192 points in total";return false;}
        total+=points.size();
        for(size_t i=0;i<points.size();++i)
        {
            const auto& a=points[i];const auto& b=points[(i+1)%points.size()];
            if(!std::isfinite(a[0])||!std::isfinite(a[1])||a[0]<0||a[1]<0||double(a[0])>width||double(a[1])>height)
            {error="Sprite physics points must be finite and inside the original rectangle";return false;}
            if(std::hypot(double(b[0])-a[0],double(b[1])-a[1])<.0001)
            {error="Sprite physics outline contains a repeated point or a zero-length edge";return false;}
            edges.push_back({a,b,path,i,std::min(a[0],b[0]),std::max(a[0],b[0]),std::min(a[1],b[1]),std::max(a[1],b[1])});
        }
        const auto area=std::abs(SpriteOutlineSignedArea(points));
        if(area<=Epsilon){error="Sprite physics outline has zero area";return false;}
        areas.push_back(area);
    }
    std::sort(edges.begin(),edges.end(),[](const auto& a,const auto& b){return a.left<b.left;});
    size_t checks=0;
    for(size_t i=0;i<edges.size();++i)for(size_t j=i+1;j<edges.size()&&edges[j].left<=edges[i].right;++j)
    {
        const auto& a=edges[i];const auto& b=edges[j];
        if(a.top<b.bottom||b.top<a.bottom)continue;
        if(++checks>MaxIntersectionChecks){error="Sprite physics outline is too complex to validate; simplify its paths";return false;}
        const bool adjacent=a.path==b.path&&((a.index+1)%paths[a.path].points.size()==b.index||(b.index+1)%paths[a.path].points.size()==a.index);
        const bool touching=OnSegment(a.a,b.a,b.b)||OnSegment(a.b,b.a,b.b)||OnSegment(b.a,a.a,a.b)||OnSegment(b.b,a.a,a.b);
        if(Intersects(a.a,a.b,b.a,b.b)||
            (touching&&(!SharedEndpointOnly(a.a,a.b,b.a,b.b)||(!adjacent&&(a.path==b.path||paths[a.path].hole||paths[b.path].hole)))))
        {error="Sprite physics outlines intersect, overlap, or contain a touching hole";return false;}
    }
    for(size_t i=0;i<paths.size();++i)
    {
        size_t parent=paths.size();double parentArea=std::numeric_limits<double>::infinity();
        for(size_t j=0;j<paths.size();++j)if(i!=j&&areas[j]>=areas[i])
        {
            bool inside=false,outside=false;
            for(const auto& p:paths[i].points)
            {const auto result=Contains(paths[j].points,p);inside|=result==1;outside|=result==0;}
            if(inside&&outside){error="Sprite physics paths have overlapping interiors";return false;}
            if(inside&&areas[j]<parentArea){parent=j;parentArea=areas[j];}
        }
        if((parent==paths.size()&&paths[i].hole)||(parent!=paths.size()&&paths[i].hole==paths[parent].hole))
        {error="Sprite physics holes must be inside an outer path; nested paths must alternate outer and hole";return false;}
    }
    return true;
}

bool ValidateSpriteOutlineSettings(const SpriteOutlineSettings& settings,uint32_t width,uint32_t height,std::string& error)
{
    if(settings.mode>SpriteOutlineMode::Custom){error="Unsupported Sprite physics outline mode";return false;}
    if(settings.mode!=SpriteOutlineMode::Custom&&!settings.paths.empty())
    {error="Only Custom Sprite physics outlines may store manual paths";return false;}
    return ValidateSpriteOutlinePaths(settings.paths,width,height,error);
}

std::optional<std::vector<SpriteOutlinePath>> GenerateSpriteOutlinePaths(std::span<const uint8_t> rgba,
    uint32_t sourceWidth,uint32_t sourceHeight,uint32_t x,uint32_t y,uint32_t width,uint32_t height,uint8_t threshold,std::string& error)
{
    error.clear();const auto pixels=uint64_t(sourceWidth)*sourceHeight;
    if(!width||!height||x>sourceWidth||y>sourceHeight||width>sourceWidth-x||height>sourceHeight-y||
        pixels>64ull*1024*1024||rgba.size()!=pixels*4)
    {error="Sprite physics generation requires a valid rectangle and complete original RGBA image (at most 64 million pixels)";return {};}
    using Key=uint64_t;
    const auto key=[](uint32_t a,uint32_t b){return (uint64_t(b)<<32)|a;};
    const auto point=[](Key p){return SpriteOutlinePoint{float(uint32_t(p)),float(uint32_t(p>>32))};};
    struct Boundary {Key from,to;uint8_t direction;bool visited=false;};
    std::vector<Boundary> edges;
    std::map<Key,std::vector<size_t>> outgoing;
    const auto opaque=[&](uint32_t a,uint32_t b){return rgba[(size_t(y+b)*sourceWidth+x+a)*4+3]>threshold;};
    const auto add=[&](uint32_t ax,uint32_t ay,uint32_t bx,uint32_t by,uint8_t direction)
    {
        if(edges.size()==MaxBoundaryEdges)return false;
        outgoing[key(ax,ay)].push_back(edges.size());edges.push_back({key(ax,ay),key(bx,by),direction});return true;
    };
    for(uint32_t row=0;row<height;++row)for(uint32_t col=0;col<width;++col)if(opaque(col,row))
    {
        bool ok=true;
        if(!row||!opaque(col,row-1))ok=add(col,row,col+1,row,0);
        if(ok&&(col+1==width||!opaque(col+1,row)))ok=add(col+1,row,col+1,row+1,1);
        if(ok&&(row+1==height||!opaque(col,row+1)))ok=add(col+1,row+1,col,row+1,2);
        if(ok&&(!col||!opaque(col-1,row)))ok=add(col,row+1,col,row,3);
        if(!ok){error="Sprite alpha boundary exceeds 262,144 edges; simplify the source alpha or use Custom paths";return {};}
    }
    std::vector<SpriteOutlinePath> result;size_t total=0;
    for(size_t seed=0;seed<edges.size();++seed)if(!edges[seed].visited)
    {
        SpriteOutlinePath path;size_t current=seed;const auto start=edges[seed].from;
        for(size_t traversed=0;traversed<=edges.size();++traversed)
        {
            auto& edge=edges[current];
            if(edge.visited){error="Sprite alpha boundary is not a closed contour";return {};}
            edge.visited=true;path.points.push_back(point(edge.from));
            if(edge.to==start)break;
            size_t next=edges.size();int best=5;
            // At diagonal pixel contacts, turn right to preserve four-connected
            // islands rather than crossing through the shared corner.
            for(const auto candidate:outgoing[edge.to])if(!edges[candidate].visited)
            {
                const auto turn=(edges[candidate].direction+4-edge.direction)%4;
                const int rank=turn==1?0:turn==0?1:turn==3?2:3;
                if(rank<best){best=rank;next=candidate;}
            }
            if(next==edges.size()){error="Sprite alpha boundary is open";return {};}
            current=next;
        }
        std::vector<SpriteOutlinePoint> simplified;
        for(size_t i=0;i<path.points.size();++i)
            if(std::abs(Cross(path.points[(i+path.points.size()-1)%path.points.size()],path.points[i],path.points[(i+1)%path.points.size()]))>Epsilon)
                simplified.push_back(path.points[i]);
        path.points=std::move(simplified);path.hole=SpriteOutlineSignedArea(path.points)<0;
        if(path.points.size()>MaxSpriteOutlinePoints-total||result.size()==MaxSpriteOutlinePaths)
        {error="Sprite physics outline exceeds 1,024 paths or 8,192 points; simplify the alpha or use Custom paths";return {};}
        total+=path.points.size();result.push_back(std::move(path));
    }
    if(!ValidateSpriteOutlinePaths(result,width,height,error))return {};
    return result;
}

std::string SerializeSpriteOutlineSettings(const SpriteOutlineSettings& settings,std::string& error)
{
    if(!ValidateSpriteOutlineSettings(settings,UINT32_MAX,UINT32_MAX,error))return {};
    auto paths=nlohmann::json::array();
    for(const auto& path:settings.paths)paths.push_back({{"hole",path.hole},{"points",path.points}});
    auto text=nlohmann::json{{"version",1},{"mode",uint32_t(settings.mode)},{"threshold",settings.threshold},{"paths",paths}}.dump();
    if(text.size()>MaxOutlineMetadataBytes){error="Sprite physics metadata exceeds 512 KiB";return {};}
    return text;
}

std::optional<SpriteOutlineSettings> DeserializeSpriteOutlineSettings(std::string_view text,std::string& error)
{
    error.clear();if(text.size()>MaxOutlineMetadataBytes){error="Sprite physics metadata exceeds 512 KiB";return {};}
    const auto data=nlohmann::json::parse(text.begin(),text.end(),nullptr,false);
    const auto integer=[&](const char* name,uint32_t maximum)
    {return data.contains(name)&&data[name].is_number_unsigned()&&data[name].get<uint64_t>()<=maximum;};
    if(!data.is_object()||!integer("version",1)||data["version"]!=1||!integer("mode",2)||!integer("threshold",255)||
        !data.contains("paths")||!data["paths"].is_array()||data["paths"].size()>MaxSpriteOutlinePaths)
    {error="Invalid Sprite physics settings or unsupported version";return {};}
    SpriteOutlineSettings settings;settings.mode=SpriteOutlineMode(data["mode"].get<uint32_t>());settings.threshold=data["threshold"].get<uint8_t>();
    size_t total=0;
    for(const auto& value:data["paths"])
    {
        if(!value.is_object()||!value.contains("hole")||!value["hole"].is_boolean()||!value.contains("points")||!value["points"].is_array()||
            value["points"].size()>MaxSpriteOutlinePoints-total)
        {error="Invalid Sprite physics path or point count";return {};}
        SpriteOutlinePath path;path.hole=value["hole"].get<bool>();
        for(const auto& p:value["points"])
        {
            if(!p.is_array()||p.size()!=2||!p[0].is_number()||!p[1].is_number())
            {error="Sprite physics points require two finite coordinates";return {};}
            path.points.push_back({p[0].get<float>(),p[1].get<float>()});
        }
        total+=path.points.size();settings.paths.push_back(std::move(path));
    }
    if(!ValidateSpriteOutlineSettings(settings,UINT32_MAX,UINT32_MAX,error))return {};
    return settings;
}
}
