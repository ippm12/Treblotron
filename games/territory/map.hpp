#pragma once
#include <array>
#include <cstdint>
#include <vector>

namespace Territory
{
constexpr int maxSides = 6;
constexpr double boardMM = 170;
struct Point
{
    double x = 0, y = 0;
    Point operator+(Point b) const { return {x+b.x,y+b.y}; }
    Point operator-(Point b) const { return {x-b.x,y-b.y}; }
    Point operator*(double k) const { return {x*k,y*k}; }
    double dot(Point b) const { return x*b.x+y*b.y; }
    double squared() const { return dot(*this); }
};
Point polar(double degrees, double radius);
struct Flag { Point p; int side; };
struct Objective { Point p; int points; int owner = -1; };
struct Cell { int side; std::vector<Point> polygon; Point site; };
struct Impact
{
    Point p;
    int side = -1, removed = 0, friendly = 0;
    bool miss = false;
    std::vector<Flag> fallen{};
    std::vector<Cell> gains{};
    std::vector<int> changedStars{};
};
struct Score
{
    double area = 0;
    int bonus = 0, flags = 0;
    double points() const { return area + bonus; }
};
enum class Bonus { Off, Bull, Ring, Random };
constexpr int starCount(int sides) { return sides==2 ? 4 : sides; }
constexpr int balancedRounds(int sides) { return sides==2 || sides==3 ? 6 : sides; }
struct Rules
{
    bool teams = false;
    int rounds = 0, darts = 3, starts = 1, blastMM = 20;
    Bonus bonus = Bonus::Off;
    bool cumulative = true, friendlyFire = true;
};
struct Map
{
    std::vector<Flag> flags;
    std::vector<Objective> objectives;
    std::vector<Cell> cells;
    std::array<Score,maxSides> scores{};
    void reset(int sides, const Rules& rules, uint32_t seed=0);
    Impact strike(int side, double degrees, double radius, const Rules& rules);
    void measure();
};
}
