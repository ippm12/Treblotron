#include "territory.hpp"
#include "game_lib/ui.hpp"
#include "game_lib/high_scores.hpp"
#include "game_lib/components/render_cached_texture.hpp"
#include "dart/dart_board_geometry.hpp"
#include <SDL3/SDL.h>
#include <algorithm>
#include <cmath>

namespace Territory
{
namespace
{
using namespace Palette;
using UI::Align;
using std::to_string;
namespace Board = DartBoardGeometry;
constexpr Color colors[] = {TEAM0,TEAM1,MARKER,{86,223,241},{255,148,207},{206,217,145}};
constexpr Point center{960,450};
constexpr double R = 373;
constexpr int beds[] = {20,1,18,4,13,6,10,15,2,17,3,19,7,16,8,11,14,9,12,5};
std::string score(int value)
{
    return HighScores::formatValue(HighScores::Metric::TerritoryPoints,value);
}

class Art final : public RenderObject
{
    std::vector<SDL_Vertex> vertices;
    void vertex(Point p,Color c,float opacity)
    {
        vertices.push_back({{float(p.x),float(p.y)},{c.r/255.f,c.g/255.f,c.b/255.f,opacity},{}});
    }
public:
    explicit Art(uint32_t z=24) { m_x=m_y=0; m_z=z; vertices.reserve(2400); }
    void tri(Point a,Point b,Point c,Color color,float alpha=1)
    {
        vertex(a,color,alpha); vertex(b,color,alpha); vertex(c,color,alpha);
    }
    // Split a convex boundary in halves. A fan of long, thin triangles
    // repeatedly scans the same pixels on the software renderer.
    void polygon(const std::vector<Point>& p,Point origin,double radius,Color color,
                 float alpha,size_t first,size_t last)
    {
        if(last<=first+1) return;
        const size_t mid=(first+last)/2;
        tri(origin+p[first]*radius,origin+p[mid]*radius,origin+p[last]*radius,color,alpha);
        polygon(p,origin,radius,color,alpha,first,mid);
        polygon(p,origin,radius,color,alpha,mid,last);
    }
    void line(Point a,Point b,double width,Color color,float alpha=1)
    {
        const auto v=b-a;
        const auto d=Point{-v.y,v.x}*(width*.5/std::max(.01,std::sqrt(v.squared())));
        tri(a-d,a+d,b+d,color,alpha);
        tri(a-d,b+d,b-d,color,alpha);
    }
    void ring(Point p,double r,Color color,float alpha=1,double stroke=0)
    {
        static const auto circle=[]{
            std::array<Point,181> result;
            for(int i=0;i<=180;++i) result[i]=polar(i*2,1);
            return result;
        }();
        const int stride = r>120 ? 1 : r>30 ? 5 : 10;
        for(int i=0;i<180;i+=stride)
        {
            const Point a=circle[i], b=circle[i+stride];
            if(stroke<=0 || stroke>=r) tri(p,p+a*r,p+b*r,color,alpha);
            else
            {
                const double inner=r-stroke;
                tri(p+a*r,p+b*r,p+b*inner,color,alpha);
                tri(p+a*r,p+b*inner,p+a*inner,color,alpha);
            }
        }
    }
    void flag(Point p,Color c,double scale,double wave)
    {
        ring(p,10*scale,BG);
        ring(p,7*scale,c);
        ring(p,3*scale,TEXT);
        const auto top=p-Point{0,40}*scale;
        line(p,top,6*scale,BG);
        line(p,top,2.5*scale,WHITE);
        const auto tip=top+Point{30,9+wave*3}*scale;
        tri(top,top+Point{0,25}*scale,tip+Point{4,0}*scale,BG);
        tri(top+Point{1,2}*scale,top+Point{1,21}*scale,tip,c);
        line(top+Point{2,2}*scale,tip,1.6*scale,WHITE,.75f);
    }
    void star(Point p,int owner,double size)
    {
        ring(p,size+7,BG);
        ring(p,size+5,owner<0 ? TEXT_DIM : colors[owner],1,4);
        for(int i=0;i<10;++i)
            tri(p,p+polar(-90+36*i,i%2 ? size*.46 : size),
                p+polar(-54+36*i,i%2 ? size : size*.46),WARNING);
    }
    Status render(FrameID frame) const override
    {
        auto* renderer=getFrameRenderer(frame);
        SDL_BlendMode old;
        if(!SDL_GetRenderDrawBlendMode(renderer,&old)) return STATUS_ERROR_LIB_CALL;
        SDL_SetRenderDrawBlendMode(renderer,SDL_BLENDMODE_BLEND);
        const bool ok=SDL_RenderGeometry(renderer,nullptr,vertices.data(),int(vertices.size()),nullptr,0);
        SDL_SetRenderDrawBlendMode(renderer,old);
        return ok ? STATUS_OK : STATUS_ERROR_LIB_CALL;
    }
};

void terrain(Art& art,const Map& map,Point origin,double radius)
{
    art.ring(origin,radius+6,LINE);
    art.ring(origin,radius,BG_PANEL);
    for(const auto& cell:map.cells)
    {
        const auto c=colors[cell.side];
        const Color fill{uint8_t(c.r*.50+7),uint8_t(c.g*.50+15),uint8_t(c.b*.50+20)};
        const auto& p=cell.polygon;
        art.polygon(p,origin,radius,fill,1,0,p.size()-1);
    }
    for(int i=0;i<20;++i)
    {
        const auto a=polar(18*i-99,radius),b=polar(18*i-81,radius);
        if(i%2) art.tri(origin,origin+a,origin+b,BG,.14f);
        art.line(origin+a*Board::RADIUS_INNER_SINGLE_INNER,origin+a,1.6,WHITE,.24f);
    }
    for(const double r:{Board::RADIUS_OUTER_SINGLE_INNER,Board::RADIUS_DOUBLE_OUTER})
    {
        const double width=radius*(r==1 ? 1-Board::RADIUS_DOUBLE_INNER : r-Board::RADIUS_TRIPLE_INNER);
        art.ring(origin,radius*r,BG,.33f,width);
        art.ring(origin,radius*r,WHITE,.48f,1.5);
        art.ring(origin,radius*r-width,WHITE,.42f,1.5);
    }
    art.ring(origin,radius*Board::RADIUS_INNER_SINGLE_INNER,WHITE,.6f,2);
    art.ring(origin,radius*Board::RADIUS_OUTER_BULL_INNER,WHITE,.65f,2);
    for(const auto& cell:map.cells)
    {
        auto a=cell.polygon.back();
        for(auto b:cell.polygon)
        {
            if((a-b).squared()>.00032 || a.squared()<.99999 || b.squared()<.99999)
                art.line(origin+a*radius,origin+b*radius,2.2,WHITE,.49f);
            a=b;
        }
    }
}

constexpr int extent=431;
void drawBoard(Art& art,const Map& map,Point origin,const Rules& rules,int active)
{
    terrain(art,map,origin,R);
    const double scale=std::min(1.,std::sqrt(36./std::max<size_t>(1,map.flags.size())));
    for(const auto& flag:map.flags)
    {
        const auto p=origin+flag.p*R;
        if(rules.friendlyFire || flag.side!=active)
            art.ring(p,R*rules.blastMM/boardMM,WHITE,.55f,2);
        art.flag(p,colors[flag.side],scale,0);
    }
    for(const auto& obj:map.objectives) art.star(origin+obj.p*R,obj.owner,obj.points==10 ? 16 : 12);
}

std::shared_ptr<SDL_Texture> bake(FrameID frame,const Map& map,const Rules& rules,int active)
{
    auto* renderer=getFrameRenderer(frame);
    auto* previous=SDL_GetRenderTarget(renderer);
    std::shared_ptr<SDL_Texture> texture(SDL_CreateTexture(renderer,SDL_PIXELFORMAT_ARGB8888,
        SDL_TEXTUREACCESS_TARGET,extent*2,extent*2),SDL_DestroyTexture);
    if(!texture || !SDL_SetRenderTarget(renderer,texture.get())) return {};
    SDL_SetRenderDrawColor(renderer,BG.r,BG.g,BG.b,255);
    SDL_RenderClear(renderer);
    Art art;
    drawBoard(art,map,{extent,extent},rules,active);
    const auto status=art.render(frame);
    SDL_SetRenderTarget(renderer,previous);
    return status==STATUS_OK ? texture : nullptr;
}
}

void preview(const UI::Canvas& ui,const std::vector<size_t>& v,float x,float y,float w,float h)
{
    ui.box(x,y,w,h,BG_PANEL);
    ui.text(v[6]==3 ? "RANDOM MAP   /   EXAMPLE" : "OPENING MAP",x+26,y+39,w-52,.72f,SELECT);
    const int sides=std::clamp<int>(v[0] ? getTeamCount() : getPlayerCount(),2,maxSides);
    Rules rules;
    rules.starts=int(v[3])+1;
    rules.bonus=static_cast<Bonus>(v[6]);
    // The menu runs every frame. Only rebuild cells when the preview changes.
    static Map sample;
    static std::array<int,3> previous{};
    const std::array<int,3> key{sides,rules.starts,int(v[6])};
    if(previous!=key) { sample.reset(sides,rules); previous=key; }
    const Point origin{x+w*.5,y+282};
    auto art=std::make_shared<Art>();
    terrain(*art,sample,origin,188);
    for(const auto& flag:sample.flags)
    {
        const auto p=origin+flag.p*188;
        art->ring(p,(10+5*v[4])*188/boardMM,colors[flag.side],.9f,2);
        art->flag(p,colors[flag.side],.65,0);
    }
    for(const auto& obj:sample.objectives) art->star(origin+obj.p*188,obj.owner,9);
    renderQueueAdd(ui.frame,art);
    ui.text("100 area points",x+26,y+h-78,w-52,.92f);
    ui.text(v[6]==0 ? "Equal value across the board" : v[6]==1 ? "Up to 10 extra points" : "Bull +10    /    "+to_string(starCount(sides))+" stars +5 each",
            x+26,y+h-36,w-52,.73f,TEXT_DIM);
}

void Match::renderMap()
{
    const UI::Canvas ui{m_frameId,font,25};
    const auto& view=board();
    if(changed)
    {
        oldLayer=std::move(layer);
        // Software alpha blending a second full-board texture is expensive.
        // The transferred polygons already show the transition on these devices.
        if(SDL_strcmp(SDL_GetRendererName(getFrameRenderer(m_frameId)),"software")==0)
            oldLayer.reset();
        layer=bake(m_frameId,view,rules,viewingSide());
        changed=false;
    }
    auto show=[&](SDL_Texture* texture,uint32_t z,float opacity){
        SDL_SetTextureBlendMode(texture,opacity<1 ? SDL_BLENDMODE_BLEND : SDL_BLENDMODE_NONE);
        SDL_SetTextureAlphaMod(texture,Uint8(255*opacity));
        auto draw=std::make_shared<RenderCachedTexture>();
        draw->m_texture=texture;
        draw->m_x=center.x-extent;
        draw->m_y=center.y-extent;
        draw->m_width=draw->m_height=extent*2;
        draw->m_z=z;
        renderQueueAdd(m_frameId,draw);
    };
    auto art=std::make_shared<Art>();
    if(layer)
    {
        if(oldLayer) show(oldLayer.get(),20,1);
        show(layer.get(),21,oldLayer ? std::min(1.f,hitAge/.32f) : 1);
    }
    else drawBoard(*art,view,center,rules,viewingSide());
    for(int i=0;i<20;++i)
    {
        const auto p=center+polar(18*i-90,R+33);
        ui.text(to_string(beds[i]),p.x,p.y,55,.87f,TEXT_DIM,Align::Center);
    }
    const double blast=R*rules.blastMM/boardMM;
    if(hitAge<.62f && !hit.miss)
    {
        const float fade=.49f*std::sin(std::sqrt(hitAge/.62f)*3.14159f);
        for(const auto& cell:hit.gains)
        {
            const auto& p=cell.polygon;
            art->polygon(p,center,R,WHITE,fade,0,p.size()-1);
        }
    }
    if(hit.side>=0 && !hit.miss && hitAge<.72f)
    {
        const auto p=center+hit.p*R;
        const float t=hitAge/.72f;
        const auto c=hit.removed ? WARNING : colors[hit.side];
        if(!hit.removed && hitAge<.35f)
        {
            art->flag(p,c,1+.33*std::sin(hitAge*9),std::sin(hitAge*18));
            for(const auto& obj:view.objectives)
                if((obj.p-hit.p).squared()<.05) art->star(center+obj.p*R,obj.owner,obj.points==10 ? 16 : 12);
        }
        const double size=blast*std::min(2.,1.+.3*std::max(0,hit.removed-1));
        art->ring(p,9+size*(2*t-t*t)*1.65,c,1-t,3+5*(1-t));
        if(flagChange[hit.side]>0)
        {
            art->ring(p,18+108*t,c,1-t,6);
            for(int i=0;i<3;++i)
            {
                const Point top=p-Point{0,48+14.*i+22*t};
                for(int sign:{-1,1}) art->line(top,top+Point{14.*sign,9},4,c,1-t);
            }
        }
        if(hit.removed)
        {
            for(const auto& lost:hit.fallen)
            {
                const Point root=center+lost.p*R;
                const double a=lost.p.x<hit.p.x ? -1 : 1;
                const auto pole=polar(-90+a*102*std::min(1.f,t*1.6f),40);
                const auto tint=colors[lost.side];
                art->line(root,root+pole,5,BG,1-t);
                art->line(root,root+pole,2,WHITE,1-t);
                art->tri(root+pole,root+pole*.42,root+pole*.7+Point{-pole.y,pole.x}*.75,tint,1-t);
                for(int j=0;j<9;++j)
                {
                    const auto v=polar(39*j+lost.side*11,30+14*(j%4));
                    const auto tip=root+v*(t*(2-t))+Point{0,45*t*t};
                    art->line(tip,tip+polar(37*j+470*t,12),6,tint,1-t);
                }
                if(flagChange[lost.side]<0)
                    art->ring(root,12+68*(1-t),tint,1-t,5);
            }
            art->ring(p,size*std::sin(t*3.14),INVALID,.56f*(1-t));
            art->ring(p,size*(1-t)*.6,WHITE,(1-t)*(1-t));
            for(int i=0;i<22;++i)
            {
                const auto d=polar(i*137.5,size);
                const auto tip=p+d*((1.35+.14*(i%7))*(2*t-t*t))+Point{0,28*t*t};
                art->line(tip-d*(.28*(1-t)),tip,4,i%3?WARNING:WHITE,1-t);
            }
        }
    }
    if(hitAge<1.35f)
    {
        const float t=hitAge/1.35f;
        for(int index:hit.changedStars)
        {
            const auto& star=view.objectives[index];
            const auto p=center+star.p*R;
            const auto tint=star.owner<0 ? TEXT_DIM : colors[star.owner];
            art->ring(p,24+65*t,tint,1-t,5);
            art->star(p,star.owner,(index ? 12 : 16)*(1+.52*std::abs(std::sin(t*6.283))*(1-t)));
            const float y=float(p.y)+(p.y<145 ? 1 : -1)*(51+21*t);
            ui.box(p.x-46,y-18,92,36,BG);
            ui.text(star.owner<0 ? "Open" : "+"+to_string(star.points),p.x,y,89,.94f,tint,Align::Center);
        }
    }
    renderQueueAdd(m_frameId,art);
    ui.box(566,884,788,14,LINE);
    double x=566;
    for(int i=0;i<count;++i)
    {
        const double width=view.scores[i].area*7.88;
        if(width>0) ui.box(x,884,width,14,colors[i]);
        x+=width;
    }
}
void Match::renderRoster()
{
    const UI::Canvas ui{m_frameId,font,10}, title{m_frameId,large,10};
    ui.text(replay.playing ? "MATCH REPLAY" : rules.teams ? "TEAM MATCH" : "SINGLES",40,50,290,.74f,SELECT);
    ui.text("Round "+to_string(viewingRound())+" / "+to_string(rules.rounds),522,50,240,.87f,WARNING,Align::Right);
    title.text("Territory Wars",38,111,495,.92f);
    ui.text(hitAge<1.9f && !hit.miss ? "AREA CHANGE" : "LIVE MAP",40,184,220,.7f,TEXT_DIM);
    ui.text("NOW",356,184,135,.7f,TEXT_DIM,Align::Right);
    ui.text(rules.cumulative ? "TOTAL" : "FINAL",504,184,146,.7f,TEXT_DIM,Align::Right);
    const float t=std::min(1.f,hitAge/.36f);
    for(int i=0;i<count;++i)
    {
        const auto& s=board().scores[i];
        const float y=211+94*i;
        const bool current=(!finished || replay.playing) && viewingSide()==i;
        ui.box(40,y,485,84,current ? BG_SELECT : BG_PANEL);
        ui.box(40,y,6,84,colors[i]);
        ui.text(sides[i].name,61,y+26,182,.94f,colors[i]);
        if(hitAge<1.9f && (delta[i] || flagChange[i]))
        {
            const auto tint=delta[i]>=0 ? SELECT : INVALID;
            const auto label=flagChange[i]<0 ? "Flags lost" : flagChange[i]>0 ? "Back in" : "Area";
            ui.text(label,61,y+62,91,.63f,tint);
            ui.text((delta[i]>0 ? "+" : "")+score(delta[i]),249,y+62-6*std::max(0.f,1-hitAge*3),
                    103,.78f,tint,Align::Right);
            if(flagChange[i] && hitAge<.85f)
                ui.box(40,y,6+10*std::sin(3.14159f*hitAge/.85f),84,tint);
        }
        else
            ui.text(to_string(s.flags)+(s.flags==1 ? " flag" : " flags")+
                    (s.bonus ? "   +"+to_string(s.bonus)+" bonus" : ""),61,y+61,194,.66f,TEXT_DIM);
        const int live=points(s.points());
        const int animated=int(std::lround(prior[i]+(live-prior[i])*t*(2-t)));
        ui.text(score(animated),356,y+42,106,.94f,TEXT,Align::Right);
        const bool banked=rules.cumulative || (replay.playing ? replay.cursor==log.size() : finished);
        const auto gain=history.empty() || !banked ? 0 : history.back()[i];
        const int shown=replay.playing ? replay.total[i] : total[i]-int(std::lround(gain*std::max(0.f,1-awardAge*1.8f)));
        ui.text(banked ? score(shown) : "—",504,y+42,131,1.11f,
                awardAge<1 && gain ? SELECT : TEXT,Align::Right);
    }
    if(!finished)
    {
        const float y=225+94*count;
        ui.text(rules.cumulative ? "Points banked after every round" : "Only the final map scores",
                42,y+16,480,.79f,TEXT_DIM);
        if(awardAge<2.5f && !history.empty())
            ui.text("Round "+to_string(round-1)+" complete",42,y+65,480,1,SELECT);
        else
        {
            const int next = visit+1==count ? round%count : (active+1)%count;
            const auto label = visit+1==count && round==rules.rounds ? "Final turn" :
                (visit+1==count ? "Next round   " : "Up next   ")+sides[next].name;
            ui.text(label,42,y+65,480,.92f,colors[next]);
        }
    }
}

void Match::renderReport()
{
    const UI::Canvas ui{m_frameId,font,10}, title{m_frameId,large,10};
    const auto& view=board();
    const int actor=viewingSide();
    const auto& current=view.scores[actor];
    ui.text(replay.playing ? "REPLAY   /   THROWER" : "ON THE ATTACK",1395,51,460,.74f,SELECT);
    title.text(sides[actor].name,1393,110,479,.86f,colors[actor]);
    ui.box(1395,161,485,213,BG_PANEL);
    ui.text("AREA",1420,198,197,.69f,TEXT_DIM);
    ui.text(score(points(current.area)),1852,198,225,.92f,TEXT,Align::Right);
    ui.text("BONUSES",1420,249,197,.69f,TEXT_DIM);
    ui.text("+"+to_string(current.bonus),1852,249,220,.92f,WARNING,Align::Right);
    ui.box(1420,282,432,2,LINE);
    ui.text("LIVE POINTS",1420,328,196,.74f,SELECT);
    title.text(score(points(current.points())),1852,328,227,.72f,TEXT,Align::Right);
    if(view.objectives.empty())
    {
        ui.text("CONTROL THE BOARD",1395,427,480,.74f,SELECT);
        ui.text("Closest flag owns the land.",1395,475,470,1.03f);
        ui.text("100 points across the board.",1395,520,479,.85f,TEXT_DIM);
    }
    else
    {
        ui.text("PERMANENT BONUSES",1395,421,470,.74f,SELECT);
        const float gap=std::min(39.f,191.f/std::max<size_t>(1,view.objectives.size()-1));
        for(size_t i=0;i<view.objectives.size();++i)
        {
            const auto& obj=view.objectives[i];
            const float y=454+gap*i;
            const double degrees=std::atan2(obj.p.y,obj.p.x)*180/3.14159265+90;
            const int bed=beds[(int(std::lround(degrees/18))+20)%20];
            ui.text(i ? "Near "+to_string(bed) : "Bull",1395,y,155,.83f,TEXT_DIM);
            ui.text("+"+to_string(obj.points),1566,y,64,.82f,WARNING);
            ui.text(obj.owner<0 ? "Neutral" : sides[obj.owner].name,1877,y,225,.86f,
                    obj.owner<0 ? TEXT_DIM : colors[obj.owner],Align::Right);
        }
        if(view.objectives.size()==1)
            ui.text("Closest flag to the bull earns 10.",1395,522,477,.82f,TEXT_DIM);
    }
    ui.box(1395,664,485,187,BG_PANEL);
    const bool recent=hit.side>=0 && (darts || replay.playing || hitAge<1.8f);
    ui.text(recent ? message : "Plant or detonate",1418,706,434,1.12f,
            recent && (hit.friendly || hit.miss) ? INVALID : SELECT);
    const auto detail = recent && hit.removed ?
        to_string(hit.removed)+" removed   /   "+to_string(hit.friendly)+" friendly" :
        recent && hit.miss ? "Dart used. Map unchanged." :
        "Near a flag, the dart explodes.";
    ui.text(detail,1418,761,437,.83f,TEXT);
    ui.text(to_string(rules.blastMM)+" mm radius   /   Friendly fire "+(rules.friendlyFire ? "on" : "off"),
            1418,810,437,.74f,TEXT_DIM);
}

void Match::renderResults()
{
    const UI::Canvas ui{m_frameId,font,10}, title{m_frameId,large,10};
    const int best=*std::max_element(total.begin(),total.begin()+count);
    std::string winners;
    for(int i=0;i<count;++i) if(total[i]==best)
        winners+=(winners.empty() ? "" : "  /  ")+sides[i].name;
    const bool tied=std::count(total.begin(),total.begin()+count,best)>1;
    ui.text(tied ? "SHARED VICTORY" : "MATCH WINNER",1395,52,460,.78f,SELECT);
    title.text(winners,1395,108,480,.82f);
    ui.text(score(best)+" points",1395,171,470,1.08f,WARNING);
    ui.text(rules.cumulative ? "POINTS BY ROUND" : "MAP BY ROUND   /   FINAL COUNTS",1395,236,480,.71f,TEXT_DIM);
    const float w=435.f/count;
    for(int i=0;i<count;++i)
    {
        const float x=1445+w*i;
        ui.box(x+4,271,w-8,5,colors[i]);
        ui.text(sides[i].name,x+w/2,298,w-7,.68f,colors[i],Align::Center);
    }
    for(int r=0;r<round;++r)
    {
        const float y=344+34*r;
        if(r%2==0) ui.box(1394,y-16,486,32,BG_PANEL);
        ui.text(to_string(r+1),1403,y,40,.64f,TEXT_DIM);
        for(int i=0;i<count;++i)
            ui.text(score(history[r][i]),1445+w*(i+.5f),y,w-5,.66f,colors[i],Align::Center);
    }
    for(int i=0;i<2;++i)
    {
        const float y=807+76*i;
        ui.box(40,y,485,64,menu==i ? SELECT : BG_RAISED);
        ui.text(i ? "Main menu" : "Play again",282,y+32,440,1,menu==i ? BG : TEXT,Align::Center);
    }
    hints.render(m_frameId,font,40,966,20,{{SDLK_UP,SDL_GAMEPAD_BUTTON_DPAD_UP,"select"},
                                           {SDLK_RETURN,SDL_GAMEPAD_BUTTON_SOUTH,"confirm"},
                                           {SDLK_S,SDL_GAMEPAD_BUTTON_WEST,"statistics"},
                                           {SDLK_R,SDL_GAMEPAD_BUTTON_NORTH,"replay match"}});
}

void Match::renderReplay()
{
    const UI::Canvas ui{m_frameId,font,10};
    const float y=235+94*count;
    ui.text(replay.paused ? "PAUSED" : "PLAYING",40,y,250,.78f,SELECT);
    ui.text(to_string(replay.speed)+"x",520,y,150,.9f,WARNING,Align::Right);
    ui.box(40,y+34,480,8,LINE);
    if(replay.cursor) ui.box(40,y+34,480.f*replay.cursor/log.size(),8,SELECT);
    ui.text(replay.cursor ? "Dart "+to_string(log[replay.cursor-1].dart)+" / "+to_string(rules.darts) :
            "Opening map",40,y+76,275,.89f);
    ui.text(to_string(replay.cursor)+" / "+to_string(log.size()),520,y+76,189,.89f,TEXT_DIM,Align::Right);
    hints.render(m_frameId,font,40,966,20,{{SDLK_SPACE,SDL_GAMEPAD_BUTTON_SOUTH,replay.paused ? "resume" : "pause"},
                                           {SDLK_LEFT,SDL_GAMEPAD_BUTTON_DPAD_LEFT,"slower"},
                                           {SDLK_RIGHT,SDL_GAMEPAD_BUTTON_DPAD_RIGHT,"faster"},
                                           {SDLK_ESCAPE,SDL_GAMEPAD_BUTTON_EAST,"results"}});
}

void Match::renderStats()
{
    const UI::Canvas ui{m_frameId,font,10}, title{m_frameId,large,10};
    ui.text("TERRITORY WARS    /    "+to_string(rules.rounds)+" ROUNDS",105,64,800,.81f,SELECT);
    title.text("Match statistics",102,132,1060,.95f);
    ui.text(to_string(log.size())+" darts thrown",1814,132,490,1.08f,TEXT_DIM,Align::Right);
    const float w=1210.f/count;
    auto x=[&](int side){return 605+(side+.5f)*w;};
    for(int i=0;i<count;++i)
    {
        ui.box(605+i*w,204,w-10,7,colors[i]);
        ui.text(sides[i].name,x(i),253,w-22,1.1f,colors[i],Align::Center);
    }
    const char* labels[]={"Flags planted","Enemy flags destroyed","Friendly flags destroyed",
                          "Most flags cleared in one throw","Largest single area gain","Peak territory",
                          "Bonus points earned","Match points"};
    for(int row=0;row<8;++row)
    {
        const float y=322+75*row;
        if(row==7 || row%2==0) ui.box(87,y-35,1746,70,row==7 ? BG_SELECT : BG_PANEL);
        ui.text(labels[row],110,y,470,.98f,row==7 ? SELECT : TEXT);
        for(int i=0;i<count;++i)
        {
            const auto& s=stats[i];
            const int values[]={s.planted,s.enemies,s.friendly,s.largest,s.gain,s.peak,s.bonuses,total[i]};
            const bool area=row==4 || row==5;
            const auto value=(area || row==7 ? score(values[row]) : to_string(values[row]))+
                             (row==5 ? "%" : row==4 ? " pts" : "");
            ui.text(value,x(i),y,w-20,1.05f,row==7 ? colors[i] : TEXT,Align::Center);
        }
    }
    ui.text("Area gains exclude bonuses.  Starting flags are excluded from placements.",104,913,1700,.81f,TEXT_DIM);
    hints.render(m_frameId,font,102,977,20,{{SDLK_ESCAPE,SDL_GAMEPAD_BUTTON_EAST,"results"},
                                            {SDLK_R,SDL_GAMEPAD_BUTTON_NORTH,"replay match"}});
}

void Match::render()
{
    if(!error.empty())
    {
        const UI::Canvas ui{m_frameId,font,10};
        ui.text(error,960,447,1560,1.5f,WARNING,Align::Center);
        ui.text("Press any key to return",960,535,1450,1,TEXT,Align::Center);
        return;
    }
    if(showStats) { renderStats(); return; }
    renderRoster();
    renderMap();
    if(replay.playing) { renderReport(); renderReplay(); }
    else if(finished) renderResults();
    else renderReport();
}
}
