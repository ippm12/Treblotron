#include "games/main_menu.hpp"
#include "game_lib/components/render_shape.hpp"
#include "game_lib/components/render_text.hpp"
#include "game_lib/palette.hpp"
#include "frame/render_queue.hpp"
#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>
#include <algorithm>

namespace
{
constexpr size_t rowsPerPage = 7;

size_t pages(const HighScores::Board& board)
{
    return (board.entries.size() + rowsPerPage - 1) / rowsPerPage;
}
}

void MainMenu::handleHighScoresKey(uint32_t keycode)
{
    if(keycode == SDLK_ESCAPE)
    {
        m_state = MenuState::CardGrid;
        return;
    }
    if(m_boards.empty()) return;
    const size_t count = m_boards.size();
    if(keycode == SDLK_LEFT || keycode == SDLK_RIGHT)
    {
        m_boardIndex = (m_boardIndex + (keycode == SDLK_LEFT ? count - 1 : 1)) % count;
        m_boardPage = 0;
    }
    const auto pageCount = pages(m_boards[m_boardIndex]);
    if(keycode == SDLK_UP) m_boardPage = (m_boardPage + pageCount - 1) % pageCount;
    if(keycode == SDLK_DOWN) m_boardPage = (m_boardPage + 1) % pageCount;
}

void MainMenu::renderHighScores()
{
    const auto frame = getFrameId();
    auto label = [&](const std::string& value, float x, float y, float width, Color color,
                     float scale = 1.0f, bool title = false) {
        const auto font = title ? m_titleFontId : m_smallFontId;
        int w = 0, h = 0;
        if(!TTF_GetStringSize(getFont(font), value.c_str(), 0, &w, &h) || w <= 0) return;
        scale = std::min(scale, width / w);
        auto t = std::make_shared<RenderText>();
        t->m_fontId = font;
        t->m_text = value;
        t->m_color = color;
        t->m_x = x;
        t->m_y = y - h * scale / 2;
        t->m_z = 12;
        t->m_rotation = 0;
        t->m_scaleX = t->m_scaleY = scale;
        renderQueueAdd(frame, t);
    };

    label("High Scores", 150, 85, 770, Palette::TEXT, 1, true);
    if(!m_scoresReadable || HighScores::lastSaveFailed())
        label(m_scoresReadable ? "Last score save failed" : "Cannot read config/high_scores.json",
              1030, 85, 740, Palette::WARNING, 0.9f);
    if(m_boards.empty())
    {
        if(m_scoresReadable)
            label("Finish a game or an X01 leg to set the first record.", 150, 220, 1620, Palette::TEXT);
        m_inputHints.render(frame, m_smallFontId, 150, 862, 12, {
            {SDLK_ESCAPE, SDL_GAMEPAD_BUTTON_EAST, "back"}
        });
        return;
    }

    const auto& board = m_boards[m_boardIndex];
    label(HighScores::title(board.metric), 150, 188, 1250, Palette::WARNING, 1.18f);
    label("<   " + std::to_string(m_boardIndex + 1) + " / " + std::to_string(m_boards.size()) + "   >",
          1480, 188, 290, Palette::TEXT);
    label(board.mode, 150, 246, 1620, Palette::TEXT, 0.92f);

    const auto heading = [&](const char* name, float x) {
        label(name, x, 327, 320, Palette::TEXT_DIM, 0.78f);
    };
    heading("RANK", 180);
    heading("PLAYER OR TEAM", 380);
    heading(HighScores::unit(board.metric), 1160);
    heading("DATE SET", 1450);
    const auto first = m_boardPage * rowsPerPage;
    const auto& rows = board.entries;
    for(size_t i = first; i < std::min(first + rowsPerPage, rows.size()); ++i)
    {
        const float y = 383 + 64 * (i - first);
        const auto& row = rows[i];
        size_t rank = i;
        while(rank && rows[rank - 1].value == row.value) --rank;
        auto stripe = std::make_shared<RenderShape>();
        stripe->m_type = ShapeType::Box;
        stripe->m_x = 150;
        stripe->m_y = y - 30;
        stripe->m_width = 1620;
        stripe->m_height = 60;
        stripe->m_z = 11;
        stripe->m_color = rank == 0 ? Palette::BG_SELECT : i % 2 ? Palette::BG_PANEL : Palette::BG_RAISED;
        renderQueueAdd(frame, stripe);

        const auto color = rank == 0 ? Palette::WARNING : Palette::TEXT;
        label(std::to_string(rank + 1), 180, y, 160, color);
        label(row.name, 380, y, 750, Palette::TEXT);
        label(std::to_string(row.value), 1160, y, 260, color);
        label(row.date, 1450, y, 290, Palette::TEXT, 0.9f);
    }
    if(pages(board) > 1)
        label("Page " + std::to_string(m_boardPage + 1) + " / " + std::to_string(pages(board)),
              1450, 880, 320, Palette::TEXT_DIM, 0.8f);
    m_inputHints.render(frame, m_smallFontId, 150, 862, 12, {
        {SDLK_LEFT, GAMEPAD_ICON_LEFT_STICK, "change board"},
        {SDLK_UP, GAMEPAD_ICON_LEFT_STICK, "change page"},
        {SDLK_ESCAPE, SDL_GAMEPAD_BUTTON_EAST, "back"}
    });
}
