// What mouse movement repaints in a patch area (ui/HoverRepaint.h).
#include "HoverRepaint.h"

#include <catch2/catch_test_macros.hpp>

using g2ui::PaintRect;

namespace {
const PaintRect kA{0, 0, 250, 45}, kB{250, 90, 250, 60};
const int kKnob = 0, kJack = 0; // only their addresses matter
} // namespace

TEST_CASE("Hovering from one module to another repaints only those two", "[hover_repaint]")
{
    const auto dirty = g2ui::hoverDirtyModules(1, nullptr, 2, nullptr, kA, kB);
    CHECK(dirty == std::vector<PaintRect>{g2ui::modulePaintExtent(kA), g2ui::modulePaintExtent(kB)});
}

TEST_CASE("Hovering from one control to another in a module repaints that module once", "[hover_repaint]")
{
    const auto dirty = g2ui::hoverDirtyModules(1, &kKnob, 1, &kJack, kA, kA);
    CHECK(dirty == std::vector<PaintRect>{g2ui::modulePaintExtent(kA)});
}

TEST_CASE("A hover that does not change repaints no module", "[hover_repaint]")
{
    CHECK(g2ui::hoverDirtyModules(1, &kKnob, 1, &kKnob, kA, kA).empty());
    CHECK(g2ui::hoverDirtyModules(0, nullptr, 0, nullptr, std::nullopt, std::nullopt).empty());
}

TEST_CASE("Hovering onto or off the background repaints the one module", "[hover_repaint]")
{
    CHECK(g2ui::hoverDirtyModules(0, nullptr, 2, nullptr, std::nullopt, kB)
          == std::vector<PaintRect>{g2ui::modulePaintExtent(kB)});
    CHECK(g2ui::hoverDirtyModules(1, &kKnob, 0, nullptr, kA, std::nullopt)
          == std::vector<PaintRect>{g2ui::modulePaintExtent(kA)});
}

TEST_CASE("A module whose selection outline reaches into a repainted one is redrawn with it", "[hover_repaint]")
{
    // The cached layer is cleared where it is repainted: the neighbour below must paint its outline again.
    const PaintRect below{0, 45, 250, 45};
    CHECK(g2ui::modulePaintExtent(below).intersects(kA));
    CHECK(g2ui::modulePaintExtent(kA).intersects(below));
}

TEST_CASE("Mouse movement with no HUD before or after repaints nothing on the overlay", "[hover_repaint]")
{
    CHECK(g2ui::hudDirtyRect({}, {}).empty());
}

TEST_CASE("A HUD that moved repaints where it was and where it is", "[hover_repaint]")
{
    CHECK(g2ui::hudDirtyRect({100, 100, 80, 24}, {300, 200, 60, 24}) == PaintRect{100, 100, 260, 124});
}

TEST_CASE("A HUD that appears or goes repaints only its own rectangle", "[hover_repaint]")
{
    const PaintRect pill{100, 100, 80, 24};
    CHECK(g2ui::hudDirtyRect({}, pill) == pill);
    CHECK(g2ui::hudDirtyRect(pill, {}) == pill);
}

TEST_CASE("The HUD's repaint covers its shadow", "[hover_repaint]")
{
    const auto r = g2ui::hudPaintExtent({100, 100, 80, 20});
    CHECK(r.y + r.height >= 122); // the shadow ends at 121.5
    CHECK(r.x <= 99);
    CHECK(r.x + r.width >= 181);
}
