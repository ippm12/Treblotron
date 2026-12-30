// Cricket's scoreboard and per-dart feedback.
#include "cricket.hpp"
#include "game_lib/ui.hpp"
#include "players/players.hpp"
#include <SDL3/SDL_render.h>
#include <algorithm>
#include <array>
#include <cmath>

namespace
{
constexpr float strokeSeconds = .11f; // Matches the delay between slash and cross sounds.
constexpr float ringSeconds = .34f;
constexpr float pointsSeconds = .78f;
constexpr float labelSeconds = 1.05f;

Color mix(Color a, Color b, float t)
{
    auto channel = [t](int x, int y) { return static_cast<uint8_t>(x + (y-x)*t); };
    return {channel(a.r,b.r), channel(a.g,b.g), channel(a.b,b.b)};
}

// The whole grid is a single draw. Keep its geometry between hits and
// rebuild only while strokes, closing rings or row fades are changing.
class ChalkGrid final : public RenderObject
{
    std::vector<SDL_Vertex> vertices;

    void quad(SDL_FPoint a, SDL_FPoint b, SDL_FPoint c, SDL_FPoint d, Color color)
    {
        const SDL_FColor ink{color.r/255.f, color.g/255.f, color.b/255.f, 1.f};
        for(auto p : {a,b,c,a,c,d}) vertices.push_back({p, ink, {}});
    }

    // Each diagonal grows from the end where the chalk first touches down.
    void slash(float x, float y, float direction, float progress, Color ink)
    {
        if(progress <= 0) return;
        const float x1 = x-11, y1 = y+direction*14;
        const float x2 = x1+22*progress, y2 = y1-direction*28*progress;
        quad({x1-1.7f,y1-direction*1.3f}, {x1+1.7f,y1+direction*1.3f},
             {x2+1.4f,y2+direction*1.1f}, {x2-1.4f,y2-direction*1.1f}, ink);
    }

    void arc(float x, float y, float radius, float width, float progress, Color ink)
    {
        constexpr int sides = 36;
        static const auto unit = [] {
            std::array<SDL_FPoint, sides+1> points{};
            for(int i = 0; i <= sides; ++i)
            {
                const float angle = 6.2831853f*i/sides;
                points[i] = {std::sin(angle), -std::cos(angle)};
            }
            return points;
        }();
        auto at = [&](SDL_FPoint p, float r) { return SDL_FPoint{x+p.x*r, y+p.y*r}; };
        const float end = sides*progress;
        for(int i = 0; i < sides && i < end; ++i)
        {
            const auto a = unit[i];
            auto b = unit[i+1];
            if(end < i+1)
            {
                b.x = a.x+(b.x-a.x)*(end-i);
                b.y = a.y+(b.y-a.y)*(end-i);
            }
            quad(at(a,radius), at(b,radius), at(b,radius-width), at(a,radius-width), ink);
        }
    }

public:
    ChalkGrid()
    {
        m_x = m_y = 0;
        m_z = GameLayout::SIDEBAR_Z+1;
    }

    void mark(float x, float y, int count, float remaining, Color closedColor,
              float dim, Color background)
    {
        count = std::min(3, count);
        const float pending = std::max(0.f, remaining - (count == 3 ? ringSeconds : 0.f));
        const float progress = count - pending/strokeSeconds;
        const Color ink = mix(progress > 2 ? closedColor : Palette::TEXT, Palette::TEXT_MUTED, dim);
        slash(x, y, 1, std::min(1.f, progress), ink);
        slash(x, y, -1, std::min(1.f, progress-1), ink);
        if(progress <= 2) return;
        arc(x, y, 22, 3.6f, progress-2, ink);
        if(remaining > 0 && remaining <= ringSeconds)
        {
            const float t = 1 - remaining/ringSeconds;
            arc(x, y, 23 + 9*t, 3.f-2*t, 1, mix(Palette::SELECT, background, t));
        }
    }

    Status render(FrameID frame) const override
    {
        if(vertices.empty()) return STATUS_OK;
        return SDL_RenderGeometry(getFrameRenderer(frame), nullptr, vertices.data(),
                                  static_cast<int>(vertices.size()), nullptr, 0)
            ? STATUS_OK : STATUS_ERROR_LIB_CALL;
    }
};
}

