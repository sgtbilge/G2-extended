#pragma once
// What moving the mouse over a patch area has to repaint. The hover cues are G2fresh's own drawing; only the pixels
// they change are repainted. Plain C++.

#include <algorithm>
#include <cstdint>
#include <optional>
#include <vector>

namespace g2ui {

struct PaintRect {
    int x = 0, y = 0, width = 0, height = 0;

    bool operator==(const PaintRect&) const = default;
    bool empty() const { return width <= 0 || height <= 0; }
    bool intersects(const PaintRect& o) const
    {
        return x < o.x + o.width && o.x < x + width && y < o.y + o.height && o.y < y + height;
    }
};

// Everything a module's painting may touch: the selection outline reaches 2.5 px past its bounds.
inline PaintRect modulePaintExtent(PaintRect bounds)
{
    constexpr int overhang = 3;
    return {bounds.x - overhang, bounds.y - overhang, bounds.width + 2 * overhang, bounds.height + 2 * overhang};
}

// The module layer's rectangles to repaint as the hover goes from one module and control to another. A module that
// is no longer there has no bounds (the patch change repainted everything).
inline std::vector<PaintRect> hoverDirtyModules(std::uint8_t oldModule, const void* oldElement, std::uint8_t newModule,
                                                const void* newElement, std::optional<PaintRect> oldBounds,
                                                std::optional<PaintRect> newBounds)
{
    if (oldModule == newModule && oldElement == newElement)
        return {};
    std::vector<PaintRect> dirty;
    if (oldBounds)
        dirty.push_back(modulePaintExtent(*oldBounds));
    if (newBounds && newModule != oldModule)
        dirty.push_back(modulePaintExtent(*newBounds));
    return dirty;
}

// What a floating HUD pill's painting covers: its shadow lies 1.5 px below it.
inline PaintRect hudPaintExtent(PaintRect pill)
{
    return {pill.x - 1, pill.y - 1, pill.width + 2, pill.height + 4};
}

// The overlay's rectangle to repaint as the mouse moves: where the HUD was and where it is now (empty: none).
inline PaintRect hudDirtyRect(PaintRect previous, PaintRect current)
{
    if (previous.empty())
        return current;
    if (current.empty())
        return previous;
    const int x = std::min(previous.x, current.x), y = std::min(previous.y, current.y);
    return {x, y, std::max(previous.x + previous.width, current.x + current.width) - x,
            std::max(previous.y + previous.height, current.y + current.height) - y};
}

} // namespace g2ui
