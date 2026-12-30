#include "impact.hpp"
#include "frame/render_queue.hpp"
#include "game_lib/components/render_object.hpp"
#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace
{
// One short-lived draw command per active explosion. All particles use the
// same clock, so pausing freezes the burst and frame drops skip ahead.
class Impact final : public RenderObject
{
public:
    float size, age;

    Status render(FrameID frame) const override
    {
        constexpr float tau = 6.2831853f;
        static const auto ring = [] {
            std::array<SDL_FPoint, 25> points{};
            for(size_t i = 0; i < points.size(); ++i)
            {
                const float angle = tau * i / (points.size()-1);
                points[i] = {std::cos(angle), std::sin(angle)};
            }
            return points;
        }();

        std::vector<SDL_Vertex> mesh;
        mesh.reserve(1450);
        auto point = [&](float x, float y, SDL_FColor color) {
            mesh.push_back({{m_x + x * size, m_y + y * size}, color, {}});
        };
        auto disc = [&](float x, float y, float radius, SDL_FColor center, SDL_FColor edge) {
            for(size_t i = 1; i < ring.size(); ++i)
            {
                point(x, y, center);
                point(x + radius * ring[i-1].x, y + radius * ring[i-1].y, edge);
                point(x + radius * ring[i].x, y + radius * ring[i].y, edge);
            }
        };
        const float t = age;
        if(t < .42f)
        {
            const float fade = 1 - t / .42f;
            const float outer = .4f + 1.26f * (1 - fade * fade);
            const float inner = outer - .09f * fade;
            const SDL_FColor gold{1, .84f, .39f, fade};
            for(size_t i = 1; i < ring.size(); ++i)
            {
                auto a = ring[i-1], b = ring[i];
                point(a.x * outer, a.y * outer, gold);
                point(b.x * outer, b.y * outer, gold);
                point(a.x * inner, a.y * inner, gold);
                point(a.x * inner, a.y * inner, gold);
                point(b.x * outer, b.y * outer, gold);
                point(b.x * inner, b.y * inner, gold);
            }
        }

        // Smoke blooms outside the flash and drifts up as the fire dies.
        for(int i = 0; i < 7; ++i)
        {
            const float u = t / FleetImpact::duration;
            const auto dir = ring[(i*7)%24];
            const float d = .28f + .61f * u;
            const float opacity = std::min(1.f, t * 12) * (1-u);
            disc(dir.x*d + .18f*u, dir.y*d - u*u*1.15f,
                 (.18f + .32f*u + .06f*(i%3)) * std::min(1.f, 3.f*(1-u)),
                 {.27f,.31f,.36f,opacity}, {.06f,.09f,.14f,opacity*.74f});
        }

        // Tapered streaks follow ballistic arcs. Vary speed and lifetime
        // deterministically so an individual spark stays on its trajectory.
        for(int i = 0; i < 16; ++i)
        {
            const float life = .34f + .06f*((i*5)%8);
            if(t >= life) continue;
            const auto dir = ring[i*3/2];
            const float speed = 2.4f + .49f*((i*3)%7);
            const float fade = 1 - t/life;
            const float d = .28f + speed*t*(1-.53f*t);
            const float x = dir.x*d, y = dir.y*d + 2.45f*t*t;
            const float w = .055f*fade;
            point(x - dir.y*w, y + dir.x*w, {1,1,.68f,fade});
            point(x + dir.y*w, y - dir.x*w, {1,.87f,.36f,fade});
            point(x - dir.x*.13f*speed*fade, y - (dir.y+.9f*t)*.13f*speed*fade,
                  {1,.22f,.02f,fade});
        }

        if(t < .47f)
        {
            const float u = t / .47f;
            const float fire = (1 - u) * std::min(1.f, .54f + 7*u);
            for(int i = 0; i < 7; ++i)
            {
                const auto dir = ring[i*24/7];
                disc(dir.x*.55f*fire, dir.y*.55f*fire - .36f*u,
                     (.35f + .08f*(i%3))*fire,
                     {1,.86f,.16f,1-u}, {.97f,.22f,.025f,1-u});
            }
            disc(0, -.32f*u, .74f*fire, {1,1,.96f,1}, {1,.7f,.08f,1-u});
        }
        // Untextured geometry inherits the renderer's draw blend mode.
        auto* renderer = getFrameRenderer(frame);
        SDL_BlendMode previous;
        if(!SDL_GetRenderDrawBlendMode(renderer, &previous) ||
           !SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND)) return STATUS_ERROR_LIB_CALL;
        const bool drawn = SDL_RenderGeometry(renderer, nullptr, mesh.data(),
                                              static_cast<int>(mesh.size()), nullptr, 0);
        SDL_SetRenderDrawBlendMode(renderer, previous);
        return drawn ? STATUS_OK : STATUS_ERROR_LIB_CALL;
    }
};
}

void FleetImpact::enqueue(FrameID frame, float x, float y, float size, float age)
{
    if(age < 0 || age >= duration) return;
    auto effect = std::make_shared<Impact>();
    effect->m_x = x;
    effect->m_y = y;
    effect->m_z = 55;
    effect->size = size;
    effect->age = age;
    renderQueueAdd(frame, effect);
}
