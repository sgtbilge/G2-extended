#include "PatchLibraryInternal.h"

#include <set>

namespace g2ui::library_ui {

FacetSidebar::FacetSidebar(Callbacks cb) : cb_(std::move(cb))
{
    setMouseCursor(juce::MouseCursor::PointingHandCursor);
    setTitle("Library Filters");
}

void FacetSidebar::rebuild(const PatchLibraryModel& model, const juce::StringArray& rootFolders, int width)
{
    rows_.clear();
    pills_.clear();
    const int w = juce::jmax(160, width);
    int y = 8;

    auto addHeader = [&](const juce::String& title, bool withAdd = false) {
        Row r;
        r.isHeader = true;
        r.label = title;
        r.bounds = {8, y, w - 16, 20};
        if (withAdd) {
            r.action = ActionKind::AddFolder;
            r.addBounds = {w - 50, y + 1, 42, 18};
        }
        rows_.push_back(std::move(r));
        y += 22;
    };
    auto addRow = [&](ActionKind act, const juce::String& label, int count, bool active,
                      juce::Colour accent, int indent = 0, std::string payload = {},
                      int catId = -1, juce::String rootPath = {}, bool starGlyph = false) {
        Row r;
        r.action = act;
        r.label = label;
        r.count = count;
        r.active = active;
        r.accent = accent;
        r.indent = indent;
        r.payload = std::move(payload);
        r.catId = catId;
        r.rootPath = std::move(rootPath);
        r.starGlyph = starGlyph;
        r.bounds = {6, y, w - 12, 23};
        rows_.push_back(std::move(r));
        y += 24;
    };

    const auto& q = model.query;
    addHeader("LIBRARY");
    const bool isAll = !q.favourites && !q.recent && !q.unreadable && q.folderPrefix.empty();
    addRow(ActionKind::AllFiles, "All Files", model.readableCount(), isAll, kSelection);
    addRow(ActionKind::Starred, "Starred", model.starredCount(), q.favourites, kStar, 0, {}, -1, {}, true);
    addRow(ActionKind::Recent, "Recent", model.recentCount(), q.recent, kSelection);
    const int unreadable = static_cast<int>(model.index.unreadableCount());
    if (unreadable > 0 || q.unreadable)
        addRow(ActionKind::Unreadable, "Unreadable", unreadable, q.unreadable, kProblem);

    y += 8;
    addHeader("FOLDERS", true);
    const auto facets = model.folderFacets();
    std::map<std::string, juce::String> rootPathByName;
    for (const auto& rf : rootFolders) {
        const juce::File f(rf);
        rootPathByName[f.getFileName().toStdString()] = rf;
    }
    std::set<std::string> seenRoots;
    for (const auto& ff : facets) {
        if (ff.depth == 0)
            seenRoots.insert(ff.prefix);
        const bool active = !q.folderPrefix.empty() && q.folderPrefix == ff.prefix;
        juce::String rootPath;
        if (ff.depth == 0) {
            if (const auto it = rootPathByName.find(ff.prefix); it != rootPathByName.end())
                rootPath = it->second;
        }
        addRow(ActionKind::Folder, text(ff.label), ff.count, active, kSelection,
               ff.depth == 0 ? 0 : 12, ff.prefix, -1, rootPath);
    }
    for (const auto& rf : rootFolders) {
        const juce::File f(rf);
        const std::string leaf = f.getFileName().toStdString();
        if (seenRoots.count(leaf) == 0) {
            addRow(ActionKind::Folder, f.getFileName() + (f.isDirectory() ? "" : " (missing)"),
                   0, q.folderPrefix == leaf, kSelection, 0, leaf, -1, rf);
        }
    }

    y += 8;
    addHeader("FILTERS");
    const int pillGap = 5;
    const int halfW = (w - 16 - pillGap) / 2;
    auto addPill = [&](int col, ActionKind act, const juce::String& label, bool active, juce::Colour accent) {
        Pill p;
        p.action = act;
        p.label = label;
        p.active = active;
        p.accent = accent;
        p.bounds = {8 + col * (halfW + pillGap), y, halfW, 22};
        pills_.push_back(std::move(p));
    };
    addPill(0, ActionKind::ToggleV200, "v2.00 Mods", q.customFirmwareOnly, kAmber);
    addPill(1, ActionKind::TogglePolyAt, "PolyAT", q.polyAtOnly, kCyan);
    y += 27;
    addPill(0, ActionKind::ToggleRelVel, "RelVel", q.relVelOnly, kRose);
    addPill(1, ActionKind::ToggleAudioIn, "Audio In", q.audioIn, kSelection);
    y += 27;
    addPill(0, ActionKind::ToggleFits4, "Fits 4-DSP", q.fitsUnexpanded, kPlaying);
    if (model.hasActiveFilters())
        addPill(1, ActionKind::ResetFilters, "Reset All", false, kProblem);
    y += 28;

    y += 4;
    addHeader("CATEGORIES");
    addRow(ActionKind::AllCategories, "All Categories", -1, q.category < 0, kSelection);
    for (const auto& cf : model.categoryFacets())
        addRow(ActionKind::Category, text(cf.name), cf.count, q.category == cf.category, kSelection, 0, {}, cf.category);

    y += 10;
    setSize(w, y);
    repaint();
}

void FacetSidebar::paint(juce::Graphics& g)
{
    g.fillAll(kSidebarBg);
    const auto headerFont = juce::Font(juce::FontOptions(10.5f, juce::Font::bold));
    const auto rowFont = theme::font();
    const auto countFont = juce::Font(juce::FontOptions(11.0f, juce::Font::plain));

    for (std::size_t i = 0; i < rows_.size(); ++i) {
        const auto& r = rows_[i];
        if (r.isHeader) {
            g.setColour(kFaintText);
            g.setFont(headerFont);
            g.drawText(r.label, r.bounds, juce::Justification::centredLeft, false);
            if (!r.addBounds.isEmpty()) {
                const bool hot = hoveredAdd_;
                g.setColour(hot ? kSelection : juce::Colour(0xff2c2f37));
                g.fillRoundedRectangle(r.addBounds.toFloat(), 4.0f);
                g.setColour(hot ? juce::Colours::white : kDimText);
                g.setFont(juce::Font(juce::FontOptions(10.5f, juce::Font::bold)));
                g.drawText("+ Add", r.addBounds, juce::Justification::centred, false);
            }
            continue;
        }
        const bool hot = hoveredRow_ == static_cast<int>(i);
        if (r.active) {
            g.setColour(r.accent.withAlpha(0.26f));
            g.fillRoundedRectangle(r.bounds.toFloat(), 4.5f);
            g.setColour(r.accent);
            g.fillRoundedRectangle(juce::Rectangle<float>(static_cast<float>(r.bounds.getX()),
                                                          static_cast<float>(r.bounds.getY() + 3), 2.5f,
                                                          static_cast<float>(r.bounds.getHeight() - 6)), 1.2f);
        } else if (hot) {
            g.setColour(juce::Colour(0x18ffffff));
            g.fillRoundedRectangle(r.bounds.toFloat(), 4.5f);
        }
        auto textR = r.bounds.reduced(8, 0).withTrimmedLeft(r.indent);
        if (r.count >= 0) {
            const auto cntText = juce::String(r.count);
            const int cw = juce::GlyphArrangement::getStringWidthInt(countFont, cntText) + 8;
            g.setColour(r.active ? juce::Colours::white.withAlpha(0.85f) : kFaintText);
            g.setFont(countFont);
            g.drawText(cntText, textR.removeFromRight(cw), juce::Justification::centredRight, false);
        }
        if (r.starGlyph) {
            const auto c = textR.removeFromLeft(14).toFloat().getCentre();
            juce::Path star;
            star.addStar(c, 5, 2.3f, 5.2f);
            g.setColour(r.active ? kStar : kStar.withAlpha(0.75f));
            g.fillPath(star);
            textR.removeFromLeft(3);
        }
        g.setColour(r.active ? juce::Colours::white
                    : r.indent > 0 ? kDimText
                                   : juce::Colour(0xffd2d6de));
        g.setFont(r.active ? theme::font(true) : rowFont);
        g.drawText(r.label, textR, juce::Justification::centredLeft, true);
    }

    const auto pillFont = juce::Font(juce::FontOptions(11.0f, juce::Font::bold));
    g.setFont(pillFont);
    for (std::size_t i = 0; i < pills_.size(); ++i) {
        const auto& p = pills_[i];
        const bool hot = hoveredPill_ == static_cast<int>(i);
        const auto pf = p.bounds.toFloat();
        if (p.active) {
            g.setColour(p.accent.withAlpha(0.28f));
            g.fillRoundedRectangle(pf, 5.0f);
            g.setColour(p.accent);
            g.drawRoundedRectangle(pf.reduced(0.5f), 5.0f, 1.1f);
            g.setColour(juce::Colours::white);
        } else {
            g.setColour(hot ? juce::Colour(0xff30343e) : juce::Colour(0xff252830));
            g.fillRoundedRectangle(pf, 5.0f);
            g.setColour(p.action == ActionKind::ResetFilters ? kProblem.withAlpha(0.65f) : juce::Colour(0xff393d47));
            g.drawRoundedRectangle(pf.reduced(0.5f), 5.0f, 0.9f);
            g.setColour(p.action == ActionKind::ResetFilters ? kProblem : (hot ? juce::Colours::white : kDimText));
        }
        g.drawFittedText(p.label, p.bounds.reduced(4, 0), juce::Justification::centred, 1);
    }
}

void FacetSidebar::mouseMove(const juce::MouseEvent& e)
{
    updateHover(e.getPosition());
}

void FacetSidebar::mouseExit(const juce::MouseEvent&)
{
    if (hoveredRow_ != -1 || hoveredPill_ != -1 || hoveredAdd_) {
        hoveredRow_ = -1;
        hoveredPill_ = -1;
        hoveredAdd_ = false;
        repaint();
    }
}

void FacetSidebar::mouseDown(const juce::MouseEvent& e)
{
    const auto pos = e.getPosition();
    for (const auto& r : rows_) {
        if (r.isHeader) {
            if (!r.addBounds.isEmpty() && r.addBounds.contains(pos) && cb_.onAddFolder) {
                cb_.onAddFolder();
                return;
            }
            continue;
        }
        if (r.bounds.contains(pos)) {
            if (e.mods.isPopupMenu()) {
                if (r.action == ActionKind::Folder && r.rootPath.isNotEmpty() && cb_.onFolderContextMenu)
                    cb_.onFolderContextMenu(r.rootPath);
                return;
            }
            switch (r.action) {
            case ActionKind::AllFiles:      if (cb_.onAllFiles) cb_.onAllFiles(); break;
            case ActionKind::Starred:       if (cb_.onToggleStarred) cb_.onToggleStarred(); break;
            case ActionKind::Recent:        if (cb_.onToggleRecent) cb_.onToggleRecent(); break;
            case ActionKind::Unreadable:    if (cb_.onToggleUnreadable) cb_.onToggleUnreadable(); break;
            case ActionKind::Folder:        if (cb_.onSelectFolder) cb_.onSelectFolder(r.payload); break;
            case ActionKind::AllCategories: if (cb_.onSelectCategory) cb_.onSelectCategory(-1); break;
            case ActionKind::Category:      if (cb_.onSelectCategory) cb_.onSelectCategory(r.catId); break;
            case ActionKind::AddFolder:
            case ActionKind::ToggleV200:
            case ActionKind::TogglePolyAt:
            case ActionKind::ToggleRelVel:
            case ActionKind::ToggleAudioIn:
            case ActionKind::ToggleFits4:
            case ActionKind::ResetFilters: break;
            }
            return;
        }
    }
    for (const auto& p : pills_) {
        if (p.bounds.contains(pos)) {
            if (p.action == ActionKind::ResetFilters) {
                if (cb_.onResetFilters)
                    cb_.onResetFilters();
            } else if (cb_.onToggleFilter) {
                cb_.onToggleFilter(p.action);
            }
            return;
        }
    }
}

void FacetSidebar::updateHover(juce::Point<int> pos)
{
    int hr = -1, hp = -1;
    bool ha = false;
    for (std::size_t i = 0; i < rows_.size(); ++i) {
        if (rows_[i].isHeader) {
            if (!rows_[i].addBounds.isEmpty() && rows_[i].addBounds.contains(pos))
                ha = true;
        } else if (rows_[i].bounds.contains(pos)) {
            hr = static_cast<int>(i);
        }
    }
    for (std::size_t i = 0; i < pills_.size(); ++i)
        if (pills_[i].bounds.contains(pos))
            hp = static_cast<int>(i);
    if (hr != hoveredRow_ || hp != hoveredPill_ || ha != hoveredAdd_) {
        hoveredRow_ = hr;
        hoveredPill_ = hp;
        hoveredAdd_ = ha;
        repaint();
    }
}

} // namespace g2ui::library_ui
