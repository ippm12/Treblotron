#include "map.hpp"
#include "dart/dart_board_geometry.hpp"
#include <algorithm>
#include <cmath>
#include <numbers>
#include <random>

namespace Territory
{
Point polar(double degrees, double radius)
{
    const double a = degrees * std::numbers::pi / 180;
    return {radius*std::cos(a),radius*std::sin(a)};
}

namespace
{
void findGains(Impact& hit,const std::vector<Cell>& before,const std::vector<Cell>& after);

// Give each side an equal share of the stars. Spread the chosen sites
// around the ring even when a side has multiple opening flags.
void addStars(Map& map,int sides,const Rules& rules,uint32_t seed)
{
    const bool random=rules.bonus==Bonus::Random;
    std::mt19937 rng(seed);
    const int n=int(map.flags.size());
    const double step=360./n;
    const int count=starCount(sides);
    const int first=random ? int(rng()%n) : 0;
    std::array<bool,maxSides> used{};
    for(int i=0;i<count;++i)
    {
        const int ideal=first+i*n/count;
        int site=ideal;
        if(sides>2)
        {
            // Stay well inside the nearest unused side's cell.
            for(int k=0;used[site%sides];++k)
                site=(ideal+n+(k%2 ? -1 : 1)*(1+k/2))%n;
            used[site%sides]=true;
        }
        double angle=-90+step*site;
        if(sides==2)
        {
            // Opposite pairs. Avoid the four bisectors with two starting flags.
            angle=45+90*i+(rules.starts==2 ? 22.5 : 0)+first*step;
        }
        else angle+=step*.2;
        double radius=.82;
        if(random)
        {
            const double limit=sides==2 ? 10. : std::min(.32*step,(step-14.)*.5);
            angle=(sides==2 ? angle : -90+site*step)+std::uniform_real_distribution<>(-limit,limit)(rng);
            // Leave room between the marker, the opening flags and the bull.
            radius=(rng()%2 ? .81 : .31)+std::uniform_real_distribution<>(0,.09)(rng);
            const auto candidate=polar(angle,radius);
            if(radius<.5 && std::any_of(map.objectives.begin(),map.objectives.end(),
                    [&](const auto& obj){ return (candidate-obj.p).squared()<.035; }))
                radius+=.5;
        }
        map.objectives.push_back({polar(angle,radius),5});
    }
}
}

void Map::reset(int sides, const Rules& rules, uint32_t seed)
{
    flags.clear();
    objectives.clear();
    constexpr double triple = (DartBoardGeometry::RADIUS_OUTER_SINGLE_INNER+
                               DartBoardGeometry::RADIUS_TRIPLE_INNER)/2;
    const int n = sides * rules.starts;
    for(int i=0;i<n;++i) flags.push_back({polar(-90+360.*i/n,triple),i%sides});
    if(rules.bonus!=Bonus::Off) objectives.push_back({{},10});
    if(rules.bonus==Bonus::Ring || rules.bonus==Bonus::Random) addStars(*this,sides,rules,seed);
    measure();
}

Impact Map::strike(int side, double degrees, double radius, const Rules& rules)
{
    Impact hit{{},side};
    if(!std::isfinite(degrees) || !(radius>=0 && radius<=1))
    {
        hit.miss = true;
        return hit;
    }
    hit.p = polar(degrees,radius);
    const double reach = rules.blastMM/boardMM;
    std::erase_if(flags,[&](const Flag& f){
        if((f.p-hit.p).squared() > reach*reach+1e-10) return false;
        if(side==f.side)
        {
            if(!rules.friendlyFire) return false;
            ++hit.friendly;
        }
        hit.fallen.push_back(f);
        ++hit.removed;
        return true;
    });
    // A blast always consumes the incoming flag. When allies are immune,
    // avoid duplicate sites if the dart hits a friendly flag dead centre.
    if(!hit.removed && std::none_of(flags.begin(),flags.end(),[&](const Flag& f){
        return (f.p-hit.p).squared()<1e-14;
    })) flags.push_back({hit.p,side});
    auto before=std::move(cells);
    const auto previous=objectives;
    measure();
    for(size_t i=0;i<objectives.size();++i)
        if(previous[i].owner!=objectives[i].owner) hit.changedStars.push_back(int(i));
    findGains(hit,before,cells);
    return hit;
}

namespace
{
// Clip a convex cell against the perpendicular bisector of two sites.
// The rendered polygon and the scoring polygon use the same boundary.
void clip(std::vector<Point>& polygon, std::vector<Point>& buffer, Point normal, double offset)
{
    buffer.clear();
    Point a = polygon.back();
    double da = a.dot(normal)-offset;
    for(const auto b : polygon)
    {
        const double db = b.dot(normal)-offset;
        if((da<=0)!=(db<=0)) buffer.push_back(a+(b-a)*(da/(da-db)));
        if(db<=0) buffer.push_back(b);
        a=b;
        da=db;
    }
    polygon.swap(buffer);
}

double area(const std::vector<Point>& poly)
{
    if(poly.empty()) return 0;
    double sum = 0;
    auto a = poly.back();
    for(auto b : poly)
    {
        sum += a.x*b.y-a.y*b.x;
        a=b;
    }
    return .5*std::abs(sum);
}

// Adding a site can only transfer land into its new cell. Removing
// sites can only transfer land out of their former cells. Intersect just
// these cells to flash the exact patches which have changed hands.
void findGains(Impact& hit,const std::vector<Cell>& before,const std::vector<Cell>& after)
{
    std::vector<Point> overlap,buffer;
    for(const auto& current:after)
    {
        if(!hit.removed && (current.site-hit.p).squared()>1e-14) continue;
        if(before.empty()) { hit.gains.push_back(current); continue; }
        for(const auto& old:before)
        {
            if(old.side==current.side) continue;
            if(hit.removed && std::none_of(hit.fallen.begin(),hit.fallen.end(),
                [&](auto f){return (old.site-f.p).squared()<1e-14;})) continue;
            overlap=current.polygon;
            auto a=old.polygon.back();
            for(auto b:old.polygon)
            {
                const Point normal{b.y-a.y,a.x-b.x};
                clip(overlap,buffer,normal,a.dot(normal));
                if(overlap.empty()) break;
                a=b;
            }
            if(area(overlap)>1e-10) hit.gains.push_back({current.side,overlap,current.site});
        }
    }
}

int owner(const std::vector<Flag>& flags, Point p)
{
    // A bonus is a permanent sample point, never a Voronoi site or blast target.
    double best = INFINITY;
    for(const auto& flag : flags) best=std::min(best,(flag.p-p).squared());
    int side = -1;
    for(const auto& flag : flags)
    {
        if((flag.p-p).squared() > best+1e-8) continue;
        if(side>=0 && flag.side!=side) return -1;
        side = flag.side;
    }
    return side;
}
}

void Map::measure()
{
    // One edge per degree. The sampling is symmetric for every opening
    // formation. Normalize by this same area so an occupied board pays 100.
    static const auto board = []{
        std::vector<Point> disk;
        for(int i=0;i<360;++i) disk.push_back(polar(i,1));
        return disk;
    }();
    static const double scale = 100/area(board);
    scores = {};
    cells.clear();
    cells.reserve(flags.size());
    std::vector<Point> buffer, poly;
    for(const auto& flag : flags)
    {
        poly = board;
        for(const auto& other : flags)
        {
            if(&flag==&other) continue;
            const Point normal=other.p-flag.p;
            clip(poly,buffer,normal,(other.p+flag.p).dot(normal)*.5);
            if(poly.empty()) break;
        }
        auto& score = scores[flag.side];
        score.area += area(poly)*scale;
        ++score.flags;
        if(!poly.empty()) cells.push_back({flag.side,poly,flag.p});
    }
    for(auto& bonus : objectives)
    {
        bonus.owner = owner(flags,bonus.p);
        if(bonus.owner>=0) scores[bonus.owner].bonus += bonus.points;
    }
}
}
