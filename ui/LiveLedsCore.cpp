#include "LiveLeds.h"

#include <algorithm>

namespace g2ui {
namespace {
LedSpecProvider& providerStorage()
{
    static LedSpecProvider p;
    return p;
}
} // namespace

void setDefaultLedSpecProvider(LedSpecProvider provider)
{
    providerStorage() = std::move(provider);
}

const LedSpecProvider& defaultLedSpecProvider()
{
    return providerStorage();
}

LedMap ledMap(const g2::Patch& patch, const LedSpecProvider& provider)
{
    LedMap map;
    if (!provider)
        return map;
    for (const auto loc : {g2::Location::Va, g2::Location::Fx}) {
        std::vector<const g2::Module*> modules;
        for (const auto& m : patch.area(loc).modules)
            modules.push_back(&m);
        std::sort(modules.begin(), modules.end(), [](auto* a, auto* b) { return a->index < b->index; });
        for (const auto* m : modules) {
            const auto specs = provider(*m);
            for (std::size_t g = 0; g < specs.size(); ++g) {
                auto& list = specs[g].isMulti() ? map.multi : map.single;
                if (list.size() < 40)
                    list.push_back({loc, m->index, static_cast<int>(g)});
            }
        }
    }
    return map;
}

LedMap ledMap(const g2::Patch& patch)
{
    return ledMap(patch, defaultLedSpecProvider());
}

} // namespace g2ui
