#include "minigolf.hpp"
#include "game_lib/high_scores.hpp"
#include "game_lib/components/render_shape.hpp"
#include "game_lib/components/render_text.hpp"
#include "game_lib/game_helpers.hpp"
#include "frame/render_queue.hpp"
#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>
#include <algorithm>
#include <numeric>

namespace MiniGolf {
namespace {
constexpr Color felt{15,48,44}, green{29,82,70}, gold{255,213,111};
constexpr Color paper{252,250,240}, ink{26,53,51}, muted{173,208,193};
constexpr Color red{179,55,48}, blue{42,81,139};
constexpr SDL_FRect cardButton{GameLayout::RIGHT_PANEL_X,810,GameLayout::RIGHT_PANEL_W,52};
constexpr SDL_FRect restartButton{660,812,288,62}, menuButton{972,812,288,62};

std::string toPar(int value)
{
    if(!value) return "E";
    return (value>0 ? "+" : "") + std::to_string(value);
}

// Queue in paint order on one layer above the course and scramble panel.
struct CardPainter {
    FrameID frame;
    FontID font, large;

    void shape(ShapeType type, float x, float y, float w, float h, Color color) const
    {
        auto s=std::make_shared<RenderShape>();
        s->m_type=type; s->m_color=color; s->m_z=200;
        s->m_x=x; s->m_y=y; s->m_width=w; s->m_height=h;
        renderQueueAdd(frame,s);
    }

    void box(float x,float y,float w,float h,Color color) const
    {
        shape(ShapeType::Box,x,y,w,h,color);
    }

    void label(const std::string& value,float x,float cy,float width,float size,Color color,
               bool left=false) const
    {
        if(value.empty()) return;
        const auto id=size>28 ? large : font;
        auto* face=getFont(id);
        int w=0,h=0;
        if(!face || !TTF_GetStringSize(face,value.c_str(),0,&w,&h) || !w) return;
        const float scale=std::min(size/(size>28 ? 64.f : 28.f),width/w);
        auto t=std::make_shared<RenderText>();
        t->m_fontId=id; t->m_text=value; t->m_color=color; t->m_z=200;
        t->m_scaleX=t->m_scaleY=scale; t->m_rotation=0;
        t->m_x=x+(left ? 0 : (width-w*scale)/2); t->m_y=cy-h*scale/2;
        renderQueueAdd(frame,t);
    }

    void mark(float x,float y,int delta,Color background,float diameter) const
    {
        if(!delta) return;
        const auto stamp=[&](float d,Color color) {
            if(delta<0) shape(ShapeType::Circle,x,y,d,0,color);
            else box(x-d/2,y-d/2,d,d,color);
        };
        const float line=diameter>40 ? 3.f : 2.f;
        // Draw the outer border first so the inner cutout stays visible.
        for(int ring=std::min(2,std::abs(delta))-1;ring>=0;--ring) {
            const float d=diameter+ring*4*line;
            stamp(d,delta<0 ? red : blue);
            stamp(d-2*line,background);
        }
    }

    void button(SDL_FRect rect,const std::string& name,bool selected) const
    {
        box(rect.x,rect.y,rect.w,rect.h,selected ? gold : green);
        label(name,rect.x,rect.y+rect.h/2,rect.w,27,selected ? ink : paper);
    }

