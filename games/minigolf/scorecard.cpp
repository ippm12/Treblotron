#include "minigolf.hpp"
#include "game_lib/high_scores.hpp"
#include "game_lib/ui.hpp"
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
constexpr Color felt = Palette::BG, green = Palette::BG_SELECT, gold = Palette::WARNING;
constexpr Color paper{252,250,240}, ink = Palette::BG, muted = Palette::TEXT_DIM;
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
        const UI::Canvas ui{frame, size > 28 ? large : font, 200};
        ui.text(value, left ? x : x + width / 2, cy, width, size / (size > 28 ? 64.f : 28.f),
                color, left ? UI::Align::Left : UI::Align::Center);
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
        box(rect.x,rect.y,rect.w,rect.h,selected ? Palette::SELECT : green);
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

std::string MiniGolfGame::recordMode(std::optional<int> hole) const
{
    // Keep the existing round key byte-for-byte so older totals still match.
    // Individual holes use their course number, even in a wrapped 7-3 round.
    std::string mode = m_course.name;
    if(hole)
    {
        const int number = (m_options.startHole + *hole) % HOLES_PER_GAME + 1;
        mode += "   /   Hole " + std::to_string(number) + "   /   Par " + std::to_string(m_course.holes[*hole].par);
    }
    else
    {
        int par = 0;
        for(int h = 0; h < m_options.holeCount; ++h) par += m_course.holes[h].par;
        const int last = (m_options.startHole + m_options.holeCount - 1) % HOLES_PER_GAME + 1;
        mode += "   /   Holes " + std::to_string(m_options.startHole + 1) +
                "-" + std::to_string(last) + "   /   Par " + std::to_string(par);
    }
    mode += m_options.teams == TeamMode::Individual ? "   /   Individual" :
            m_options.teams == TeamMode::Scramble ? "   /   Scramble" : "   /   Alternate shot";
    if(!m_options.ballCollisions) mode += "   /   No collisions";
    return mode;
}

bool MiniGolfGame::validHoleRecord(size_t player, size_t hole) const
{
    const auto& p = m_players[player];
    // A pickup at the stroke cap counts in the round but isn't a holed putt.
    return scorePosted(player, hole) && p.strokes[hole] > 0 &&
           (p.strokes[hole] < STROKE_CAP || p.holedOut[hole]);
}

void MiniGolfGame::loadCourseRecords()
{
    m_previousRecords = {};
    m_recordsSaved = true;
    std::vector<HighScores::Board> boards;
    m_recordsReadable = HighScores::load(boards);
    if(!m_recordsReadable) return;
    auto best = [&](HighScores::Metric metric, const std::string& mode) -> BestScore {
        for(const auto& board : boards)
        {
            if(board.metric != metric || board.courseId != m_course.id || board.mode != mode) continue;
            const auto& first = board.entries.front(); // lowest, then earliest date
            return {first.value, first.name};
        }
        return {};
    };
    for(int h = 0; h < m_options.holeCount; ++h)
        m_previousRecords.holes[h] = best(HighScores::Metric::GolfHole, recordMode(h));
    m_previousRecords.round = best(HighScores::Metric::GolfStrokes, recordMode());
}

void MiniGolfGame::saveCourseRecords()
{
    // Commit once at hole transition. Resubmit all posted holes on the last
    // transition so a transient write failure can be recovered with the round.
    const bool final = m_currentHole + 1 == m_options.holeCount;
    std::vector<HighScores::Board> results;
    for(int h = final ? 0 : m_currentHole; h <= m_currentHole; ++h)
    {
        HighScores::Board board{HighScores::Metric::GolfHole, recordMode(h), {}, m_course.id};
        for(size_t i = 0; i < m_players.size(); ++i)
            if(validHoleRecord(i, h))
                board.entries.push_back({competitorName(i), m_players[i].strokes[h]});
        if(!board.entries.empty()) results.push_back(std::move(board));
    }
    if(final)
    {
        HighScores::Board board{HighScores::Metric::GolfStrokes, recordMode(), {}, m_course.id};
        for(size_t i = 0; i < m_players.size(); ++i)
        {
            const auto score = roundScore(i);
            if(score.completed == m_options.holeCount)
                board.entries.push_back({competitorName(i), score.strokes});
        }
        if(board.entries.size() == m_players.size()) results.push_back(std::move(board));
    }
    if(!results.empty())
        m_recordsSaved = HighScores::record(results) && (final || m_recordsSaved);
}

