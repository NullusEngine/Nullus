#include "CompositeGeometry2D.h"
#include "Geometry2DInternal.h"
#include <clipper/clipper.hpp>
#include <earcut-hpp/earcut.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <stdexcept>

namespace NLS::Physics
{
namespace
{
using namespace ClipperLib;
using Point=Maths::Vector2;
using EarPoint=std::array<double,2>;
auto Less(const IntPoint& a,const IntPoint& b) { return a.X!=b.X?a.X<b.X:a.Y<b.Y; }
void Canonical(Path& ring,bool positive)
{
    if(Orientation(ring)!=positive) std::reverse(ring.begin(),ring.end());
    std::rotate(ring.begin(),std::min_element(ring.begin(),ring.end(),Less),ring.end());
}
bool PathLess(const Path& a,const Path& b) { return std::lexicographical_compare(a.begin(),a.end(),b.begin(),b.end(),Less); }
double Turn(const IntPoint& a,const IntPoint& b,const IntPoint& c)
{ return double(b.X-a.X)*double(c.Y-a.Y)-double(b.Y-a.Y)*double(c.X-a.X); }
bool Touches(const Path& a,const Path& b)
{
    const auto on=[](const IntPoint& a,const IntPoint& b,const IntPoint& p)
    { return Turn(a,b,p)==0 && p.X>=(std::min)(a.X,b.X) && p.X<=(std::max)(a.X,b.X) && p.Y>=(std::min)(a.Y,b.Y) && p.Y<=(std::max)(a.Y,b.Y); };
    for(size_t i=0;i<a.size();++i) for(size_t j=0;j<b.size();++j)
    {
        const auto& p=a[i]; const auto& q=a[(i+1)%a.size()]; const auto& r=b[j]; const auto& s=b[(j+1)%b.size()];
        const auto u=Turn(p,q,r),v=Turn(p,q,s),w=Turn(r,s,p),x=Turn(r,s,q);
        if(((u>0 && v<0 || u<0 && v>0) && (w>0 && x<0 || w<0 && x>0)) || on(p,q,r) || on(p,q,s) || on(r,s,p) || on(r,s,q)) return true;
    }
    return false;
}
Path Ring(const std::vector<Point>& vertices,bool positive,std::string& error)
{
    if(vertices.size()<3 || vertices.size()>MaxPolygonVertices2D || !ValidContour2D(vertices,error))
        throw std::runtime_error(error.empty()?"Composite rings require 3..256 vertices.":error);
    Path ring; ring.reserve(vertices.size());
    for(const auto p:vertices) ring.emplace_back(std::llround(double(p.x)/CompositeGrid2D),std::llround(double(p.y)/CompositeGrid2D));
    if(std::abs(Area(ring))<1) throw std::runtime_error("Composite ring area is degenerate on the baking grid.");
    Canonical(ring,positive); return ring;
}
std::vector<Point> Points(const Path& ring)
{
    std::vector<Point> points; points.reserve(ring.size());
    for(const auto& p:ring) points.push_back({float(p.X*CompositeGrid2D),float(p.Y*CompositeGrid2D)});
    return points;
}
void AddRegion(const PolyNode& node,std::vector<std::vector<Point>>& pieces,std::string& error)
{
    auto outer=node.Contour; Canonical(outer,true); Paths holes;
    for(const auto* child:node.Childs) { auto ring=child->Contour; Canonical(ring,false); holes.push_back(std::move(ring)); }
    std::sort(holes.begin(),holes.end(),PathLess);
    const auto vertices=Points(outer);
    if(holes.empty() && vertices.size()<=MaxPolygonVertices2D)
    {
        std::vector<PhysicsShapeDescription2D> decomposed;
        if(!BuildPolygon2D(vertices,{},decomposed,error)) throw std::runtime_error(error);
        for(auto& part:decomposed) pieces.push_back(std::move(part.geometry.vertices));
        return;
    }
    std::vector<std::vector<EarPoint>> rings; std::vector<Point> flat; double expected=0;
    const auto append=[&](const Path& ring,bool hole)
    {
        const auto points=Points(ring);
        if(points.size()<3 || !ValidContour2D(points,error)) throw std::runtime_error("Composite result contains a short edge or invalid contour: "+error);
        std::vector<EarPoint> converted; converted.reserve(points.size());
        for(const auto p:points) converted.push_back({p.x,p.y});
        rings.push_back(std::move(converted)); flat.insert(flat.end(),points.begin(),points.end());
        expected+=(hole?-1:1)*std::abs(Area(ring))*CompositeGrid2D*CompositeGrid2D;
    };
    append(outer,false); for(const auto& hole:holes) append(hole,true);
    if(flat.size()>2048) throw std::runtime_error("Composite connected region exceeds 2048 output vertices.");
    const auto indices=mapbox::earcut<uint32_t>(rings);
    if(indices.empty() || indices.size()%3) throw std::runtime_error("Composite triangulation failed.");
    double actual=0; std::vector<std::vector<Point>> triangles; triangles.reserve(indices.size()/3);
    for(size_t i=0;i<indices.size();i+=3)
    {
        if(indices[i]>=flat.size() || indices[i+1]>=flat.size() || indices[i+2]>=flat.size()) throw std::runtime_error("Composite triangulation returned an invalid index.");
        std::vector<Point> triangle{flat[indices[i]],flat[indices[i+1]],flat[indices[i+2]]};
        const auto a=triangle[0],b=triangle[1],c=triangle[2]; const double area=(double(b.x)-a.x)*(double(c.y)-a.y)-(double(b.y)-a.y)*(double(c.x)-a.x);
        actual+=std::abs(area)*0.5; if(area<0) std::swap(triangle[1],triangle[2]);
        // Validate again after float conversion, before any backend geometry call.
        if(!ConvexPiece2D(triangle)) throw std::runtime_error("Composite produces a sliver below native hull tolerance.");
        triangles.push_back(std::move(triangle));
    }
    if(std::abs(actual-expected)>(std::max)(1e-6,expected*1e-5)) throw std::runtime_error("Composite triangulation did not preserve the region area.");
    MergeConvexPieces2D(triangles);
    for(auto& triangle:triangles) pieces.push_back(std::move(triangle));
}
}
bool BuildComposite2D(std::span<const CompositePolygon2D> polygons,const ShapeSettings2D& settings,
    std::vector<PhysicsShapeDescription2D>& output,std::string& error,size_t maximumShapes)
{
    try
    {
        error.clear();
        if(!maximumShapes || maximumShapes>MaxCompositeOutputShapes2D) throw std::runtime_error("Invalid Composite output capacity (1..4096).");
        size_t count=0; for(const auto& polygon:polygons) { count+=polygon.outer.size(); for(const auto& hole:polygon.holes) count+=hole.size(); }
        if(count>MaxCompositeInputVertices2D) throw std::runtime_error("Composite input exceeds 16384 vertices.");
        Paths paths;
        for(const auto& polygon:polygons)
        {
            auto outer=Ring(polygon.outer,true,error); Paths holes;
            for(const auto& contour:polygon.holes)
            {
                auto hole=Ring(contour,false,error);
                for(const auto& p:hole) if(PointInPolygon(p,outer)!=1) throw std::runtime_error("Composite hole must be strictly inside its outer ring.");
                if(Touches(outer,hole)) throw std::runtime_error("Composite hole touches or crosses its outer ring.");
                for(const auto& other:holes)
                    if(Touches(other,hole) || PointInPolygon(hole.front(),other)!=0 || PointInPolygon(other.front(),hole)!=0)
                        throw std::runtime_error("Composite holes must be disjoint and cannot touch or nest.");
                holes.push_back(std::move(hole));
            }
            paths.push_back(std::move(outer)); for(auto& hole:holes) paths.push_back(std::move(hole));
        }
        std::sort(paths.begin(),paths.end(),PathLess);
        Clipper clipper(ioStrictlySimple); PolyTree tree;
        if(!paths.empty() && (!clipper.AddPaths(paths,ptSubject,true) || !clipper.Execute(ctUnion,tree,pftNonZero,pftNonZero)))
            throw std::runtime_error("Composite polygon union failed.");
        std::vector<std::vector<Point>> pieces;
        std::function<void(const PolyNode&)> visit=[&](const PolyNode& parent)
        {
            std::vector<const PolyNode*> nodes(parent.Childs.begin(),parent.Childs.end());
            std::sort(nodes.begin(),nodes.end(),[](const auto* a,const auto* b){auto x=a->Contour,y=b->Contour; Canonical(x,true); Canonical(y,true); return PathLess(x,y);});
            for(const auto* node:nodes) { if(!node->IsHole()) AddRegion(*node,pieces,error); visit(*node); }
        };
        visit(tree);
        if(pieces.size()>maximumShapes) throw std::runtime_error("Composite output exceeds its shape capacity.");
        // Stable order and start point make IDs independent of caller ring order.
        const auto less=[](Point a,Point b){return a.x!=b.x?a.x<b.x:a.y<b.y;};
        for(auto& piece:pieces) std::rotate(piece.begin(),std::min_element(piece.begin(),piece.end(),less),piece.end());
        std::sort(pieces.begin(),pieces.end(),[&](const auto& a,const auto& b){return std::lexicographical_compare(a.begin(),a.end(),b.begin(),b.end(),less);});
        std::vector<PhysicsShapeDescription2D> result; result.reserve(pieces.size());
        for(auto& piece:pieces)
        {
            PhysicsShapeDescription2D part; part.settings=settings; part.settings.subShapeId=uint32_t(result.size()+1);
            part.geometry.type=CollisionGeometryType2D::ConvexPolygon; part.geometry.vertices=std::move(piece); result.push_back(std::move(part));
        }
        output=std::move(result); error.clear(); return true;
    }
    catch(const std::exception& exception) { error=exception.what(); return false; }
}
}
