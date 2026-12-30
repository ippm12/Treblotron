/**
 * @file palette.hpp
 * @brief The application's colour system, in one place.
 *
 * Two rules keep this readable on a dartboard:
 *
 *  1. **Team colours never use red or green.** A real board is red, green,
 *     cream and black, and game state is drawn on top of it. Teams sit on the
 *     blue/amber axis instead, which stays legible over any segment and is
 *     also the safer pair for red-green colour blindness.
 *
 *  2. **Red and green are reserved for meaning** -- invalid and valid. Using
 *     them for identity as well would make "green" ambiguous the moment a
 *     green team did something wrong.
 */
#pragma once

#include "game_lib/components/render_object.hpp"

namespace Palette
{
    // Shared surfaces and focus states. Keep the board's scoring bands and
    // course-specific scenery separate from these interface colors.
    inline constexpr Color BG         = { 12, 22, 31 };
    inline constexpr Color BG_PANEL   = { 22, 37, 49 };
    inline constexpr Color BG_RAISED  = { 31, 49, 63 };
    inline constexpr Color BG_SELECT  = { 24, 76, 77 };
    inline constexpr Color LINE       = { 52, 75, 88 };
    inline constexpr Color TEXT       = {244, 248, 244};
    inline constexpr Color TEXT_DIM   = {182, 203, 210};
    inline constexpr Color TEXT_MUTED = {145, 171, 184};
    inline constexpr Color SELECT     = { 88, 232, 202};
    inline constexpr Color CONFIRM    = {119, 226, 158};
    inline constexpr Color INVALID    = {255, 117, 105};
    inline constexpr Color WARNING    = {255, 206, 105};

    inline constexpr Color TEAM0      = {100, 173, 255};
    inline constexpr Color TEAM1      = WARNING;
    inline constexpr Color MARKER     = {200, 123, 253};
    inline constexpr Color CHARCOAL   = BG_PANEL;
    inline constexpr Color RED        = INVALID;
    inline constexpr Color GREEN      = CONFIRM;
    inline constexpr Color BLUE       = TEAM0;
    inline constexpr Color WHITE      = TEXT;
}
