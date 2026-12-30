#include "minigolf.hpp"
#include "players/players.hpp"
#include "game_lib/components/render_shape.hpp"
#include "game_lib/ui.hpp"
#include "frame/render_queue.hpp"
#include <algorithm>
#include <cmath>

namespace MiniGolf {
void MiniGolfGame::configureTeams(uint8_t count)
{
    m_teams.clear();
    if(m_options.teams==TeamMode::Individual) return;
    std::vector<TeamID> ids;
    for(uint8_t i=0;i<count;++i) {
        const auto id=getPlayerTeam(getPlayerByIndex(i));
        auto found=std::find(ids.begin(),ids.end(),id);
        // Unassigned players each remain an individual team.
        if(id==INVALID_TEAM_ID || found==ids.end()) {
            ids.push_back(id);
            TeamState team;
            team.name=id==INVALID_TEAM_ID ? getPlayerName(getPlayerByIndex(i)) : getTeamName(id);
            team.members.push_back(i);
            m_teams.push_back(team);
        } else m_teams[static_cast<size_t>(found-ids.begin())].members.push_back(i);
    }
}
uint8_t MiniGolfGame::activeMember() const
{
    if(m_teams.empty() || m_currentPlayer>=m_teams.size()) return m_currentPlayer;
    const auto& team=m_teams[m_currentPlayer];
    return team.members[team.cursor%team.members.size()];
}
std::string MiniGolfGame::competitorName(size_t i) const
{
    if(!m_teams.empty() && i<m_teams.size()) return m_teams[i].name;
    const auto id=getPlayerByIndex(static_cast<uint8_t>(i));
    return id==INVALID_PLAYER_ID ? "Player "+std::to_string(i+1) : getPlayerName(id);
}
void MiniGolfGame::startTeamAttempt()
{
    if(m_teams.empty()) return;
    auto& team=m_teams[m_currentPlayer];
    auto& p=m_players[m_currentPlayer];
    p.ballColor=BALL_COLORS[activeMember()%BALL_COLORS.size()];
    if(m_options.teams!=TeamMode::Scramble || team.attemptStarted) return;
    if(team.attempts.empty()) {
        team.origin=p.shotStart;
        if(b2Body_IsValid(p.ballBody)) getBodyPositionPx(*m_world,p.ballBody,team.origin.x,team.origin.y);
        team.baseStrokes=p.strokes[m_currentHole];
    }
    p.strokes[m_currentHole]=team.baseStrokes;
    p.finishedHole[m_currentHole]=false; p.holedOut[m_currentHole]=false;
    p.shotStart=team.origin;
    p.hazardImmunity=0; p.respawnProtected=false;
    spawnBall(m_currentPlayer,team.origin);
    team.attemptStarted=true;
}
bool MiniGolfGame::finishTeamAttempt()
{
    if(m_teams.empty()) return false;
    auto& team=m_teams[m_currentPlayer];
    if(m_options.teams==TeamMode::AlternateShot) {
        team.cursor=(team.cursor+1)%team.members.size();
        return false;
    }
    if(m_options.teams!=TeamMode::Scramble) return false;
    auto& p=m_players[m_currentPlayer];
    Vec2 position=p.shotStart;
    if(p.holedOut[m_currentHole]) position=cupPosition();
    else if(b2Body_IsValid(p.ballBody)) getBodyPositionPx(*m_world,p.ballBody,position.x,position.y);
    team.attempts.push_back({position,p.strokes[m_currentHole],p.holedOut[m_currentHole],activeMember(),p.praiseFinish});
    p.praiseFinish=false;
    if(b2Body_IsValid(p.ballBody)) b2DestroyBody(p.ballBody);
    p.ballBody=b2_nullBodyId;
    p.pendingReturn=false; p.trail.clear();
    p.strokes[m_currentHole]=team.baseStrokes;
    p.finishedHole[m_currentHole]=false; p.holedOut[m_currentHole]=false;
    team.attemptStarted=false;
    ++team.attemptsTaken;
    m_throwsRemainingInTurn=0;
    if(team.attemptsTaken>=team.members.size()) {
        m_phase=Phase::ScrambleChoice;
        m_scrambleChoice=0;
    } else {
        team.cursor=(team.cursor+1)%team.members.size();
        m_phase=Phase::Aiming;
        beginNextTurn();
    }
    return true;
}
void MiniGolfGame::chooseScramble(size_t choice)
{
    if(m_phase!=Phase::ScrambleChoice || m_teams.empty()) return;
    // Physical collection must finish before accepting the next set of darts.
    auto& team=m_teams[m_currentPlayer];
    if(choice>=team.attempts.size()) return;
    const auto selected=team.attempts[choice];
    auto& p=m_players[m_currentPlayer];
    p.strokes[m_currentHole]=selected.strokes;
    p.praiseFinish=selected.praiseFinish;
    p.shotStart=selected.position;
    if(selected.holed) {
        p.holedOut[m_currentHole]=true; p.finishedHole[m_currentHole]=true;
    } else {
        spawnBall(m_currentPlayer,selected.position);
        p.finishedHole[m_currentHole]=selected.strokes>=STROKE_CAP;
    }
    team.attempts.clear(); team.attemptsTaken=0; team.attemptStarted=false;
    team.cursor=(team.cursor+1)%team.members.size();
    m_committingScramble=true;
    endCurrentTurn();
}
void MiniGolfGame::onMouseClick(float x,float y,uint8_t button)
{
    if(button!=1 || handleScorecardClick(x,y)) return;
    if(m_phase!=Phase::ScrambleChoice || x<COURSE_VIEW_W+20 || x>1900) return;
    const int choice=static_cast<int>((y-180)/72);
    if(y>=180 && choice>=0 && static_cast<size_t>(choice)<m_teams[m_currentPlayer].attempts.size())
        chooseScramble(static_cast<size_t>(choice));
}
void MiniGolfGame::renderScramble()
{
    if(m_options.teams!=TeamMode::Scramble || m_teams.empty()) return;
    const auto fid=getFrameId();
    const auto& team=m_teams[m_currentPlayer];
    for(size_t i=0;i<team.attempts.size();++i) {
        const auto& a=team.attempts[i];
        float x,y; m_camera.worldToScreen(a.position.x,a.position.y,x,y);
        auto ring=std::make_shared<RenderShape>();
        ring->m_type=ShapeType::Circle; ring->m_x=x; ring->m_y=y;
        ring->m_width=2*BALL_RADIUS_PX; ring->m_height=0; ring->m_rotation=0;
        ring->m_color=BALL_COLORS[a.member%BALL_COLORS.size()]; ring->m_z=CourseLayer::Ball+2;
        renderQueueAdd(fid,ring);
        UI::Canvas{fid,m_fontId,CourseLayer::Ball+2}.text(std::to_string(i+1),x,y,28,1,
            Palette::TEXT,UI::Align::Center);
    }
    if(m_phase!=Phase::ScrambleChoice) return;
    const UI::Canvas ui{fid, m_fontId, 150};
    constexpr float x = COURSE_VIEW_W + 25;
    ui.box(COURSE_VIEW_W, 0, 1920-COURSE_VIEW_W, GameLayout::BAR_Y, Palette::BG);
    ui.text("Choose a scramble result", x, 60, 448, 1.1f);
    ui.text(team.name, x, 112, 448, .95f, Palette::SELECT);
    for(size_t i=0; i<team.attempts.size(); ++i)
    {
        const auto& a=team.attempts[i];
        std::string name=getPlayerName(getPlayerByIndex(a.member));
        if(name.empty()) name="Player "+std::to_string(a.member+1);
        const float y = 180 + 72*i;
        ui.row(x, y, 450, 67, i==m_scrambleChoice);
        ui.text(std::to_string(i+1)+". "+name, x+20, y+20, 410, 1, BALL_COLORS[a.member%BALL_COLORS.size()]);
        ui.text(std::to_string(a.strokes-team.baseStrokes)+" strokes"+(a.holed ? " - Holed!" : ""),
                x+54, y+51, 375, .75f, Palette::TEXT_DIM);
    }
    ui.text("Up/Down + Enter, or click a result", x, 690, 446, .8f, Palette::TEXT_DIM);
    ui.text("Numbered markers show saved results.", x, 730, 446, .78f, Palette::TEXT_DIM);
}
}
