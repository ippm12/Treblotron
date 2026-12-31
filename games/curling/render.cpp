#include "curling.hpp"
#include "dart/dart_board_geometry.hpp"
#include "game_lib/ui.hpp"
#include "game_lib/components/render_cached_texture.hpp"
#include <SDL3/SDL.h>
#include <algorithm>
#include <cstdio>
#include <numbers>
#include <string>

namespace Curling
{
namespace
{
using namespace Palette;
using UI::Align;
constexpr Color colors[] = {TEAM0, TEAM1};
constexpr Color ink{24,55,85};
constexpr Vec button{960,286}, dial{1598,369};
constexpr float boardR = 154;
constexpr float tau = 2*std::numbers::pi_v<float>;
Vec unit(float angle) { return {std::cos(angle),std::sin(angle)}; }
Vec normal(Vec v) { return {-v.y,v.x}; }
float pulse(float t) { return .5f + .5f*std::sin(t*5); }
std::string number(int value) { return std::to_string(value); }
std::string measurement(float distance)
{
    if(!std::isfinite(distance)) return "—";
    char result[32];
    // The outer ring represents a six-foot radius.
    std::snprintf(result,sizeof(result),"%.1f cm",distance*182.88/house);
    return result;
}
std::string signedPercent(float n)
{
    const int value = std::lround(n*100);
    return (value > 0 ? "+" : "") + number(value) + "%";
}

// Batch the dynamic artwork in one untextured draw. Positions and timers
// belong to the simulation, so pausing and dropped frames need no catch-up.
class Art final : public RenderObject
{
    std::vector<SDL_Vertex> vertices;
    void point(Vec p, Color c, float alpha)
    {
        vertices.push_back({{p.x+m_x,p.y+m_y},{c.r/255.f,c.g/255.f,c.b/255.f,alpha},{}});
    }

public:
    Art() { m_x = m_y = 0; m_z = 24; vertices.reserve(2100); }

    void triangle(Vec a, Vec b, Vec c, Color color, float opacity = 1)
    {
        point(a,color,opacity); point(b,color,opacity); point(c,color,opacity);
    }

    void line(Vec a, Vec b, float width, Color color, float opacity = 1)
    {
        const Vec d = b-a;
        const Vec w = normal(d) * (.5f*width/std::max(.001f,d.length()));
        triangle(a-w,b-w,a+w,color,opacity);
        triangle(b-w,b+w,a+w,color,opacity);
    }

    void circle(Vec p, float r, Color color, float opacity = 1, float stroke = 0)
    {
        static const auto directions = [] {
            std::array<Vec, 97> v;
            for(int i=0; i<=96; ++i) v[i] = unit(tau*i/96);
            return v;
        }();
        const int stride = r > 60 ? 1 : r > 8 ? 4 : 8;
        for(int i=0; i<96; i+=stride)
        {
            const Vec a = directions[i], b = directions[i+stride];
            if(stroke <= 0 || stroke >= r)
                triangle(p,p+a*r,p+b*r,color,opacity);
            else
            {
                const float inner = r-stroke;
                triangle(p+a*r,p+b*r,p+a*inner,color,opacity);
                triangle(p+b*r,p+b*inner,p+a*inner,color,opacity);
            }
        }
    }

    void rock(Vec p, int team, float angle, float scale = 1)
    {
        const float r = radius*scale;
        const Color top = colors[team];
        const Color rim = team ? Color{182,90,11} : Color{23,87,183};
        const Vec offset{0,scale};
        circle(p+offset*4, r+1, ink,.32f);
        circle(p,r, BG);
        circle(p-offset,r*.90f,{118,146,166});
        circle(p-offset*2,r*.82f,{206,221,225});
        circle(p-offset*2,r*.71f,rim);
        circle(p-offset*3,r*.64f,top);
        const Vec handle = unit(angle)*(.44f*r);
        const Vec c = p-offset*3;
        line(c-handle,c+handle,7*scale,ink);
        line(c-handle-offset,c+handle-offset,4*scale,rim);
        circle(c-handle-offset,2.5f*scale,TEXT,.9f);
        line(c-handle-offset*3,c+handle-offset*3,scale,TEXT,.75f);
    }