    void toggle(bool open) const
    {
        const bool pad=getLastInputDevice()==InputDevice::Gamepad;
        button(cardButton,(open ? "Close scorecard     " : "Scorecard     ")+
               std::string(pad ? "[ Y ]" : "[ Tab ]"),false);
    }
};
}

bool MiniGolfGame::scorePosted(size_t player,size_t hole) const
{
    if(!m_players[player].finishedHole[hole]) return false;
    // A scramble attempt only counts once the team selects its result.
    return hole!=m_currentHole || m_options.teams!=TeamMode::Scramble ||
           player>=m_teams.size() || !m_teams[player].attemptStarted;
}

MiniGolfGame::RoundScore MiniGolfGame::roundScore(size_t player) const
{
    RoundScore score;
    for(size_t h=0;h<m_options.holeCount;++h) {
        if(!scorePosted(player,h)) continue;
        const int strokes=m_players[player].strokes[h];
        score.strokes+=strokes;
        score.relative+=strokes-m_course.holes[h].par;
        ++score.completed;
    }
    return score;
}

void MiniGolfGame::saveRoundScores() const
{
    int par = 0;
    for(int h = 0; h < m_options.holeCount; ++h) par += m_course.holes[h].par;
    const int last = (m_options.startHole + m_options.holeCount - 1) % HOLES_PER_GAME + 1;
    auto mode = m_course.name + "   /   Holes " + std::to_string(m_options.startHole + 1) +
                "-" + std::to_string(last) + "   /   Par " + std::to_string(par);
    mode += m_options.teams == TeamMode::Individual ? "   /   Individual" :
            m_options.teams == TeamMode::Scramble ? "   /   Scramble" : "   /   Alternate shot";
    if(!m_options.ballCollisions) mode += "   /   No collisions";

    HighScores::Board board{HighScores::Metric::GolfStrokes, mode, {}, m_course.id};
    for(size_t i = 0; i < m_players.size(); ++i)
    {
        const auto score = roundScore(i);
        if(score.completed != m_options.holeCount) return;
        board.entries.push_back({competitorName(i), score.strokes});
    }
    HighScores::record({board});
}

void MiniGolfGame::scorecardInput(bool pressed)
{
    if(m_phase==Phase::GameOver) return;
    if(pressed) {
        if(m_scorecardPressedAt) return; // Ignore keyboard repeat.
        m_scorecardPressedAt=SDL_GetTicks();
        m_scorecardOpen=!m_scorecardOpen;
    } else if(m_scorecardPressedAt) {
        if(SDL_GetTicks()-*m_scorecardPressedAt>=350) m_scorecardOpen=false;
        m_scorecardPressedAt.reset();
    }
}

bool MiniGolfGame::handleScorecardClick(float x,float y)
{
    const SDL_FPoint pt{x,y};
    if(m_phase==Phase::GameOver) {
        if(SDL_PointInRectFloat(&pt,&restartButton)) m_gameOverCursor=0;
        else if(SDL_PointInRectFloat(&pt,&menuButton)) m_gameOverCursor=1;
        else return true;
        onKeyDown(SDLK_RETURN);
        return true;
    }
    if(SDL_PointInRectFloat(&pt,&cardButton)) {
        m_scorecardOpen=!m_scorecardOpen;
        return true;
    }
    return m_scorecardOpen;
}

void MiniGolfGame::renderScorecardPanel()
{
    std::vector<ScoreboardEntry> entries;
    for(size_t i=0;i<m_players.size();++i) {
        auto& entry=entries.emplace_back();
        entry.name=competitorName(i);
        const auto score=roundScore(i);
        entry.value=toPar(score.relative);
        entry.valueColor=m_players[i].ballColor;
        entry.detailText="Hole "+std::to_string((m_options.startHole+m_currentHole)%HOLES_PER_GAME+1)
                        +": "+std::to_string(m_players[i].strokes[m_currentHole])
                        +"     Thru "+std::to_string(score.completed);
    }
    renderScoreboardPanel(getFrameId(),m_fontId,entries,m_currentPlayer);
    CardPainter{getFrameId(),m_fontId,m_largeFontId}.toggle(false);
}

void MiniGolfGame::renderScorecard()
{
    const CardPainter paint{getFrameId(),m_fontId,m_largeFontId};
    const bool final=m_phase==Phase::GameOver;
    const int holes=m_options.holeCount;
    const int par=std::accumulate(m_course.holes.begin(),m_course.holes.begin()+holes,0,
        [](int sum,const CourseHole& h){return sum+h.par;});
    std::vector<RoundScore> scores;
    for(size_t i=0;i<m_players.size();++i) scores.push_back(roundScore(i));
    if(scores.empty()) return;
    const auto best=std::min_element(scores.begin(),scores.end(),
        [](const RoundScore& a,const RoundScore& b){return a.relative<b.relative;});
    const auto winners=std::count_if(scores.begin(),scores.end(),
        [&](const RoundScore& s){return s.relative==best->relative;});

    paint.box(0,0,1920,GameLayout::BAR_Y,felt);
    paint.box(0,0,1920,6,gold);
    paint.label(final ? "FINAL SCORECARD" : "MINI GOLF",84,42,700,23,gold,true);
    std::string title="Scorecard";
    if(final) title=winners>1 ? "Tie for first" : competitorName(best-scores.begin())+" wins!";
    paint.label(title,82,98,1000,56,paper,true);
    paint.label(m_course.name,1140,76,490,33,paper);
    paint.label(std::to_string(holes)+" holes   /   Par "+std::to_string(par),1140,114,490,24,muted);
    paint.box(1660,60,176,72,green);
    paint.label(final ? toPar(best->relative) : "Hole "+std::to_string((m_options.startHole+m_currentHole)%HOLES_PER_GAME+1),
                1660,96,176,34,gold);

    constexpr float left=84, grid=414, totals=1434, right=1836;
    const float cell=(totals-grid)/holes;
    const float row=std::min(100.f,444.f/scores.size());
    const float top=154+(444-row*scores.size())/2;
    const float first=top+114, bottom=first+row*scores.size();
    const float columns[]={totals,1578,1684,right};
    const char* headings[]={"Strokes","Thru","To par"};
    paint.box(left,top,right-left,60,green);
    paint.box(left,top+60,right-left,54,{200,224,207});
    paint.label(m_teams.empty() ? "Player" : "Team",left+32,top+30,280,26,paper,true);
    paint.label("Par",left+32,top+87,280,26,ink,true);
    for(int c=0;c<3;++c)
        paint.label(headings[c],columns[c],top+30,columns[c+1]-columns[c],24,paper);
    paint.label(std::to_string(par),totals,top+87,144,28,ink);
    for(int h=0;h<holes;++h) {
        const float x=grid+h*cell;
        const bool current=!final && h==m_currentHole;
        if(current) paint.box(x,top,cell,60,gold);
        paint.label(std::to_string((m_options.startHole+h)%HOLES_PER_GAME+1),x,top+30,cell,30,current ? ink : paper);
        paint.label(std::to_string(m_course.holes[h].par),x,top+87,cell,26,ink);
    }

    for(size_t i=0;i<scores.size();++i) {
        const auto& score=scores[i];
        const auto& player=m_players[i];
        const float y=first+i*row, cy=y+row/2;
        const bool winner=final && score.relative==best->relative;
        const Color background=winner ? Color{255,237,185} :
            (!final && i==m_currentPlayer) ? Color{219,241,225} : i%2 ? Color{239,242,232} : paper;
        paint.box(left,y,right-left,row,background);
        paint.shape(ShapeType::Circle,left+32,cy,28,0,ink);
        paint.shape(ShapeType::Circle,left+32,cy,23,0,player.ballColor);
        paint.label(competitorName(i),left+60,cy,grid-left-78,32,ink,true);
        for(int h=0;h<holes;++h) {
            const int strokes=player.strokes[h];
            const float x=grid+h*cell;
            if(scorePosted(i,h)) {
                const int delta=strokes-m_course.holes[h].par;
                paint.mark(x+cell/2,cy,delta,background,48);
                paint.label(std::to_string(strokes),x,cy,cell,31,delta<0 ? red : delta>0 ? blue : ink);
            } else if(h==m_currentHole && strokes>0) {
                paint.label(std::to_string(strokes)+"*",x,cy,cell,28,{91,110,104});
            }
        }
        paint.label(std::to_string(score.strokes),totals,cy,144,31,ink);
        paint.label(std::to_string(score.completed),1578,cy,106,26,ink);
        paint.label(toPar(score.relative),1684,cy,152,37,score.relative<0 ? red : score.relative>0 ? blue : ink);
        paint.box(left,y,right-left,1,{184,202,188});
    }
    auto rule=[&](float x){paint.box(x,top+60,1,bottom-top-60,{184,202,188});};
    for(int h=0;h<holes;++h) rule(grid+h*cell);
    for(int c=0;c<3;++c) rule(columns[c]);

    const float legend=bottom+36;
    paint.box(left,bottom,right-left,72,paper);
    paint.box(left,bottom,right-left,2,{169,191,176});
    const auto key=[&](float x,int delta,const char* text) {
        paint.mark(x,legend,delta,paper,26);
        paint.label(text,x+30,legend,310,23,ink,true);
    };
    key(130,-2,"Eagle or better");
    key(398,-1,"Birdie");
    key(582,1,"Bogey");
    key(774,2,"Double bogey or worse");
    paint.label(final ? "Gold highlights first place" : "*  In progress, excluded from totals",
                1265,legend,550,23,ink);
    if(final) {
        paint.button(restartButton,"Restart",m_gameOverCursor==0);
        paint.button(menuButton,"Main menu",m_gameOverCursor==1);
    } else {
        paint.label("Hold to peek or tap to toggle",84,836,680,24,muted,true);
        paint.toggle(true);
    }
}
} // namespace MiniGolf
