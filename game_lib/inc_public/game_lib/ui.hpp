#pragma once

#include "frame/render_queue.hpp"
#include "game_lib/components/render_shape.hpp"
#include "game_lib/components/render_text.hpp"
#include "game_lib/palette.hpp"

namespace UI
{
// Coordinates are in the 1920 x 1080 logical frame. Text uses the vertical
// midpoint and fits the available width without truncating a player's name.
enum class Align { Left, Center, Right };

struct Canvas
{
    FrameID frame;
    FontID font;
    uint32_t layer;

    void box(float x, float y, float w, float h, Color color) const
    {
        auto shape = std::make_shared<RenderShape>();
        shape->m_type = ShapeType::Box;
        shape->m_x = x;
        shape->m_y = y;
        shape->m_z = layer;
        shape->m_width = w;
        shape->m_height = h;
        shape->m_color = color;
        renderQueueAdd(frame, shape);
    }

    void text(const std::string& value, float x, float cy, float width, float scale = 1,
              Color color = Palette::TEXT, Align align = Align::Left) const
    {
        if(value.empty()) return;
        auto t = std::make_shared<RenderText>();
        t->m_fontId = font;
        t->m_text = value;
        t->m_color = color;
        t->m_x = x;
        t->m_y = cy;
        t->m_z = layer + 1;
        t->m_anchorX = align == Align::Left ? 0.f : align == Align::Right ? 1.f : .5f;
        t->m_anchorY = .5f;
        t->m_maxWidth = width;
        t->m_rotation = 0;
        t->m_scaleX = t->m_scaleY = scale;
        renderQueueAdd(frame, t);
    }

    void row(float x, float y, float w, float h, bool active) const
    {
        box(x, y, w, h, active ? Palette::BG_SELECT : Palette::BG_PANEL);
        if(active) box(x, y, 6, h, Palette::SELECT);
    }
};
}