    Status render(FrameID frame) const override
    {
        auto* renderer = getFrameRenderer(frame);
        SDL_BlendMode old;
        if(!SDL_GetRenderDrawBlendMode(renderer,&old) ||
           !SDL_SetRenderDrawBlendMode(renderer,SDL_BLENDMODE_BLEND)) return STATUS_ERROR_LIB_CALL;
        const bool ok = SDL_RenderGeometry(renderer,nullptr,vertices.data(),static_cast<int>(vertices.size()),nullptr,0);
        SDL_SetRenderDrawBlendMode(renderer,old);
        return ok ? STATUS_OK : STATUS_ERROR_LIB_CALL;
    }
};

constexpr Color blue{32,104,171}, red{213,63,74}, white{245,251,252};
void rings(Art& art, Vec center, float scale)
{
    art.circle(center,house*scale,blue);
    art.circle(center,house*scale*2/3,white);
    art.circle(center,house*scale/3,red);
    art.circle(center,23*scale,white);
    art.circle(center,6*scale,ink);
}

// Opaque ice, house, pebbled surface and side markings are built only once.
void rink(Art& art, Vec center)
{
    art.line(center+Vec{0,-254},center+Vec{0,612},2*halfWidth,{215,237,245});
    rings(art,center,1);
    for(float y : {-house,0.f,hog})
    {
        const Vec p = center + Vec{0,y};
        art.line(p-Vec{halfWidth,0},p+Vec{halfWidth,0},y == hog ? 9 : 2,y == hog ? red : ink,.72f);
    }
    art.line(center-Vec{0,254},center+Vec{0,600},2,ink,.42f);
    for(float sign : {-1.f,1.f})
    {
        const Vec edge = center + Vec{sign*(halfWidth+5),0};
        art.line(edge-Vec{0,254},edge+Vec{0,612},10,{122,167,187});
        for(int i=-5; i<=12; ++i)
        {
            Vec a = edge+Vec{-sign*5,i*50.f};
            art.line(a,a-Vec{sign*(i%2==0 ? 16.f:9.f),0},3,blue,.55f);
        }
    }
    for(int i=0; i<1050; ++i)
    {
        Vec p = center + Vec{float(i*283%570)-285,float(i*53%856)-249};
        art.line(p,p+Vec{float((i%5)-2),float(i%10+1)},1,i%4 ? white:blue,.12f);
    }
}

std::shared_ptr<SDL_Texture> cache(FrameID frame, int w, int h, bool opaque, const auto& draw)
{
    auto* renderer = getFrameRenderer(frame);
    std::shared_ptr<SDL_Texture> texture(
        SDL_CreateTexture(renderer,SDL_PIXELFORMAT_ARGB8888,SDL_TEXTUREACCESS_TARGET,w,h), SDL_DestroyTexture);
    auto* old = SDL_GetRenderTarget(renderer);
    if(!texture || !SDL_SetTextureBlendMode(texture.get(),opaque ? SDL_BLENDMODE_NONE : SDL_BLENDMODE_BLEND) ||
       !SDL_SetRenderTarget(renderer,texture.get())) return {};
    SDL_SetRenderDrawColor(renderer,BG_PANEL.r,BG_PANEL.g,BG_PANEL.b,opaque ? 255 : 0);
    SDL_RenderClear(renderer);
    Art layer;
    draw(layer);
    const auto status = layer.render(frame);
    SDL_SetRenderTarget(renderer,old);
    return status == STATUS_OK ? texture : nullptr;
}

class Sprite final : public RenderCachedTexture
{
public:
    float angle = 0;
    Status render(FrameID frame) const override
    {
        if(angle == 0) return RenderCachedTexture::render(frame);
        SDL_FRect dst{m_x,m_y,m_width,m_height};
        return SDL_RenderTextureRotated(getFrameRenderer(frame),m_texture,nullptr,&dst,
            angle*360/tau,nullptr,SDL_FLIP_NONE) ? STATUS_OK : STATUS_ERROR_LIB_CALL;
    }
};

void sprite(FrameID frame, SDL_Texture* texture, Vec center, float scale = 1, float angle = 0, uint32_t z = 23)
{
    auto image = std::make_shared<Sprite>();
    image->m_texture = texture;
    image->m_width = texture->w*scale;
    image->m_height = texture->h*scale;
    image->m_x = center.x-image->m_width*.5f;
    image->m_y = center.y-image->m_height*.5f;
    image->m_z = z;
    image->angle = angle;
    renderQueueAdd(frame,image);
}

void brush(Art& art, const Stone& stone, float time)
{
    const Vec forward = stone.v*(1/std::max(.01f,stone.v.length()));
    const Vec across = normal(forward);
    const Vec p = button + stone.p;
    for(int i=0; i<2; ++i)
    {
        const float sign = i ? -1.f:1.f;
        const Vec head = p + forward*(41.f+23*i) + across*(sign*22*std::sin(29*time));
        const Vec shaft = head + across*(sign*73) - forward*34;
        art.line(head,shaft,6,ink);
        art.line(head,shaft,2,TEXT);
        art.line(head-across*15,head+across*15,15,BG);
        art.line(head-across*13,head+across*13,9,SELECT);
        for(int j=0;j<7;++j)
        {
            const float t = std::fmod(time*4+j*.17f,1.f);
            art.circle(head + across*(sign*35*t) + forward*(j-3.f)*t*5, 3*(1-t), TEXT);
        }
    }
}

void guide(Art& art, Vec start, float targetY, float time)
{
    const Vec end{start.x, std::max(60.f, button.y + targetY)};
    for(float y = start.y - 23 - std::fmod(time*48,24.f); y > end.y+22; y -= 24)
    {
        art.line({start.x,y},{start.x,y-13},6,ink,.82f);
        art.line({start.x,y},{start.x,y-13},2,TEXT);
    }
    art.circle(end,23+3*pulse(time),ink,.85f,4);
    art.circle(end,21+3*pulse(time),TEXT,1,2);
    art.circle(end,5,ink);
    if(targetY < -house)
        art.triangle(end-Vec{0,16},end+Vec{10,6},end+Vec{-10,6},ink);
}

void dartDial(Art& art, bool spin)
{
    art.circle(dial,boardR+5,LINE);
    art.circle(dial,boardR,BG);
    for(int i=0;i<20;++i)
    {
        const Vec a = unit(tau*(i-.5f)/20), b = unit(tau*(i+.5f)/20);
        if(i%2) art.triangle(dial,dial+a*boardR,dial+b*boardR,BG_RAISED);
        art.line(dial,dial+a*boardR,1,TEXT_DIM,.35f);
    }
    art.circle(dial,boardR,TEAM0,.7f,8);
    constexpr float triple = boardR * DartBoardGeometry::RADIUS_OUTER_SINGLE_INNER;
    if(!spin)
    {
        // The blue ring ends exactly at the outside wire, even between wedges.
        art.circle(dial,triple,TEAM0,.52f,triple/3);
        art.circle(dial,triple*2/3,TEXT,.61f,triple/3);
        art.circle(dial,triple/3,{239,72,85},.83f);
    }
    art.circle(dial,triple,TEAM0,spin ? .65f : 1.f,triple - boardR*DartBoardGeometry::RADIUS_TRIPLE_INNER);
    art.line(dial-Vec{0,boardR},dial+Vec{0,boardR},spin ? boardR*.16f:2,SELECT,spin ? .28f:.75f);
    art.line(dial-Vec{boardR,0},dial+Vec{boardR,0},2,SELECT,.7f);
    for(float s : {-1.f,1.f})
    {
        const float d = s*124;
        art.triangle(dial+Vec{d,0},dial+Vec{d-14*s,-9},dial+Vec{d-14*s,9},SELECT);
        art.triangle(dial+Vec{0,d},dial+Vec{-9,d-14*s},dial+Vec{9,d-14*s},SELECT);
    }
    if(spin)
    {
        art.circle(dial,17,ink);
        art.circle(dial,12,SELECT);
        art.circle(dial,6,TEXT);
    }
    else
    {
        art.circle(dial,23*triple/house,TEXT);
        art.circle(dial,6*triple/house,ink);
    }
}
}

void previewLayout(const UI::Canvas& ui, Layout layout, Hammer hammer, bool practice,
                   float x, float y, float w, float h)
{
    ui.box(x,y,w,h,BG_PANEL);
    ui.text("START OF EACH END",x+24,y+35,w-48,.69f,SELECT);
    const Vec center{x+w/2,y+241};
    const float scale = .75f;
    ui.box(x+22,y+66,w-44,421,{215,237,245});
    auto art = std::make_shared<Art>();
    rings(*art,center,scale);
    art->line({x+22,center.y},{x+w-22,center.y},2,ink,.6f);
    art->line({center.x,y+66},{center.x,y+487},2,ink,.5f);
    const int lastSide = hammer == Hammer::First ? 0 : 1;
    Ice start;
    start.place(layout,lastSide);
    for(const auto& stone : start.stones) art->rock(center+stone.p*scale,stone.side,0,scale);
    renderQueueAdd(ui.frame,art);
    if(layout==Layout::Empty)
        ui.text("No stones in play",x+24,y+529,w-48,.84f);
    else
    {
        ui.text("Guard",x+24,y+524,172,.80f,colors[1-lastSide]);
        ui.text(practice ? "Target" : "Hammer stone",x+w-24,y+524,272,.80f,colors[lastSide],Align::Right);
    }
    const auto note = hammer==Hammer::Draw ? "Draw on clear ice for first hammer." :
                      hammer==Hammer::Random ? "Colours depend on the draw." :
                      practice ? "Practice uses no players." : "The hammer throws last.";
    ui.text(note,x+24,y+h-31,w-48,.68f,TEXT_DIM);
}

void Match::renderIce(const Ice& surface)
{
    const auto frame = getFrameId();
    auto art = std::make_shared<Art>();
    if(!sheet) sheet = cache(frame,604,866,true,[](Art& a){ rink(a,{302,254}); });
    if(sheet) sprite(frame,sheet.get(),{960,465},1,0,21);
    else rink(*art,button);

    auto rock = [&](Vec p,int side,float angle,float scale = 1.f) {
        auto& texture = stoneImages[side];
        if(!texture) texture = cache(frame,56,56,false,[side](Art& a){ a.rock({28,28},side,0); });
        if(texture) sprite(frame,texture.get(),p,scale,angle);
        else art->rock(p,side,angle,scale);
    };

    // Shift the delivery point while the player aims the second dart.
    // Use the same clock through release, including rapid two-dart input.
    Vec origin = button + shot.start();
    const float t = std::clamp((clock-lineSetAt)/.24f,0.f,1.f);
    origin.x = button.x + shot.start().x*t*t*(3-2*t);
    if(replaying) origin = button+last.path.front();
    for(float sign : {-1.f,1.f})
    {
        const Vec foot = origin + Vec{sign*32,34};
        art->line(foot-Vec{10,0},foot+Vec{10,0},10,ink);
    }
    const bool ready = phase == Phase::Line || phase == Phase::Handle || phase == Phase::Release;
    if(ready && !replaying)
    {
        if(phase != Phase::Line)
        {
            auto path = std::make_shared<Art>();
            guide(*path,origin,shot.target.y,clock);
            renderQueueAdd(frame,path);
        }
        const float lift = phase == Phase::Line ? std::max(0.f,1-age*3) : 0;
        const Vec p = origin+Vec{0,27*lift*lift};
        art->circle(p,31+4*pulse(clock),ink,.5f,2);
        rock(p,active,.4f*lift);
    }
    if(!replaying && phase == Phase::Result && outcome == Outcome::Miss && age < .55f)
    {
        const float fade = 1 - age/.55f;
        art->circle(origin,26+age*66,INVALID,fade,5);
        for(float sign : {-1.f,1.f})
            art->line(origin-Vec{12,12*sign}, origin+Vec{12,12*sign},5,ink,fade);
    }
    const bool moving = replaying ? replayStep < last.sweeps.size() : phase==Phase::Moving;
    if((replaying ? !moving : last.showPath) && last.path.size()>1)
    {
        auto path = std::make_shared<Art>();
        path->m_z = 22;
        const auto tint = last.foul ? INVALID : colors[last.side];
        for(size_t i=1;i<last.path.size();++i)
        {
            const Vec a = button+last.path[i-1], b = button+last.path[i];
            path->line(a,b,7,ink,.63f);
            path->line(a,b,3,tint);
        }
        for(size_t i=0;i<last.path.size();i+=7) path->circle(button+last.path[i],3.5f,white);
        renderQueueAdd(frame,path);
    }
    if(moving && !surface.contact && surface.stones.back().live)
    {
        const int length = std::min(surface.samples,int(surface.trail.size()));
        for(int i=1;i<length;++i)
        {
            const auto index = surface.samples-length+i;
            const Vec a = button + surface.trail[(index-1)%surface.trail.size()];
            const Vec b = button + surface.trail[index%surface.trail.size()];
            art->line(a,b,18,surface.sweeping ? TEXT : colors[last.side],.65f*i/length);
        }
        if(surface.sweeping) brush(*art,surface.stones.back(),clock);
    }
    const bool protectedIce = !replaying && phase!=Phase::Finished && !endComplete && protectedShot();
    for(const auto& stone : surface.stones)
    {
        if(!stone.live) continue;
        const Vec p = button+stone.p;
        if(!replaying && phase != Phase::Moving && count.counts(stone))
        {
            art->circle(p,26,ink,1,5);
            art->circle(p,25,SELECT,1,3);
            if(phase == Phase::Result)
            {
                const float u = std::min(1.f,age/.72f);
                art->circle(p,28 + 34*u,ink,1-u,3);
            }
        }
        // The stone being delivered can leave play. Only mark earlier stones.
        if(protectedIce && (!moving || &stone!=&surface.stones.back()))
        {
            art->circle(p,34,ink,1,7);
            art->circle(p,32,WARNING,1,3.5f);
        }
        rock(p,stone.side,stone.angle);
    }
    for(const auto& burst : surface.bursts)
    {
        const float t = burst.age/.42f;
        const Vec p = button + burst.p;
        art->circle(p,10+t*45,burst.out ? INVALID : TEXT,1-t,4);
        for(int i=0;i<13;++i)
        {
            const Vec ray = unit(i*tau/13);
            const Vec tip = p+ray*(9+t*(38+(i%4)*9));
            art->line(tip,tip-ray*(11*(1-t)),3,burst.out ? INVALID : TEXT,1-t);
        }
    }
    if(!replaying && phase == Phase::Result && endComplete && age < 1.3f && count.points)
    {
        const float t = age/1.3f;
        art->circle(button,house+20*t,colors[count.side],1-t,7*(1-t));
    }
    if(!replaying && phase != Phase::Finished)
    {
        const bool spin = phase != Phase::Line && !(phase == Phase::Result && outcome == Outcome::Miss);
        auto& image = dialImages[spin];
        if(!image) image = cache(frame,320,320,true,[spin](Art& a) {
            a.m_x = 160-dial.x;
            a.m_y = 160-dial.y;
            dartDial(a,spin);
        });
        if(image) sprite(frame,image.get(),dial);
        else dartDial(*art,spin);
        if(spin)
        {
            const Vec p = dial+first*boardR;
            art->circle(p,12,BG);
            art->circle(p,10,WARNING,1,4);
            if(phase != Phase::Handle)
            {
                const Vec hit = dial+second*boardR;
                art->circle(hit,11,BG);
                art->circle(hit,8,SELECT);
                if(phase == Phase::Release) art->circle(hit,12+age*86,SELECT,1-age/.45f,3);
            }
        }
    }
    for(int i=0;!contest && !replaying && i<sideCount;++i)
    {
        const float y = 240 + 149*i;
        for(int j=0;j<perSide;++j)
        {
            const Vec p{89.f+j*47,y};
            if(j < sides[i].used) art->circle(p,12,LINE,1,3);
            else rock(p,i,0,.70f);
        }
    }
    renderQueueAdd(frame,art);
}

void Match::renderScores()
{
    const UI::Canvas ui{m_frameId,font,10}, big{m_frameId,large,10};
    if(contest && !replaying)
    {
        ui.text("FIRST HAMMER",44,56,520,.81f,SELECT);
        big.text("Draw to the button",42,111,570,.78f);
        for(int i=0;i<2;++i)
        {
            const float y = 157+149*i;
            ui.box(43,y,569,136,i==active ? BG_RAISED : BG_PANEL);
            ui.box(43,y,7,136,colors[i]);
            ui.text(sides[i].name,74,y+40,500,1.13f,colors[i]);
            const bool done = i<active || (i==active && phase==Phase::Result);
            const auto value = done ? (std::isfinite(draws[i]) ? measurement(draws[i]) : "Miss") :
                i!=active ? "Waiting" : phase==Phase::Moving ? measurement(ice.nearest(i)) : "Your draw";
            ui.text(value,74,y+94,500,1.09f);
        }
        ui.text("One draw per side on empty ice.",44,510,565,1);
        ui.text("Closest to the button throws last in end 1.",44,559,565,.89f,TEXT_DIM);
        ui.text("These shots use no match stones.",44,602,565,.89f,TEXT_DIM);
        if(redraw || (active==1 && phase==Phase::Result))
        {
            const bool tied = draws[0]==draws[1] || std::abs(draws[0]-draws[1])<.001f;
            ui.text(redraw || tied ? "Tied draw • Throw again" :
                    sides[draws[0]<draws[1]?0:1].name+" wins the hammer",44,736,560,1.2f,WARNING);
        }
        return;
    }
    if(replaying)
    {
        ui.text(last.draw ? "FIRST HAMMER" : "SHOT REPLAY",44,56,520,.81f,SELECT);
        big.text("Distance to button",42,111,565,.78f);
        for(int i=0;i<2;++i)
        {
            const float y = 157+149*i;
            ui.box(43,y,569,136,i==last.side ? BG_RAISED : BG_PANEL);
            ui.box(43,y,7,136,colors[i]);
            ui.text(sides[i].name,74,y+40,500,1.13f,colors[i]);
            ui.text(measurement(playback.nearest(i)),74,y+94,500,1.09f);
        }
        ui.text("Ice speed",44,502,210,.88f,TEXT_DIM);
        ui.text(rules.speed==IceSpeed::Fast ? "Fast" : rules.speed==IceSpeed::Slow ? "Slow" : "Normal",
                605,502,290,.96f,TEXT,Align::Right);
        ui.text("Sweep time",44,560,210,.88f,TEXT_DIM);
        char seconds[24];
        std::snprintf(seconds,sizeof(seconds),"%.2f s",replaySweep);
        ui.text(seconds,605,560,290,.96f,TEXT,Align::Right);
        if(last.foul)
            ui.text("Protected stones were restored.",44,662,565,.92f,WARNING);
        return;
    }
    ui.text(sideCount == 1 ? "SOLO PRACTICE" : mode == Mode::Teams ? "TEAM MATCH" : "SINGLES",44,56,350,.81f,SELECT);
    big.text("Curling",42,110,300,.88f);
    ui.text(end > scheduled ? "Extra end " + number(end-scheduled) :
            "End " + number(end) + " / " + number(scheduled),610,109,260,1.14f,WARNING,Align::Right);
    for(int i=0;i<sideCount;++i)
    {
        const auto& s = sides[i];
        const float y = 157 + 149*i;
        const bool current = active == i && phase != Phase::Finished;
        ui.box(43,y,569,136,current ? BG_RAISED : BG_PANEL);
        ui.box(43,y,7,136,colors[i]);
        ui.text(s.name,74,y+36,366,1.24f,colors[i]);
        ui.text(number(perSide-s.used)+" left",74,y+114,140,.68f,TEXT_DIM);
        if(i == hammer) ui.text("LAST STONE",452,y+114,185,.66f,WARNING,Align::Right);
        const float pop = endComplete && count.side == i && phase == Phase::Result ?
            .28f*std::sin(std::min(1.f,age*2)*tau*.5f) : 0;
        big.text(number(s.score),549,y+66,105,1+pop,colors[i],Align::Center);
    }
    if(sideCount == 1)
    {
        ui.box(43,306,569,136,BG_PANEL);
        ui.text("Practice goal",74,347,490,1.02f,SELECT);
        ui.text(layout == Layout::Empty ? "Finish with as many stones in the house as you can." :
                "Get closer than the gold stone or knock it out.",74,398,500,.88f,TEXT_DIM);
    }

    ui.text("SCORE BY END",44,487,300,.78f,TEXT_DIM);
    const int finalEnd = std::max(end,scheduled);
    const int from = std::max(1,finalEnd-7);
    const float w = 504.f/(finalEnd-from+1);
    for(int i=from;i<=finalEnd;++i)
    {
        const float x = 104 + (i-from)*w;
        if(i==end) ui.box(x,516,w,139,BG_SELECT);
        ui.text(number(i),x+w/2,538,w-6,.75f,i==end ? SELECT : TEXT_DIM,Align::Center);
        for(int s=0;s<sideCount;++s)
        {
            const auto& entries = sides[s].ends;
            const auto value = i <= int(entries.size()) ? number(entries[i-1]) : "-";
            ui.text(value,x+w/2,584+47*s,w-6,.94f,colors[s],Align::Center);
        }
    }
    for(int i=0;i<sideCount;++i) ui.box(47,578+47*i,31,10,colors[i]);
    ui.box(43,680,569,2,LINE);
    ui.text(endComplete ? "END RESULT" : "IN THE HOUSE",44,725,520,.79f,SELECT);
    const auto leader = phase == Phase::Moving ? "In motion" :
                        count.side < 0 ? (endComplete ? "Blank end" : "No score") :
                        sides[count.side].name + "  +" + number(count.points);
    big.text(leader,42,784,558,.66f,count.side >= 0 && phase != Phase::Moving ? colors[count.side] : TEXT);
    ui.text("NEAREST TO BUTTON",44,851,234,.67f,TEXT_DIM);
    for(int i=0;i<2;++i)
        ui.text(measurement(ice.nearest(i)),442+166*i,851,155,.86f,colors[i],Align::Right);
}

void Match::renderControls()
{
    const UI::Canvas ui{m_frameId,font,10}, big{m_frameId,large,10};
    const bool line = phase == Phase::Line, handle = phase == Phase::Handle;
    const bool moving = phase == Phase::Release || phase == Phase::Moving;
    const bool missed = phase == Phase::Result && outcome == Outcome::Miss;
    const bool spin = !line && !missed;
    ui.text(line ? "DART  1 / 2" : handle ? "DART  2 / 2" : moving ? "DELIVERY" : "SHOT RESULT",
            1315,56,315,.81f,SELECT);
    const int stone = sides[active].used + (phase == Phase::Result ? 0 : 1);
    ui.text(contest ? "Hammer draw" : "Stone " + number(stone) + " / " + number(perSide),1878,56,257,.81f,TEXT_DIM,Align::Right);
    big.text(line ? "Line and weight" : handle ? "Curl and trim" : phase == Phase::Release ? "Releasing" :
             moving ? (ice.sweeping ? "Sweeping" : ice.contact ? "Contact" : "Sliding") : resultText(),
             1313,115,567,.72f,ice.sweeping ? SELECT : TEXT);
    ui.box(1316,163,564,412,BG_PANEL);
    ui.text(spin ? "+10% DISTANCE" : "MORE POWER",dial.x,188,330,.72f,SELECT,Align::Center);
    ui.text(spin ? "-10% DISTANCE" : "LESS POWER",dial.x,550,330,.72f,SELECT,Align::Center);
    ui.text("LEFT",1376,dial.y,98,.74f,TEXT,Align::Center);
    ui.text("RIGHT",1818,dial.y,98,.74f,TEXT,Align::Center);
    const bool foul = phase==Phase::Result && outcome==Outcome::Foul;
    if(foul)
    {
        ui.text("Stones restored",1316,620,560,1.05f,WARNING);
        ui.text("This delivery is forfeited.",1316,665,564,.86f,TEXT_DIM);
    }
    else if(line || handle || missed)
    {
        ui.text(missed ? "Outside double or missed dart" : line ? "Left or right sets the start." : "Throw left or right to curl.",
                1316,620,561,1.02f);
        ui.text(missed ? "This stone is forfeited." : line ? "The outer triple wire is the house edge." : "Farther out adds curl. Teal goes straight.",
                1316,665,564,.86f,TEXT_DIM);
    }
    else
    {
        ui.text("CURL",1316,612,196,.7f,TEXT_DIM);
        ui.text("DISTANCE",1610,612,260,.7f,TEXT_DIM);
        ui.text(shot.curl == 0 ? "Straight" : number(std::lround(std::abs(shot.curl)*100)) +
                (shot.curl < 0 ? "% left" : "% right"),1316,659,253,1.18f,SELECT);
        ui.text(signedPercent(shot.trim),1610,659,245,1.18f,TEXT);
    }
    const bool showRule = sideCount==2 && !contest && rules.protect && !endComplete;
    if(showRule)
    {
        const bool locked=protectedShot();
        const int delivery=sides[0].used+sides[1].used+1;
        ui.box(1316,699,564,87,locked ? WARNING : BG_SELECT);
        ui.text(locked ? "STONES PROTECTED" : "TAKEOUTS ALLOWED",
                1336,724,395,1.03f,locked ? BG : SELECT);
        if(locked)
            ui.text(number(delivery)+" / 3",1859,724,110,1.03f,BG,Align::Right);
        ui.text(locked ? "Keep ringed stones in play until delivery 4." :
                phase==Phase::Result && delivery==4 ? "The next throw is delivery 4." :
                ice.contact && moving ? "Sweeping ends on contact." : "Sweep for more glide and less curl.",
                1336,763,523,.78f,locked ? BG : TEXT);
    }
    const float y=showRule ? 792 : 713;
    ui.box(1316,y,564,showRule ? 68 : 125,ice.sweeping ? BG_SELECT : BG_PANEL);
    const float hintY=y+(showRule ? 7 : 15);
    hints.render(m_frameId,font,1336,hintY,25,{{SDLK_SPACE,SDL_GAMEPAD_BUTTON_SOUTH,"hold to sweep"}});
    if(canReplay()) hints.render(m_frameId,font,1650,hintY,25,{{SDLK_R,SDL_GAMEPAD_BUTTON_NORTH,"replay"}});
    if(!showRule) ui.text(ice.contact && moving ? "Sweeping ends on contact." : "Slightly more glide and less curl.",
                          1340,806,511,.82f,TEXT_DIM);
}

void Match::renderReplay()
{
    const UI::Canvas ui{m_frameId,font,10}, big{m_frameId,large,10};
    ui.box(1316,202,564,413,BG_PANEL);
    ui.text("SHOT REPLAY",1346,257,500,.87f,SELECT);
    big.text(sides[last.side].name,1346,332,498,.85f,colors[last.side]);
    ui.text(replayStep==last.sweeps.size() ? (last.foul ? "Protected stone removed" : "Delivery complete") :
            playback.sweeping ? "Sweeping" : playback.contact ? "Contact" : "Sliding",1346,402,490,1.03f);
    ui.box(1346,462,504,8,LINE);
    ui.box(1346,462,504.f*replayStep/last.sweeps.size(),8,SELECT);
    hints.render(m_frameId,font,1346,514,25,{{SDLK_R,SDL_GAMEPAD_BUTTON_NORTH,"return to game"}});
}

void Match::renderFinish()
{
    const UI::Canvas ui{m_frameId,font,10}, big{m_frameId,large,10};
    const int win = sides[1].score > sides[0].score ? 1 : 0;
    const float y = 260+28*std::max(0.f,1-4*age);
    ui.box(1316,y-107,564,530,BG_PANEL);
    ui.box(1316,y-107,564,6,colors[win]);
    ui.text(sideCount == 1 ? "PRACTICE COMPLETE" : "MATCH WINNER",1598,y-44,500,.92f,SELECT,Align::Center);
    big.text(sides[win].name,1598,y+36,508,.91f,colors[win],Align::Center);
    ui.text(sideCount == 1 ? number(sides[0].score)+" points" : number(sides[win].score)+"  -  "+number(sides[1-win].score),
            1598,y+126,450,1.52f,TEXT,Align::Center);
    for(int i=0;i<2;++i)
    {
        const float top = y+201+96*i;
        ui.box(1350,top,496,75,menu == i ? SELECT : BG_RAISED);
        ui.text(i ? "Main menu" : "Play again",1598,top+37,430,1.05f,menu == i ? BG : TEXT,Align::Center);
    }
    hints.render(m_frameId,font,1375,734,25,{{SDLK_UP,SDL_GAMEPAD_BUTTON_DPAD_UP,"select"},
                                             {SDLK_RETURN,SDL_GAMEPAD_BUTTON_SOUTH,"confirm"}});
    if(canReplay()) hints.render(m_frameId,font,1375,805,25,{{SDLK_R,SDL_GAMEPAD_BUTTON_NORTH,"replay last shot"}});
}

void Match::render()
{
    if(phase == Phase::SetupError)
    {
        const UI::Canvas ui{m_frameId,font,10};
        ui.text(mode == Mode::Teams ? "Curling needs two teams with players." : "Choose exactly two players or select Practice.",
                960,411,1540,1.65f,TEXT,Align::Center);
        ui.text("Press any key or controller button to return.",960,519,1460,1,SELECT,Align::Center);
        return;
    }
    renderScores();
    if(replaying) renderReplay();
    else if(phase == Phase::Finished) renderFinish();
    else renderControls();
    renderIce(replaying ? playback : ice);
}
}