void CricketGame::updateAnimations(float deltaTime)
{
    auto tick = [deltaTime](float& timer) { timer = std::max(0.f, timer-deltaTime); };
    tick(m_hitTime);
    for(auto& player : m_players)
    {
        tick(player.pointsTime);
        for(auto& timer : player.chalkTime)
        {
            if(timer <= 0) continue;
            tick(timer);
            m_chalk.reset();
        }
    }
}

void CricketGame::awardPoints(CricketPlayerState& recipient, int points)
{
    recipient.score += points;
    // Combine a burst of darts into one readable total on each affected row.
    recipient.floatingPoints = points + (recipient.pointsTime > 0 ? recipient.floatingPoints : 0);
    recipient.pointsTime = pointsSeconds;
}

void CricketGame::animateHit(int target, int previous, int multiplier, int points)
{
    auto& player = m_players[m_currentPlayerIndex];
    const int count = std::min<int>(3, player.marks[target]);
    const int gained = count - std::min(3, previous);
    if(gained > 0)
    {
        // Append only missing strokes. Three singles in one update must
        // draw the same slash, cross and circle as a treble from zero.
        player.chalkTime[target] += gained*strokeSeconds + (count == 3 ? ringSeconds : 0.f);
        m_chalk.reset();
    }

    const auto number = m_targets[target];
    if(number == 0) m_hitLabel = multiplier == 2 ? "Inner bull" : "Outer bull";
    else
    {
        constexpr const char* kinds[] = {"", "Single ", "Double ", "Treble "};
        m_hitLabel = kinds[multiplier] + std::to_string(number);
    }
    if(isNumberClosedByAll(target)) m_hitResult = "Off the board";
    else if(points > 0) m_hitResult = m_scoring == CricketScoring::CutThroat ? "Cut-throat" : "Scored";
    else if(!gained) m_hitResult = "Already closed";
    else if(count == 3) m_hitResult = m_firstToClose[target] == m_currentPlayerIndex ? "First close" : "Closed";
    else m_hitResult = count == 1 ? "1 mark" : "2 marks";
    m_hitTime = labelSeconds;
}


void CricketGame::renderMarksScoreboard()
{
    const UI::Canvas ui{getFrameId(), m_fontId, GameLayout::SIDEBAR_Z};
    const UI::Canvas large{getFrameId(), m_largeFontId, GameLayout::SIDEBAR_Z};
    const float col = 390.f / std::max<size_t>(1, m_players.size());
    large.text("Cricket", 40, 75, 262, .66f);
    ui.text(m_scoring == CricketScoring::Standard ? "Standard" :
            m_scoring == CricketScoring::CutThroat ? "Cut-throat" : "No score",
            498, 80, 187, .95f, Palette::SELECT, UI::Align::Right);
    ui.box(34, 143, 470, 622, Palette::BG_PANEL);
    ui.box(114 + col * m_currentPlayerIndex, 143, col, 622, Palette::BG_SELECT);
    ui.box(114 + col * m_currentPlayerIndex, 143, col, 5, Palette::SELECT);
    for(size_t i = 0; i < m_players.size(); ++i)
    {
        const auto& name = m_teamsMode ? m_turnTracker.teamName(i) : getPlayerName(getPlayerByIndex(i));
        ui.text(name, 114 + col * (i + .5f), 185, col - 9, .86f,
                i == m_currentPlayerIndex ? Palette::SELECT : Palette::TEXT_DIM, UI::Align::Center);
    }
    auto grid = m_chalk ? nullptr : std::make_shared<ChalkGrid>();
    for(int t = 0; t < CRICKET_NUM_TARGETS; ++t)
    {
        const float y = 258 + t * 78;
        float dim = 0;
        if(isNumberClosedByAll(t))
        {
            // Let the final circle finish, then fade the entire row.
            float remaining = 0;
            for(const auto& player : m_players) remaining = std::max(remaining, player.chalkTime[t]);
            dim = std::clamp(1.f - remaining/ringSeconds, 0.f, 1.f);
        }
        const Color row = mix(Palette::BG_PANEL, Palette::BG, dim);
        const Color active = mix(Palette::BG_SELECT, Palette::BG, dim);
        if(dim > 0)
        {
            ui.box(34, y-39, 470, 78, row);
            ui.box(114 + col*m_currentPlayerIndex, y-39, col, 78, active);
        }
        ui.box(34, y-39, 470, 1, Palette::LINE);
        ui.text(m_targets[t] ? std::to_string(m_targets[t]) : "Bull", 74, y, 65, 1.1f,
                mix(Palette::TEXT, Palette::TEXT_MUTED, dim), UI::Align::Center);
        if(!grid) continue;
        for(size_t i = 0; i < m_players.size(); ++i)
        {
            const auto& player = m_players[i];
            if(!player.marks[t]) continue;
            const Color closed = m_firstToClose[t] == static_cast<int>(i) ? Palette::TEAM0 : Palette::CONFIRM;
            grid->mark(114 + col*(i+.5f), y, player.marks[t], player.chalkTime[t],
                       closed, dim, i == m_currentPlayerIndex ? active : row);
        }
    }
    if(grid) m_chalk = grid;
    renderQueueAdd(getFrameId(), m_chalk);

    if(m_hitTime > 0)
    {
        const float fade = std::min(1.f, m_hitTime/.2f);
        const float y = 879 + 9*std::max(0.f, 1-(labelSeconds-m_hitTime)/.12f);
        ui.box(34, y-25, 470, 50, mix(Palette::BG, Palette::BG_RAISED, fade));
        ui.text(m_hitLabel, 50, y, 193, .95f, mix(Palette::BG, Palette::TEXT, fade));
        ui.text(m_hitResult, 488, y, 233, .91f, mix(Palette::BG, Palette::SELECT, fade), UI::Align::Right);
    }
    ui.text("First closed", 45, 817, 194, .85f, Palette::TEAM0);
    ui.text("Also closed", 490, 817, 200, .85f, Palette::CONFIRM, UI::Align::Right);
}


