#pragma once

#include <array>
#include <cmath>
#include <vector>

namespace Curling
{
// Logical sheet coordinates. The button is the origin and play travels up.
constexpr float radius = 21, house = 204, halfWidth = 292, hack = 550;
constexpr float hog = 376, step = 1.f / 120;
enum class IceSpeed { Slow, Normal, Fast };
enum class Layout { Standard, Empty, Left, Right };

struct Vec
{
    float x = 0, y = 0;
    Vec operator+(Vec b) const { return {x+b.x, y+b.y}; }
    Vec operator-(Vec b) const { return {x-b.x, y-b.y}; }
    Vec operator*(float k) const { return {x*k,y*k}; }
    float dot(Vec b) const { return x*b.x + y*b.y; }
    float length() const { return std::sqrt(dot(*this)); }
};

struct Shot
{
    Vec target; // straight stopping point before the second dart
    float curl = 0, trim = 0;
    Vec start() const { return {target.x, hack}; }
    void line(Vec dart);
    void handle(Vec dart);
};

struct Stone
{
    Vec p, v;
    int side = 0;
    float angle = 0, spin = 0;
    bool live = true;
};

struct Burst
{
    Vec p;
    float age = 0;
    bool out = false;
    float speed = 0;
};

struct Count
{
    int side = -1;
    int points = 0;
    float cutoff = 0;
    bool counts(const Stone& s) const;
};

struct Ice
{
    IceSpeed speed = IceSpeed::Normal;
    std::vector<Stone> stones;
    std::vector<Burst> bursts;
    std::array<Vec, 32> trail{};
    int samples = 0;
    int takeouts = 0;
    float distance = 0, traveled = 0;
    bool contact = false, sweeping = false;
    void place(Layout layout, int hammer);
    float nearest(int side) const;
    void release(int side, const Shot& shot);
    bool advance(bool sweep);
    Count count() const;

private:
    void collide(Stone& a, Stone& b);
    void remove(Stone& stone);
};
}
