#pragma once

#include <string>
#include <vector>

namespace HighScores
{
enum class Metric { LegDarts, Checkout, CricketDarts, CricketPoints, FleetDarts, GolfStrokes, GolfHole, CurlingEnd, TerritoryPoints };

struct Entry
{
    std::string name;
    int value;
    std::string date{};
};

// A board compares one measure under the same rules. Player IDs only last
// for the current session, so the displayed player or team name is the key.
struct Board
{
    Metric metric;
    std::string mode;
    std::vector<Entry> entries;
    std::string courseId{};
};

const char* title(Metric metric);
const char* unit(Metric metric);
std::string formatValue(Metric metric, int value);
bool load(std::vector<Board>& boards);
bool record(const std::vector<Board>& results);
bool lastSaveFailed();
}
