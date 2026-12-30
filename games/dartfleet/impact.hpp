#pragma once

#include "frame/frame.hpp"

namespace FleetImpact
{
    constexpr float delay = .20f;   // Also used to schedule impact audio.
    constexpr float duration = .82f;
    constexpr float lifetime = delay + duration;
    enum class Kind { Explosion, Splash };
    void enqueue(FrameID frame, float x, float y, float size, float age, Kind kind = Kind::Explosion);
}
