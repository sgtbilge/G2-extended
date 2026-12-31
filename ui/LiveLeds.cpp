#include "LiveLeds.h"
#include "ModulePainter.h"

#include <algorithm>

namespace g2ui {

std::vector<LedGroupSpec> panelLedGroupSpecs(const PanelDef& panel)
{
    std::vector<const PanelElement*> leds;
    for (const auto& e : panel.elements)
        if (e.kind == "Led" || e.kind == "MiniVU")
            leds.push_back(&e);
    int count = 0;
    for (const auto* e : leds)
        count = std::max(count, e->groupId + 1);
    std::vector<LedGroupSpec> specs(static_cast<std::size_t>(count));
    for (int g = 0; g < count; ++g) {
        for (const auto* e : leds) {
            if (e->groupId == g) {
                ++specs[static_cast<std::size_t>(g)].count;
                specs[static_cast<std::size_t>(g)].isVu |= (e->kind == "MiniVU");
            }
        }
    }
    return specs;
}

std::vector<bool> ledGroups(const PanelDef& panel)
{
    const auto specs = panelLedGroupSpecs(panel);
    std::vector<bool> multi(specs.size(), false);
    for (std::size_t i = 0; i < specs.size(); ++i)
        multi[i] = specs[i].isMulti();
    return multi;
}

void registerGuiLedSpecProvider()
{
    setDefaultLedSpecProvider([](const g2::Module& m) -> std::vector<LedGroupSpec> {
        const auto* panel = ModulePainter::panelFor(m);
        return panel ? panelLedGroupSpecs(*panel) : std::vector<LedGroupSpec>{};
    });
}

} // namespace g2ui