MiniGolfGame::CourseRecords MiniGolfGame::courseRecords() const
{
    // Keep the pre-round snapshot intact to distinguish broken and tied
    // records on the final card. The live card never reads the score file.
    auto records = m_previousRecords;
    for(size_t i = 0; i < m_players.size(); ++i)
    {
        auto consider = [&](BestScore& record, int strokes) {
            if(!record.strokes || strokes < record.strokes)
                record = {strokes, competitorName(i)};
        };
        for(int h = 0; h < m_options.holeCount; ++h)
            if(validHoleRecord(i, h)) consider(records.holes[h], m_players[i].strokes[h]);
        const auto score = roundScore(i);
        if(score.completed == m_options.holeCount) consider(records.round, score.strokes);
    }
    return records;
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
    CardPainter{getFrameId(),m_fontId,m_largeFontId}.toggle(false);
    if(m_phase == Phase::ScrambleChoice) return;
    std::vector<ScoreboardEntry> entries;
    for(size_t i=0;i<m_players.size();++i) {
        auto& entry=entries.emplace_back();
        entry.name=competitorName(i);
        const auto score=roundScore(i);
        entry.value=toPar(score.relative);
        entry.marker=m_players[i].ballColor;
        entry.detailText="This hole  " + std::to_string(m_players[i].strokes[m_currentHole])
                        + "     Thru " + std::to_string(score.completed);
    }
    renderScoreboardPanel(getFrameId(),m_fontId,entries,m_currentPlayer,"TO PAR");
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
    const auto records = courseRecords();
    const float row=std::min(100.f,396.f/scores.size());
    const float top=150+(396-row*scores.size())/2;
    const float recordY=top+114, first=recordY+70, bottom=first+row*scores.size();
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

    // Show the best real round alongside the independent bests for each hole.
    constexpr Color teal{9,116,101};
    paint.box(left,recordY,right-left,70,Palette::BG_RAISED);
    paint.box(left,recordY,6,70,Palette::SELECT);
    paint.label("Course record",left+32,recordY+23,280,28,Palette::SELECT,true);
    paint.label("Total from one round",left+32,recordY+51,280,21,muted,true);
    auto recordCell = [&](float x, float w, const BestScore& record) {
        if(!m_recordsReadable || !record.strokes) {
            paint.label("–",x,recordY+35,w,27,muted);
            return;
        }
        paint.label(std::to_string(record.strokes),x,recordY+22,w,29,Palette::SELECT);
        paint.label(record.holder,x+5,recordY+51,w-10,21,paper);
    };
    for(int h=0;h<holes;++h) recordCell(grid+h*cell,cell,records.holes[h]);
    recordCell(totals,144,records.round);
    if(m_recordsReadable && records.round.strokes) {
        paint.label(std::to_string(holes),1578,recordY+35,106,26,paper);
        paint.label(toPar(records.round.strokes-par),1684,recordY+35,152,33,Palette::SELECT);
    }

    auto badge = [&](float x,float y,bool tied,Color background) {
        paint.shape(ShapeType::Circle,x,y,15,0,teal);
        if(tied) paint.shape(ShapeType::Circle,x,y,9,0,background);
    };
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
                if(m_recordsReadable && validHoleRecord(i,h) && records.holes[h].strokes==strokes)
                    badge(x+cell/2+43,cy,strokes==m_previousRecords.holes[h].strokes,background);
                paint.label(std::to_string(strokes),x,cy,cell,31,delta<0 ? red : delta>0 ? blue : ink);
            } else if(h==m_currentHole && strokes>0) {
                paint.label(std::to_string(strokes)+"*",x,cy,cell,28,{91,110,104});
            }
        }
        paint.label(std::to_string(score.strokes),totals,cy,144,31,ink);
        if(m_recordsReadable && score.completed==holes && score.strokes==records.round.strokes)
            badge(totals+119,cy,score.strokes==m_previousRecords.round.strokes,background);
        paint.label(std::to_string(score.completed),1578,cy,106,26,ink);
        paint.label(toPar(score.relative),1684,cy,152,37,score.relative<0 ? red : score.relative>0 ? blue : ink);
        paint.box(left,y,right-left,1,{184,202,188});
    }
    auto rule=[&](float x){
        paint.box(x,top+60,1,54,{184,202,188});
        paint.box(x,recordY,1,70,Palette::LINE);
        paint.box(x,first,1,bottom-first,{184,202,188});
    };
    for(int h=0;h<holes;++h) rule(grid+h*cell);
    for(int c=0;c<3;++c) rule(columns[c]);

    const float legend=bottom+32;
    paint.box(left,bottom,right-left,64,paper);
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
    if(!m_recordsReadable || !m_recordsSaved) {
        paint.label(!m_recordsReadable ? "Records unavailable" : "Could not save records",
                    left,842,540,25,Palette::WARNING,true);
    } else {
        badge(100,842,false,felt);
        badge(330,842,true,felt);
        paint.label("New record",122,842,191,24,muted,true);
        paint.label("Tied record",352,842,191,24,muted,true);
    }
    if(final) {
        paint.button(restartButton,"Restart",m_gameOverCursor==0);
        paint.button(menuButton,"Main menu",m_gameOverCursor==1);
    } else {
        paint.label("Hold to peek or tap to toggle",615,836,685,24,muted);
        paint.toggle(true);
    }
}
} // namespace MiniGolf
