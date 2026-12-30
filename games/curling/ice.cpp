#include "ice.hpp"
#include "dart/dart_board_geometry.hpp"
#include <algorithm>

namespace Curling
{
// Calibrate the release to the selected surface. The wire still marks the
// house, while pace, curl and the carry after impact change with the ice.
static float drag(IceSpeed speed)
{
    return speed == IceSpeed::Slow ? 74.f : speed == IceSpeed::Fast ? 122.f : 96.f;
}

void Ice::place(Layout layout, int hammer)
{
    if(layout == Layout::Empty) return;
    const float x = layout == Layout::Left ? -2*house/3 : layout == Layout::Right ? 2*house/3 : 0;
    const float y = layout == Layout::Standard ? radius - house/3 : radius;
    stones.push_back({{x,(hog+house)/2}, {}, 1-hammer});
    stones.push_back({{x,y}, {}, hammer});
}

float Ice::nearest(int side) const
{
    float best = INFINITY;
    for(const auto& s : stones)
        if(s.live && s.side == side) best = std::min(best,s.p.length());
    return best;
}

void Shot::line(Vec dart)
{
    // The outside wire of the triple is the inside edge of the outer single.
    // Use the same scale on both axes so the entire ring maps to the house.
    constexpr float wire = DartBoardGeometry::RADIUS_OUTER_SINGLE_INNER;
    target = dart * (house / wire);
    // Past the wire, keep starts inside the rails. Extra height above
    // triple 20 buys takeout weight without stretching the draw zone.
    if(std::abs(dart.x) > wire)
    {
        const float extra = (std::abs(dart.x) - wire) / (1 - wire);
        target.x = std::copysign(house + (246 - house)*extra, dart.x);
    }
    if(dart.y < -wire)
    {
        const float extra = (-dart.y - wire) / (1 - wire);
        target.y -= 285 * extra * extra;
    }
    else if(dart.y > wire)
    {
        const float extra = (dart.y - wire) / (1 - wire);
        target.y += 22 * extra * extra;
    }
}

void Shot::handle(Vec dart)
{
    curl = std::copysign(std::max(0.f, std::abs(dart.x) - .08f) / .92f, dart.x);
    trim = -.10f * dart.y;
}

void Ice::release(int side, const Shot& shot)
{
    Stone s;
    s.side = side;
    // The visible sheet is the last part of a longer delivery. All lines
    // enter parallel, so equal weight gives equal speed even at the sides.
    s.p = shot.start();
    distance = (s.p.y - shot.target.y) * (1 + shot.trim);
    s.v = {0, -std::sqrt(2 * drag(speed) * distance)};
    s.spin = shot.curl;
    stones.push_back(s);
    traveled = 0;
    samples = 0;
    takeouts = 0;
    contact = sweeping = false;
}

void Ice::remove(Stone& s)
{
    if(s.side != stones.back().side) ++takeouts;
    bursts.push_back({s.p, 0, true, s.v.length()});
    s.live = false;
    s.v = {};
}

void Ice::collide(Stone& a, Stone& b)
{
    Vec delta = b.p - a.p;
    if(delta.dot(delta) >= 4 * radius * radius) return;
    const float d = delta.length();
    const Vec n = d > .0001f ? delta * (1/d) : Vec{1,0};
    // Equal mass, nearly elastic granite. Separate any overlap without
    // applying another impulse to stones already moving apart.
    const Vec correction = n * ((2 * radius - d) / 2);
    a.p = a.p - correction;
    b.p = b.p + correction;
    const Vec relative = a.v - b.v;
    const float closing = relative.dot(n);
    if(closing <= 0) return;
    const float transfer = speed == IceSpeed::Slow ? .91f : speed == IceSpeed::Fast ? .99f : .96f;
    const Vec impulse = n * (transfer * closing);
    a.v = a.v - impulse;
    b.v = b.v + impulse;
    if(&b == &stones.back()) contact = true;
    if(closing > 15)
    {
        bursts.push_back({(a.p + b.p) * .5f, 0, false, closing});
        const float twist = std::clamp((relative.x*n.y - relative.y*n.x)/240, -.6f, .6f);
        a.spin += twist;
        b.spin += twist;
    }
}

bool Ice::advance(bool sweep)
{
    auto& delivered = stones.back();
    sweeping = sweep && !contact && delivered.live && delivered.v.length() > 0;
    for(auto& s : stones)
    {
        if(!s.live) continue;
        const float speed = s.v.length();
        if(speed == 0) continue;
        const bool free = &s == &delivered && !contact;
        const bool brushing = free && sweeping;
        const float next = std::max(0.f, speed - drag(this->speed) * (brushing ? .971f : 1.f) * step);
        const float ds = (speed + next) * .5f * step;
        Vec direction = s.v * (1 / speed);
        if(free)
        {
            // Turn per unit distance grows as the rock slows. Heavy shots
            // stay straighter. Brushing reduces both friction and late curl.
            const float draw = std::min(1.f, hack / distance);
            const float bend = this->speed == IceSpeed::Slow ? 2.05f : this->speed == IceSpeed::Fast ? 1.47f : 1.76f;
            const float turn = bend * s.spin * draw * draw * (traveled + ds*.5f)
                             * ds / (distance*distance) * (brushing ? .80f : 1.f);
            const float c = std::cos(turn), sn = std::sin(turn);
            direction = {direction.x*c - direction.y*sn, direction.x*sn + direction.y*c};
            traveled += ds;
        }
        s.angle += s.spin * ds * .025f;
        s.p = s.p + direction * ds;
        s.v = direction * next;
        if(std::abs(s.p.x) + radius >= halfWidth || s.p.y < -house - radius || s.p.y > hack + radius)
            remove(s);
    }
    if(delivered.live && !contact)
    {
        trail[samples % trail.size()] = delivered.p;
        ++samples;
    }
    for(size_t i = 0; i < stones.size(); ++i)
        if(stones[i].live)
            for(size_t j = i + 1; j < stones.size(); ++j)
                if(stones[j].live) collide(stones[i], stones[j]);
    if(contact || !delivered.live) sweeping = false;
    for(const auto& s : stones)
        if(s.live && s.v.dot(s.v) > 0) return true;
    // A delivery must fully clear the hog line unless it hit another rock.
    if(delivered.live && !contact && delivered.p.y + radius >= hog) remove(delivered);
    sweeping = false;
    return false;
}

bool Count::counts(const Stone& s) const
{
    return s.live && s.side == side && s.p.length() <= house + radius && s.p.length() < cutoff;
}

Count Ice::count() const
{
    // Include biters and count only stones strictly closer than the best
    // opposing stone. An exact tie for nearest leaves the end blank.
    constexpr float outside = house + radius + .01f;
    float best[2] = {outside, outside};
    for(const auto& s : stones)
        if(s.live && s.p.length() <= house + radius)
            best[s.side] = std::min(best[s.side], s.p.length());
    if(std::abs(best[0] - best[1]) < .001f) return {};
    Count result;
    result.side = best[0] < best[1] ? 0 : 1;
    result.cutoff = best[1-result.side] - .001f;
    for(const auto& s : stones) if(result.counts(s)) ++result.points;
    return result;
}
}