// ============================================================================
// Point scores (right panel)
// ============================================================================

void CricketGame::renderPointScores()
{
    uint8_t entityCount = static_cast<uint8_t>(m_players.size());
    std::vector<ScoreboardEntry> entries;
    entries.reserve(entityCount);

    for(uint8_t i = 0; i < entityCount; i++)
    {
        std::string name = m_teamsMode
            ? m_turnTracker.teamName(i)
            : getPlayerName(getPlayerByIndex(i));

        std::string scoreStr;
        Color scoreColor = Palette::TEXT;

        if(m_scoring == CricketScoring::NoScore)
        {
            uint8_t closed = 0;
            for(int t = 0; t < CRICKET_NUM_TARGETS; t++)
            {
                if(m_players[i].marks[t] >= 3) closed++;
            }
            scoreStr = std::to_string(closed) + "/7";
        }
        else
        {
            scoreStr = std::to_string(m_players[i].score);
            if(m_scoring == CricketScoring::CutThroat && m_players[i].score > 0)
            {
                scoreColor = Palette::INVALID;
            }
        }

        ScoreboardEntry entry{name, scoreStr, scoreColor};
        if(m_scoring != CricketScoring::NoScore)
        {
            int closed = 0;
            for(auto marks : m_players[i].marks) if(marks >= 3) ++closed;
            entry.detailText = std::to_string(closed) + " of 7 closed";
        }
        entries.push_back(entry);
    }

    renderScoreboardPanel(getFrameId(), m_fontId, entries, m_currentPlayerIndex,
                          m_scoring == CricketScoring::NoScore ? "CLOSED" : "POINTS");

    const UI::Canvas ui{getFrameId(), m_fontId, GameLayout::SIDEBAR_Z+2};
    for(size_t i = 0; i < m_players.size(); ++i)
    {
        const auto& p = m_players[i];
        if(p.pointsTime <= 0) continue;
        const float t = 1 - p.pointsTime/pointsSeconds;
        const float y = GameLayout::SCORE_TOP_Y + i*GameLayout::SCORE_ROW_H + 80 - 21*t;
        const Color accent = m_scoring == CricketScoring::CutThroat ? Palette::INVALID : Palette::WARNING;
        const Color bg = i == m_currentPlayerIndex ? Palette::BG_SELECT : Palette::BG_PANEL;
        ui.text("+" + std::to_string(p.floatingPoints), GameLayout::RIGHT_PANEL_X + 260, y,
                100, 1.1f, mix(bg, accent, std::min(1.f, p.pointsTime/.22f)), UI::Align::Center);
    }
}
