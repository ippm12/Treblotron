/**
 * dart_board_geometry.hpp
 *
 * Shared dart board geometry constants. All radii are expressed as
 * proportions of the board's outer edge (1.0 = double-ring outer edge).
 * Multiply by BASE_RADIUS * scale to get pixel values.
 */

#ifndef DART_BOARD_GEOMETRY_HPP
#define DART_BOARD_GEOMETRY_HPP

namespace DartBoardGeometry
{
    /** Base radius in pixels before scaling. */
    static constexpr float BASE_RADIUS = 200.0f;

    // Camera calibration fits the COLOUR CENTRES. Keep the established
    // raw_radial_v1 scale and band centres so existing A/k and tip labels
    // remain valid. These are template units, not game-normalized radii.
    namespace Template
    {
        inline constexpr double SCALE_PX = 290.0;
        inline constexpr double HALF_BAND = (10.0 / 2.0) / 170.0; // blade apex to apex
        inline constexpr double TRIPLE_CENTRE = 0.6055;
        inline constexpr double DOUBLE_CENTRE = 0.9765;
        inline constexpr double BULL_INNER = 0.037;
        inline constexpr double BULL_OUTER = 0.094;
        inline constexpr double TRIPLE_INNER = TRIPLE_CENTRE - HALF_BAND;
        inline constexpr double TRIPLE_OUTER = TRIPLE_CENTRE + HALF_BAND;
        inline constexpr double DOUBLE_INNER = DOUBLE_CENTRE - HALF_BAND;
        inline constexpr double DOUBLE_OUTER = DOUBLE_CENTRE + HALF_BAND;
        inline constexpr double DOUBLE_OUTER_PX = SCALE_PX * DOUBLE_OUTER;
    }

    // Game, network and simulated board all use 1 at the outer blade.
    // One boundary per blade. There is no non-scoring strip between beds.
    inline constexpr float RADIUS_DOUBLE_OUTER        = 1.0f;
    inline constexpr float RADIUS_DOUBLE_INNER        = float(Template::DOUBLE_INNER / Template::DOUBLE_OUTER);
    inline constexpr float RADIUS_OUTER_SINGLE_INNER  = float(Template::TRIPLE_OUTER / Template::DOUBLE_OUTER);
    inline constexpr float RADIUS_TRIPLE_INNER        = float(Template::TRIPLE_INNER / Template::DOUBLE_OUTER);
    inline constexpr float RADIUS_INNER_SINGLE_INNER  = float(Template::BULL_OUTER / Template::DOUBLE_OUTER);
    inline constexpr float RADIUS_OUTER_BULL_INNER    = float(Template::BULL_INNER / Template::DOUBLE_OUTER);

    /** Background circle proportion (slightly larger than the board). */
    static constexpr float RADIUS_BACKGROUND = 1.15f;
}

#endif // DART_BOARD_GEOMETRY_HPP
