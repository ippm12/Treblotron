#include "game_lib/high_scores.hpp"
#include "debug/app_paths.hpp"
#include <SDL3/SDL_log.h>
#include <json/json.h>
#include <algorithm>
#include <SDL3/SDL_time.h>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <tuple>

namespace HighScores
{
namespace
{
namespace fs = std::filesystem;
bool saveFailed = false;

struct Measure
{
    Metric metric;
    const char* id;
    const char* title;
    const char* unit;
    bool lowerWins;
};

constexpr Measure measures[] = {
    {Metric::LegDarts, "x01.leg", "X01   /   Fewest darts in a leg", "DARTS", true},
    {Metric::Checkout, "x01.checkout", "X01   /   Highest checkout", "POINTS", false},
    {Metric::CricketDarts, "cricket.darts", "Cricket   /   Fewest darts to win", "DARTS", true},
    {Metric::CricketPoints, "cricket.points", "Cricket   /   Most points", "POINTS", false},
    {Metric::FleetDarts, "dartfleet.darts", "Dartfleet   /   Fewest darts to win", "DARTS", true},
    {Metric::GolfStrokes, "minigolf.strokes", "Mini Golf   /   Lowest round", "STROKES", true},
    {Metric::GolfHole, "minigolf.hole", "Mini Golf   /   Best hole", "STROKES", true},
    {Metric::CurlingEnd, "curling.end", "Curling   /   Best end", "POINTS", false},
    {Metric::TerritoryPoints, "territory.points", "Territory Wars   /   Best match", "POINTS", false}
};

const Measure& measure(Metric metric)
{
    for(const auto& m : measures) if(m.metric == metric) return m;
    throw std::runtime_error("Unknown high score metric");
}

Metric parseMetric(const std::string& id)
{
    for(const auto& m : measures) if(id == m.id) return m.metric;
    throw std::runtime_error("Unknown high score type");
}

std::string today()
{
    SDL_Time now;
    SDL_DateTime local;
    if(!SDL_GetCurrentTime(&now) || !SDL_TimeToDateTime(now, &local, true)) return "Unknown";
    char date[40];
    std::snprintf(date, sizeof(date), "%04d-%02d-%02d", local.year, local.month, local.day);
    return date;
}

bool better(Metric metric, int a, int b)
{
    return measure(metric).lowerWins ? a < b : a > b;
}

std::string field(const Json::Value& obj, const char* key)
{
    if(!obj[key].isString()) throw std::runtime_error("Invalid high score field");
    return obj[key].asString();
}

std::vector<Board> readBoards(const fs::path& path)
{
    if(!fs::exists(path)) return {};
    std::ifstream file(path, std::ios::binary);
    Json::Value root;
    Json::CharReaderBuilder reader;
    reader["failIfExtra"] = true;
    reader["rejectDupKeys"] = true;
    std::string error;
    if(!file || !Json::parseFromStream(reader, file, &root, &error) || file.bad() ||
       root["version"] != 1 || !root["boards"].isArray())
        throw std::runtime_error("Unreadable or unsupported high score file");

    std::vector<Board> boards;
    for(const auto& data : root["boards"])
    {
        Board board{parseMetric(field(data, "metric")), field(data, "mode"), {}, field(data, "courseId")};
        const auto& rows = data["entries"];
        if(!rows.isArray() || rows.empty()) throw std::runtime_error("Invalid high score board");
        for(const auto& row : rows)
        {
            if(!row["value"].isInt() || row["value"].asInt() < 0)
                throw std::runtime_error("Invalid high score value");
            board.entries.push_back({field(row, "name"), row["value"].asInt(), field(row, "date")});
        }
        std::sort(board.entries.begin(), board.entries.end(), [&](const Entry& a, const Entry& b) {
            if(a.value != b.value) return better(board.metric, a.value, b.value);
            return std::tie(a.date, a.name) < std::tie(b.date, b.name);
        });
        boards.push_back(std::move(board));
    }
    std::sort(boards.begin(), boards.end(), [](const Board& a, const Board& b) {
        return std::tie(a.metric, a.mode, a.courseId) < std::tie(b.metric, b.mode, b.courseId);
    });
    return boards;
}

void writeBoards(const fs::path& path, const std::vector<Board>& boards)
{
    Json::Value root;
    root["version"] = 1;
    for(const auto& board : boards)
    {
        auto& data = root["boards"].append(Json::Value(Json::objectValue));
        data["metric"] = measure(board.metric).id;
        data["mode"] = board.mode;
        data["courseId"] = board.courseId;
        for(const auto& entry : board.entries)
        {
            auto& row = data["entries"].append(Json::Value(Json::objectValue));
            row["name"] = entry.name;
            row["value"] = entry.value;
            row["date"] = entry.date;
        }
    }

    // Keep the last good file until the replacement has been fully written.
    auto temp = path;
    temp += ".tmp";
    std::ofstream out(temp, std::ios::binary | std::ios::trunc);
    out << Json::writeString(Json::StreamWriterBuilder(), root);
    out.close();
    if(!out) throw std::runtime_error("Cannot write high scores");
    fs::rename(temp, path);
}

constexpr auto filename = "config/high_scores.json";
}

const char* title(Metric metric) { return measure(metric).title; }
const char* unit(Metric metric) { return measure(metric).unit; }
std::string formatValue(Metric metric, int value)
{
    if(metric != Metric::TerritoryPoints) return std::to_string(value);
    // Territory awards hundredths of a point. Store them as integers so
    // persistent ranking and the on-screen tie rules agree.
    char text[32];
    std::snprintf(text,sizeof(text),"%.2f",value/100.);
    return text;
}
bool lastSaveFailed() { return saveFailed; }

bool load(std::vector<Board>& boards)
{
    try
    {
        boards = readBoards(appDataPath(filename));
        return true;
    }
    catch(const std::exception& e)
    {
        boards.clear();
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Cannot load high scores: %s", e.what());
        return false;
    }
}

bool record(const std::vector<Board>& results)
{
    try
    {
        const fs::path path = appDataPath(filename);
        auto boards = readBoards(path);
        const auto date = today();
        bool changed = false;
        for(const auto& result : results)
        {
            if(result.entries.empty()) continue;
            auto board = std::find_if(boards.begin(), boards.end(), [&](const Board& b) {
                return b.metric == result.metric && b.mode == result.mode && b.courseId == result.courseId;
            });
            if(board == boards.end())
            {
                boards.push_back({result.metric, result.mode, {}, result.courseId});
                board = std::prev(boards.end());
            }
            for(const auto& entry : result.entries)
            {
                auto& rows = board->entries;
                auto best = std::find_if(rows.begin(), rows.end(), [&](const Entry& e) { return e.name == entry.name; });
                if(best == rows.end()) rows.push_back({entry.name, entry.value, date});
                else if(better(result.metric, entry.value, best->value)) *best = {entry.name, entry.value, date};
                else continue;
                changed = true;
            }
        }
        if(changed) writeBoards(path, boards);
        saveFailed = false;
        return true;
    }
    catch(const std::exception& e)
    {
        saveFailed = true;
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Cannot save high scores: %s", e.what());
        return false;
    }
}
}
