#include "PatchLibrary.h"

#include "BankTransfer.h"
#include "ModulePainter.h"
#include "PatchLibraryModel.h"
#include "Skin.h"
#include "Theme.h"

#include "g2/edit.hpp"
#include "g2/firmware.hpp"
#include "g2/library.hpp"
#include "g2/module_db.hpp"

#include <algorithm>
#include <filesystem>
#include <map>
#include <set>

namespace g2ui {
namespace {

using g2::library::Entry;
using Column = PatchLibraryModel::Column;

const juce::Colour kBackground{0xff2a2c31};
const juce::Colour kListBackground{0xff1f2125};
const juce::Colour kSelection{0xff3478d4};
const juce::Colour kDimText{0xffa8adb6};
const juce::Colour kFaintText{0xff7d828c};
const juce::Colour kStar{0xffffc94a};
const juce::Colour kPlaying{0xff6fd06f};
const juce::Colour kAmber{0xffffb347};
const juce::Colour kCyan{0xff67c7e8};
const juce::Colour kRose{0xffe87a90};
const juce::Colour kSidebarBg{0xff1b1d22};
const juce::Colour kProblem{0xffff8a7a};

const char* const kFoldersKey = "libraryFolders";
const char* const kDefaultFolderKey = "libraryDefaultFolderAdded";
const char* const kFavouritesKey = "libraryFavourites";
const char* const kRecentKey = "libraryRecent";

// The index keeps paths and texts as UTF-8.
juce::String text(const std::string& utf8)
{
    return juce::String::fromUTF8(utf8.data(), static_cast<int>(utf8.size()));
}

std::filesystem::path toPath(const juce::File& f)
{
    const auto s = f.getFullPathName().toStdString();
    return std::filesystem::path(std::u8string(s.begin(), s.end()));
}

juce::File toFile(const std::string& path)
{
    return juce::File(text(path));
}

juce::String slotLetter(int slot)
{
    return juce::String::charToString(static_cast<juce::juce_wchar>('A' + slot));
}

// ---- The scan, on its own thread ---------------------------------------------------------------------------------

// Reads the folders in the background (g2::library::scan) at a low priority, so that neither the window nor the
// audio waits for a disk; what it finds is handed over in batches, taken by the window on its timer.
class Scanner : private juce::Thread, private g2::library::ScanSink {
public:
    struct Update {
        std::vector<Entry> found;
        std::vector<std::string> removed;
        bool finished = false;
        g2::library::ScanStats stats;
        double milliseconds = 0.0;
    };

    explicit Scanner(juce::File cacheFile) : juce::Thread("G2fresh patch library"), cacheFile_(std::move(cacheFile)) {}
    ~Scanner() override { stopThread(20000); }

    // Reads `folders` (again): a scan under way is stopped first.
    void start(std::vector<std::filesystem::path> folders)
    {
        stopThread(20000);
        {
            const juce::ScopedLock lock(lock_);
            pending_ = {};
        }
        folders_ = std::move(folders);
        startThread(juce::Thread::Priority::low);
    }
    bool running() const { return isThreadRunning(); }

    // What was found since the last call (the window's thread).
    Update take()
    {
        const juce::ScopedLock lock(lock_);
        Update out = std::move(pending_);
        pending_ = {};
        return out;
    }

private:
    void run() override
    {
        const auto start = juce::Time::getMillisecondCounterHiRes();
        if (!cacheLoaded_) {
            cache_.load(toPath(cacheFile_));
            cacheLoaded_ = true;
        }
        const auto stats = g2::library::scan(folders_, cache_, *this);
        // A scan that was stopped keeps what it read: the next one goes on from there.
        if (cache_.dirty() && cacheFile_ != juce::File())
            cache_.save(toPath(cacheFile_));
        const juce::ScopedLock lock(lock_);
        pending_.finished = !stats.cancelled;
        pending_.stats = stats;
        pending_.milliseconds = juce::Time::getMillisecondCounterHiRes() - start;
    }

    void found(std::vector<Entry> entries) override
    {
        const juce::ScopedLock lock(lock_);
        for (auto& e : entries)
            pending_.found.push_back(std::move(e));
    }
    void removed(std::vector<std::string> paths) override
    {
        const juce::ScopedLock lock(lock_);
        for (auto& p : paths)
            pending_.removed.push_back(std::move(p));
    }
    bool cancelled() override { return threadShouldExit(); }

    juce::File cacheFile_;
    std::vector<std::filesystem::path> folders_;
    g2::library::Cache cache_; // the thread's
    bool cacheLoaded_ = false;
    juce::CriticalSection lock_;
    Update pending_;
};

// ---- A small picture of a patch --------------------------------------------------------------------------------------

juce::Rectangle<int> areaBounds(const g2::Area& area)
{
    juce::Rectangle<int> r;
    for (const auto& m : area.modules)
        r = r.getUnion(ModulePainter::moduleBounds(m));
    return r;
}

// Where a jack is in its area (as AreaView::jackCentre).
std::optional<juce::Point<float>> jackCentre(const g2::Area& area, std::uint8_t module, std::uint8_t conn, bool output)
{
    const auto* m = area.find(module);
    if (m == nullptr)
        return std::nullopt;
    const auto origin = ModulePainter::moduleBounds(*m).getPosition().toFloat();
    if (const auto* panel = ModulePainter::panelFor(*m))
        for (const auto& e : panel->elements)
            if (e.kind == (output ? "Output" : "Input") && e.codeRef == conn)
                return origin + ModulePainter::elementBounds(e).toFloat().getCentre();
    return origin + juce::Point<float>(output ? kModuleWidth - 8.0f : 8.0f, 8.0f);
}

// One area with the editor's own module painter, and its cables as plain sagging cords `cord` pixels thick.
void drawArea(juce::Graphics& g, const g2::Patch& patch, g2::Location loc, float cord)
{
    const auto& area = patch.area(loc);
    for (const auto& m : area.modules) {
        const auto b = ModulePainter::moduleBounds(m);
        juce::Graphics::ScopedSaveState state(g);
        g.setOrigin(b.getPosition());
        g.reduceClipRegion(b.withZeroOrigin());
        ModulePainter::paint(g, {patch, loc, m, patch.header.activeVariation < g2::kUserVariations ? patch.header.activeVariation : 0,
                                 ModulePainter::panelFor(m), currentLook()});
    }
    for (const auto& c : area.cables) {
        if (!patch.header.cablesVisible[static_cast<std::size_t>(c.color)])
            continue;
        const auto a = jackCentre(area, c.fromModule, c.fromConn, c.fromIsOutput);
        const auto b = jackCentre(area, c.toModule, c.toConn, false);
        if (!a || !b)
            continue;
        juce::Path cable;
        cable.startNewSubPath(*a);
        const float sag = std::min(60.0f, 0.25f * a->getDistanceFrom(*b));
        cable.quadraticTo((*a + *b) * 0.5f + juce::Point<float>(0.0f, sag), *b);
        g.setColour(ModulePainter::cableColour(c.color).withAlpha(0.9f));
        g.strokePath(cable, juce::PathStrokeType(cord, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }
}

// A patch, voice area above FX area, fitted into width x height points (drawn at `pixels` per point).
juce::Image patchPicture(const g2::Patch& patch, int width, int height, float pixels)
{
    const auto va = areaBounds(patch.va), fx = areaBounds(patch.fx);
    const int gap = fx.isEmpty() || va.isEmpty() ? 0 : 2 * kRowHeight;
    const int w = std::max(va.getRight(), fx.getRight()), h = va.getBottom() + gap + fx.getBottom();
    if (w <= 0 || h <= 0 || width <= 0 || height <= 0)
        return {};
    const float scale = std::min({static_cast<float>(width) / static_cast<float>(w),
                                  static_cast<float>(height) / static_cast<float>(h), 0.5f});
    juce::Image image(juce::Image::ARGB, std::max(1, juce::roundToInt(static_cast<float>(w) * scale * pixels)),
                      std::max(1, juce::roundToInt(static_cast<float>(h) * scale * pixels)), true);
    juce::Graphics g(image);
    g.addTransform(juce::AffineTransform::scale(scale * pixels));
    const float cord = 1.6f / scale; // the same thickness on screen, whatever the patch's size
    drawArea(g, patch, g2::Location::Va, cord);
    if (!fx.isEmpty()) {
        if (gap > 0) { // the line between the two areas
            g.setColour(juce::Colour(0xffb36ad6).withAlpha(0.8f));
            g.fillRect(0.0f, static_cast<float>(va.getBottom()) + static_cast<float>(gap) * 0.5f - 1.0f / scale, static_cast<float>(w),
                       2.0f / scale);
        }
        g.setOrigin(0, va.getBottom() + gap);
        drawArea(g, patch, g2::Location::Fx, cord);
    }
    return image;
}

// A file's picture: its patch, or a performance's slots that hold something, side by side in a grid.
juce::Image filePicture(const PatchDocument& doc, int width, int height, float pixels)
{
    const auto* perf = doc.performance();
    if (perf == nullptr)
        return patchPicture(doc.patch(), width, height, pixels);
    std::vector<int> used;
    for (int s = 0; s < 4; ++s)
        if (!perf->slots[static_cast<std::size_t>(s)].va.modules.empty() || !perf->slots[static_cast<std::size_t>(s)].fx.modules.empty())
            used.push_back(s);
    if (used.empty())
        return {};
    const int columns = used.size() > 1 ? 2 : 1, rows = used.size() > 2 ? 2 : 1;
    const int cellW = width / columns, cellH = height / rows;
    juce::Image image(juce::Image::ARGB, juce::roundToInt(static_cast<float>(width) * pixels),
                      juce::roundToInt(static_cast<float>(height) * pixels), true);
    juce::Graphics g(image);
    g.addTransform(juce::AffineTransform::scale(pixels));
    for (std::size_t i = 0; i < used.size(); ++i) {
        const auto cell = juce::Rectangle<int>(static_cast<int>(i % 2) * cellW, static_cast<int>(i / 2) * cellH, cellW, cellH).reduced(3);
        g.setColour(kFaintText);
        g.setFont(theme::font(true));
        g.drawText(slotLetter(used[i]), cell.withHeight(16), juce::Justification::topLeft);
        const auto picture = patchPicture(perf->slots[static_cast<std::size_t>(used[i])], cell.getWidth() - 16, cell.getHeight(), pixels);
        if (picture.isValid())
            g.drawImage(picture, cell.withTrimmedLeft(16).toFloat(),
                        juce::RectanglePlacement::xLeft | juce::RectanglePlacement::yTop | juce::RectanglePlacement::onlyReduceInSize);
    }
    return image;
}

// ---- The detail pane ---------------------------------------------------------------------------------------------------

class Detail : public juce::Component {
public:
    static constexpr int kPictureHeight = 190;

    Detail()
    {
        body_.setMultiLine(true, true);
        body_.setReadOnly(true);
        body_.setCaretVisible(false);
        body_.setScrollbarsShown(true);
        body_.setColour(juce::TextEditor::backgroundColourId, juce::Colours::transparentBlack);
        body_.setColour(juce::TextEditor::outlineColourId, juce::Colours::transparentBlack);
        body_.setColour(juce::TextEditor::focusedOutlineColourId, juce::Colours::transparentBlack);
        body_.setWantsKeyboardFocus(false);
        addAndMakeVisible(body_);
    }

    // The room for the picture, in points.
    juce::Rectangle<int> pictureArea() const { return picture_; }

    void show(const Entry* e, bool starred)
    {
        body_.clear();
        if (e == nullptr) {
            name_.clear();
            where_.clear();
            image_ = {};
            repaint();
            return;
        }
        name_ = text(e->name());
        starred_ = starred;
        where_ = text(e->path);
        auto add = [this](const juce::String& s, juce::Colour colour, bool bold = false) {
            body_.setFont(theme::font(bold));
            body_.setColour(juce::TextEditor::textColourId, colour);
            body_.moveCaretToEnd();
            body_.insertTextAtCaret(s);
        };
        for (const auto& line : PatchLibraryModel::facts(*e))
            add(text(line) + "\n", e->readable() ? juce::Colours::white : kProblem);
        add(juce::String(juce::File::descriptionOfSizeInBytes(static_cast<juce::int64>(e->size))) + ", "
                + PatchLibraryModel::date(e->mtime) + "\n",
            kDimText);
        if (e->readable() && !e->modules.empty()) {
            add("\nModules\n", kFaintText, true);
            add(text(g2::library::moduleSummary(*e)) + "\n", kDimText);
        }
        if (!e->notes.empty()) {
            add("\nNotes\n", kFaintText, true);
            add(text(e->notes) + "\n", juce::Colours::white);
        }
        body_.setCaretPosition(0);
        repaint();
    }

    void setPicture(juce::Image image)
    {
        image_ = std::move(image);
        repaint();
    }

    void paint(juce::Graphics& g) override
    {
        g.fillAll(juce::Colour(0xff25272b));
        auto r = getLocalBounds().reduced(12, 10);
        if (name_.isEmpty()) {
            g.setColour(kFaintText);
            g.setFont(theme::font());
            g.drawFittedText("Select a file to see what it holds", r.removeFromTop(60), juce::Justification::centredLeft, 2);
            return;
        }
        auto title = r.removeFromTop(24);
        if (starred_) {
            juce::Path star;
            star.addStar(title.removeFromRight(20).toFloat().getCentre(), 5, 3.6f, 8.0f);
            g.setColour(kStar);
            g.fillPath(star);
        }
        g.setColour(juce::Colours::white);
        g.setFont(juce::Font(juce::FontOptions(18.0f, juce::Font::bold)));
        g.drawText(name_, title, juce::Justification::centredLeft, true);
        g.setColour(kFaintText);
        g.setFont(juce::Font(juce::FontOptions(12.0f)));
        g.drawFittedText(where_, r.removeFromTop(30), juce::Justification::topLeft, 2, 0.85f);
        g.setColour(juce::Colour(0xff1b1d20));
        g.fillRoundedRectangle(picture_.toFloat(), 4.0f);
        if (image_.isValid())
            g.drawImage(image_, picture_.reduced(4).toFloat(), juce::RectanglePlacement::centred | juce::RectanglePlacement::onlyReduceInSize);
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced(12, 10);
        r.removeFromTop(24 + 30 + 4);
        picture_ = r.removeFromTop(std::min(kPictureHeight, r.getHeight() / 2));
        r.removeFromTop(8);
        body_.setBounds(r.expanded(4, 0));
    }

private:
    juce::String name_, where_;
    bool starred_ = false;
    juce::Image image_;
    juce::Rectangle<int> picture_;
    juce::TextEditor body_;
};

// The search field: the arrow keys move the list's selection while the typing goes on.
class SearchField : public juce::TextEditor {
public:
    std::function<bool(const juce::KeyPress&)> onListKey;

    bool keyPressed(const juce::KeyPress& key) override
    {
        if ((key.isKeyCode(juce::KeyPress::upKey) || key.isKeyCode(juce::KeyPress::downKey)
             || key.isKeyCode(juce::KeyPress::pageUpKey) || key.isKeyCode(juce::KeyPress::pageDownKey))
            && onListKey && onListKey(key))
            return true;
        return juce::TextEditor::keyPressed(key);
    }
};

// The list: its keys go to the panel first (Space, typing).
class Table : public juce::TableListBox {
public:
    std::function<bool(const juce::KeyPress&)> onKey;

    bool keyPressed(const juce::KeyPress& key) override
    {
        if (onKey && onKey(key))
            return true;
        return juce::TableListBox::keyPressed(key);
    }
};

// Compact segmented pill toggle (replaces dropdowns for small fixed option sets like All | Patches | Perfs).
class SegmentedBar : public juce::Component, public juce::SettableTooltipClient {
public:
    std::function<void(int)> onChange;

    explicit SegmentedBar(juce::StringArray labels) : labels_(std::move(labels))
    {
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
    }

    int selected() const { return selected_; }
    void setSelected(int idx)
    {
        const int clamped = juce::jlimit(0, juce::jmax(0, labels_.size() - 1), idx);
        if (selected_ != clamped) {
            selected_ = clamped;
            repaint();
        }
    }

    void paint(juce::Graphics& g) override
    {
        const auto b = getLocalBounds().toFloat();
        g.setColour(juce::Colour(0xff181a1f));
        g.fillRoundedRectangle(b, 5.0f);
        g.setColour(juce::Colour(0xff3a3d44));
        g.drawRoundedRectangle(b.reduced(0.5f), 5.0f, 1.0f);
        const int n = labels_.size();
        if (n <= 0)
            return;
        const float segW = b.getWidth() / static_cast<float>(n);
        g.setFont(theme::font());
        for (int i = 0; i < n; ++i) {
            const auto seg = juce::Rectangle<float>(b.getX() + static_cast<float>(i) * segW, b.getY(), segW, b.getHeight());
            if (i == selected_) {
                g.setColour(kSelection);
                g.fillRoundedRectangle(seg.reduced(1.5f), 4.0f);
            } else if (i == hovered_) {
                g.setColour(juce::Colour(0x28ffffff));
                g.fillRoundedRectangle(seg.reduced(1.5f), 4.0f);
            }
            if (i > 0 && i != selected_ && i - 1 != selected_) {
                g.setColour(juce::Colour(0xff32353d));
                g.drawLine(seg.getX(), seg.getY() + 5.0f, seg.getX(), seg.getBottom() - 5.0f, 1.0f);
            }
            g.setColour(i == selected_ ? juce::Colours::white : kDimText);
            g.drawFittedText(labels_[i], seg.toNearestInt().reduced(4, 0), juce::Justification::centred, 1);
        }
    }

    void mouseMove(const juce::MouseEvent& e) override { setHover(indexAt(e.x)); }
    void mouseExit(const juce::MouseEvent&) override { setHover(-1); }
    void mouseDown(const juce::MouseEvent& e) override
    {
        const int i = indexAt(e.x);
        if (i >= 0 && i != selected_) {
            selected_ = i;
            repaint();
            if (onChange)
                onChange(selected_);
        }
    }

private:
    int indexAt(int x) const
    {
        if (labels_.isEmpty() || getWidth() <= 0)
            return -1;
        return juce::jlimit(0, labels_.size() - 1, x * labels_.size() / getWidth());
    }
    void setHover(int h)
    {
        if (hovered_ != h) {
            hovered_ = h;
            repaint();
        }
    }

    juce::StringArray labels_;
    int selected_ = 0;
    int hovered_ = -1;
};

// Direct 1-click Slot A / B / C / D strip (replaces the "Open in Slot" dropdown menu).
class SlotStrip : public juce::Component, public juce::SettableTooltipClient {
public:
    std::function<void(int)> onSlot;

    SlotStrip() { setMouseCursor(juce::MouseCursor::PointingHandCursor); }

    void setSlotsEnabled(bool enabled, const juce::String& tip)
    {
        if (slotsEnabled_ != enabled) {
            slotsEnabled_ = enabled;
            repaint();
        }
        setTooltip(tip);
    }

    void paint(juce::Graphics& g) override
    {
        auto b = getLocalBounds().toFloat();
        g.setColour(slotsEnabled_ ? kDimText : kFaintText.withAlpha(0.45f));
        g.setFont(theme::font());
        const auto lbl = b.removeFromLeft(36.0f);
        g.drawText("Slot:", lbl.toNearestInt(), juce::Justification::centredRight, false);
        b.removeFromLeft(4.0f);
        slotsRect_ = b;

        g.setColour(juce::Colour(0xff181a1f));
        g.fillRoundedRectangle(b, 5.0f);
        g.setColour(juce::Colour(slotsEnabled_ ? 0xff3a3d44 : 0xff2b2d33));
        g.drawRoundedRectangle(b.reduced(0.5f), 5.0f, 1.0f);

        const float segW = b.getWidth() * 0.25f;
        g.setFont(theme::font(true));
        for (int s = 0; s < 4; ++s) {
            const auto seg = juce::Rectangle<float>(b.getX() + static_cast<float>(s) * segW, b.getY(), segW, b.getHeight());
            if (slotsEnabled_ && hovered_ == s) {
                g.setColour(kSelection);
                g.fillRoundedRectangle(seg.reduced(1.5f), 3.5f);
            }
            if (s > 0) {
                g.setColour(juce::Colour(0xff32353d));
                g.drawLine(seg.getX(), seg.getY() + 4.0f, seg.getX(), seg.getBottom() - 4.0f, 1.0f);
            }
            g.setColour(!slotsEnabled_ ? kFaintText.withAlpha(0.35f)
                        : hovered_ == s ? juce::Colours::white
                                        : juce::Colour(0xffd6dae2));
            g.drawText(slotLetter(s), seg.toNearestInt(), juce::Justification::centred, false);
        }
    }

    void mouseMove(const juce::MouseEvent& e) override { setHover(slotAt(e.position)); }
    void mouseExit(const juce::MouseEvent&) override { setHover(-1); }
    void mouseDown(const juce::MouseEvent& e) override
    {
        if (!slotsEnabled_)
            return;
        const int s = slotAt(e.position);
        if (s >= 0 && onSlot)
            onSlot(s);
    }

private:
    int slotAt(juce::Point<float> p) const
    {
        if (!slotsRect_.contains(p) || slotsRect_.getWidth() <= 0.0f)
            return -1;
        return juce::jlimit(0, 3, static_cast<int>((p.x - slotsRect_.getX()) / (slotsRect_.getWidth() * 0.25f)));
    }
    void setHover(int h)
    {
        if (hovered_ != h) {
            hovered_ = h;
            repaint();
        }
    }

    juce::Rectangle<float> slotsRect_;
    bool slotsEnabled_ = false;
    int hovered_ = -1;
};

// Scrollable left facet sidebar: Smart Views, clickable Folders/Banks (+ Add), clickable Categories with counts,
// and 1-click Firmware / Expressive / DSP filter pills. Eliminates all filter & folder dropdown menus.
class FacetSidebar : public juce::Component {
public:
    enum class ActionKind {
        AllFiles, Starred, Recent, Unreadable,
        AddFolder, Folder, AllCategories, Category,
        ToggleV200, TogglePolyAt, ToggleRelVel, ToggleAudioIn, ToggleFits4,
        ResetFilters
    };

    struct Callbacks {
        std::function<void()> onAllFiles;
        std::function<void()> onToggleStarred;
        std::function<void()> onToggleRecent;
        std::function<void()> onToggleUnreadable;
        std::function<void()> onAddFolder;
        std::function<void(const std::string& prefix)> onSelectFolder;
        std::function<void(const juce::String& rootPath)> onFolderContextMenu;
        std::function<void(int cat)> onSelectCategory;
        std::function<void(ActionKind)> onToggleFilter;
        std::function<void()> onResetFilters;
    };

    explicit FacetSidebar(Callbacks cb) : cb_(std::move(cb))
    {
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
    }

    void rebuild(const PatchLibraryModel& model, const juce::StringArray& rootFolders, int width)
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
        // 1. LIBRARY smart views
        addHeader("LIBRARY");
        const bool isAll = !q.favourites && !q.recent && !q.unreadable && q.folderPrefix.empty();
        addRow(ActionKind::AllFiles, "All Files", model.readableCount(), isAll, kSelection);
        addRow(ActionKind::Starred, "Starred", model.starredCount(), q.favourites, kStar, 0, {}, -1, {}, true);
        addRow(ActionKind::Recent, "Recent", model.recentCount(), q.recent, kSelection);
        const int unreadable = static_cast<int>(model.index.unreadableCount());
        if (unreadable > 0 || q.unreadable)
            addRow(ActionKind::Unreadable, "Unreadable", unreadable, q.unreadable, kProblem);

        y += 8;
        // 2. FOLDERS / BANKS (direct 1-click navigation + "+ Add" button on header)
        addHeader("FOLDERS", true);
        const auto facets = model.folderFacets();
        // Map leaf folder name -> full root path for right-click reveal/remove on root folders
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
        // Also list any configured root folders that currently have 0 indexed files (so the user can still see/remove them!)
        for (const auto& rf : rootFolders) {
            const juce::File f(rf);
            const std::string leaf = f.getFileName().toStdString();
            if (seenRoots.count(leaf) == 0) {
                addRow(ActionKind::Folder, f.getFileName() + (f.isDirectory() ? "" : " (missing)"),
                       0, q.folderPrefix == leaf, kSelection, 0, leaf, -1, rf);
            }
        }

        y += 8;
        // 3. FILTERS (1-click pill toggles: v2.00 Mods, PolyAT, RelVel, Audio In, 4-DSP)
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
        // 4. CATEGORIES (clickable list with live counts; replaces the 17-item Category ComboBox!)
        addHeader("CATEGORIES");
        addRow(ActionKind::AllCategories, "All Categories", -1, q.category < 0, kSelection);
        for (const auto& cf : model.categoryFacets())
            addRow(ActionKind::Category, text(cf.name), cf.count, q.category == cf.category, kSelection, 0, {}, cf.category);

        y += 10;
        setSize(w, y);
        repaint();
    }

    void paint(juce::Graphics& g) override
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

    void mouseMove(const juce::MouseEvent& e) override { updateHover(e.getPosition()); }
    void mouseExit(const juce::MouseEvent&) override
    {
        if (hoveredRow_ != -1 || hoveredPill_ != -1 || hoveredAdd_) {
            hoveredRow_ = -1;
            hoveredPill_ = -1;
            hoveredAdd_ = false;
            repaint();
        }
    }
    void mouseDown(const juce::MouseEvent& e) override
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

private:
    struct Row {
        bool isHeader = false;
        ActionKind action = ActionKind::AllFiles;
        juce::String label;
        int count = -1;
        bool active = false;
        juce::Colour accent = kSelection;
        int indent = 0;
        std::string payload;
        int catId = -1;
        juce::String rootPath;
        bool starGlyph = false;
        juce::Rectangle<int> bounds;
        juce::Rectangle<int> addBounds;
    };
    struct Pill {
        ActionKind action = ActionKind::ToggleV200;
        juce::String label;
        bool active = false;
        juce::Colour accent = kSelection;
        juce::Rectangle<int> bounds;
    };

    void updateHover(juce::Point<int> pos)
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

    Callbacks cb_;
    std::vector<Row> rows_;
    std::vector<Pill> pills_;
    int hoveredRow_ = -1;
    int hoveredPill_ = -1;
    bool hoveredAdd_ = false;
};

// ---- Integrated Synth Memory (Patches & Performances flash banks + Delete + Bank Import/Export) ----------------------

class SynthMemoryPane : public juce::Component,
                        private juce::ChangeListener,
                        private juce::Timer {
public:
    static constexpr int kPrograms = 128;
    static constexpr int kPatchBanks = 32;
    static constexpr int kPerfBanks = 8;

    SynthMemoryPane(SynthSync& synth, std::function<void(std::function<void()>)> confirmDiscard)
        : synth_(synth), confirmDiscard_(std::move(confirmDiscard))
    {
        bankRows_.count = [this] { return bankCount(); };
        bankRows_.text = [this](int b) {
            const int n = static_cast<int>(names_[b].size());
            return "Bank " + juce::String(b + 1) + (n > 0 ? "   (" + juce::String(n) + ")" : juce::String());
        };
        bankRows_.dim = [this](int b) { return names_[b].empty(); };
        bankRows_.selected = [this](int b) {
            bank_ = b;
            rebuildVisiblePrograms();
            updateButtons();
        };
        banks_.setModel(&bankRows_);

        progRows_.count = [this] { return static_cast<int>(visibleProgs_.size()); };
        progRows_.text = [this](int row) {
            if (!juce::isPositiveAndBelow(row, static_cast<int>(visibleProgs_.size())))
                return juce::String();
            const int p = visibleProgs_[static_cast<std::size_t>(row)];
            const auto it = names_[bank_].find(p);
            const auto num = juce::String(p + 1).paddedLeft('0', 3);
            if (it == names_[bank_].end())
                return num + "   -";
            return num + "   " + it->second.first
                 + (type_ == 0 ? "   [" + juce::String(g2::edit::categoryName(it->second.second)) + "]" : juce::String());
        };
        progRows_.dim = [this](int row) {
            if (!juce::isPositiveAndBelow(row, static_cast<int>(visibleProgs_.size())))
                return true;
            return !names_[bank_].count(visibleProgs_[static_cast<std::size_t>(row)]);
        };
        progRows_.selected = [this](int) { updateButtons(); };
        progRows_.doubleClicked = [this](int) { loadSelected(); };
        progRows_.rightClicked = [this](int row) { showProgramMenu(row); };
        programs_.setModel(&progRows_);

        for (auto* l : {&banks_, &programs_}) {
            l->setColour(juce::ListBox::backgroundColourId, kListBackground);
            l->setRowHeight(22);
            addAndMakeVisible(*l);
        }

        sortSeg_.setTooltip("Sort programs in the selected bank by number, name, or category");
        sortSeg_.onChange = [this](int mode) {
            sortMode_ = mode;
            rebuildVisiblePrograms();
        };
        addAndMakeVisible(sortSeg_);

        importBank_.setTooltip("Import a folder of .pch2/.prf2 files (or a .pchList bank file) into the selected synth bank");
        importBank_.onClick = [this] { startBankImport(); };
        exportBank_.setTooltip("Export every occupied entry in the selected synth bank to a folder (+ .pchList)");
        exportBank_.onClick = [this] { startBankExport(); };
        deleteBank_.setTooltip("Delete all entries in the selected synth bank (requires Memory Protect off)");
        deleteBank_.onClick = [this] { confirmDeleteBank(); };
        for (auto* b : {&importBank_, &exportBank_, &deleteBank_})
            addAndMakeVisible(*b);

        status_.setFont(theme::font());
        status_.setColour(juce::Label::textColourId, kDimText);
        addAndMakeVisible(status_);

        cancelTransfer_.onClick = [this] { cancelTransfer("Transfer cancelled"); };
        addChildComponent(cancelTransfer_);

        slotLabel_.setFont(theme::font());
        slotLabel_.setColour(juce::Label::textColourId, kDimText);
        slotLabel_.setJustificationType(juce::Justification::centredRight);
        addAndMakeVisible(slotLabel_);

        slotSeg_.setTooltip("Target slot on the synth for Load / Store");
        slotSeg_.setSelected(synth_.boundSlot() >= 0 ? synth_.boundSlot() : 0);
        slotSeg_.onChange = [this](int) { updateButtons(); };
        addAndMakeVisible(slotSeg_);

        openInEditor_.setToggleState(true, juce::dontSendNotification);
        openInEditor_.setTooltip("Also open the loaded patch/performance in the editor window");
        addAndMakeVisible(openInEditor_);

        loadBtn_.onClick = [this] { loadSelected(); };
        storeBtn_.onClick = [this] { storeSelected(); };
        deleteBtn_.onClick = [this] { deleteSelected(); };
        for (auto* b : {&loadBtn_, &storeBtn_, &deleteBtn_})
            addAndMakeVisible(*b);

        synth_.addChangeListener(this);
        refresh();
    }

    ~SynthMemoryPane() override
    {
        cancelTransfer({});
        synth_.removeChangeListener(this);
    }

    void setType(int type)
    {
        if (type_ == type)
            return;
        type_ = juce::jlimit(0, 1, type);
        bank_ = 0;
        refresh();
        banks_.selectRow(0);
    }

    void setFilter(const juce::String& filter)
    {
        if (filter_ == filter)
            return;
        filter_ = filter;
        rebuildVisiblePrograms();
        updateButtons();
    }

    int selectedBank() const { return bank_; }
    int selectedProgram() const
    {
        const int row = programs_.getSelectedRow();
        return juce::isPositiveAndBelow(row, static_cast<int>(visibleProgs_.size()))
            ? visibleProgs_[static_cast<std::size_t>(row)]
            : -1;
    }

    void resized() override
    {
        auto r = getLocalBounds();
        auto bottom = r.removeFromBottom(28);
        deleteBtn_.setBounds(bottom.removeFromRight(68));
        bottom.removeFromRight(6);
        storeBtn_.setBounds(bottom.removeFromRight(138));
        bottom.removeFromRight(6);
        loadBtn_.setBounds(bottom.removeFromRight(72));
        bottom.removeFromRight(10);
        if (type_ == 0) {
            slotSeg_.setBounds(bottom.removeFromRight(112));
            bottom.removeFromRight(4);
            slotLabel_.setBounds(bottom.removeFromRight(36));
            bottom.removeFromRight(8);
        }
        openInEditor_.setBounds(bottom.removeFromRight(126));
        bottom.removeFromRight(8);
        if (cancelTransfer_.isVisible()) {
            cancelTransfer_.setBounds(bottom.removeFromRight(74));
            bottom.removeFromRight(8);
        }
        status_.setBounds(bottom);
        r.removeFromBottom(8);

        const int sidebarW = juce::jlimit(188, 224, getWidth() * 17 / 100);
        auto left = r.removeFromLeft(sidebarW);
        r.removeFromLeft(8);

        deleteBank_.setBounds(left.removeFromBottom(26));
        left.removeFromBottom(5);
        exportBank_.setBounds(left.removeFromBottom(26));
        left.removeFromBottom(5);
        importBank_.setBounds(left.removeFromBottom(26));
        left.removeFromBottom(8);
        sortSeg_.setBounds(left.removeFromBottom(24));
        left.removeFromBottom(8);
        banks_.setBounds(left);
        programs_.setBounds(r);
    }

    void refresh()
    {
        names_.clear();
        if (const auto* link = synth_.link(); link != nullptr && synth_.ready())
            for (const auto& n : link->state().flash[static_cast<std::size_t>(type_)])
                names_[n.bank][n.prog] = {juce::String(n.name), n.category};
        for (int b = 0; b < bankCount(); ++b)
            names_[b];
        if (!transferring()) {
            status_.setText(synth_.ready()
                                ? synth_.statusText() + "   |   " + juce::String(static_cast<int>(names_[bank_].size()))
                                      + " / 128 in Bank " + juce::String(bank_ + 1)
                                : juce::String("Connect to a G2 or start Emulated G2 (Synth menu) to browse its flash memory"),
                            juce::dontSendNotification);
        }
        banks_.updateContent();
        banks_.repaint();
        if (banks_.getSelectedRow() < 0 && synth_.ready())
            banks_.selectRow(0);
        rebuildVisiblePrograms();
        updateButtons();
    }

private:
    struct ListRows : public juce::ListBoxModel {
        std::function<int()> count;
        std::function<juce::String(int)> text;
        std::function<bool(int)> dim;
        std::function<void(int)> selected, doubleClicked, rightClicked;

        int getNumRows() override { return count ? count() : 0; }
        void paintListBoxItem(int row, juce::Graphics& g, int width, int height, bool isSelected) override
        {
            if (isSelected)
                g.fillAll(kSelection);
            else if (row % 2 != 0)
                g.fillAll(juce::Colour(0xff222428));
            g.setColour(dim && dim(row) && !isSelected ? kFaintText : juce::Colours::white);
            g.setFont(theme::font());
            g.drawText(text ? text(row) : juce::String(), 8, 0, width - 12, height, juce::Justification::centredLeft, true);
        }
        void selectedRowsChanged(int row) override { if (selected && row >= 0) selected(row); }
        void listBoxItemDoubleClicked(int row, const juce::MouseEvent&) override { if (doubleClicked) doubleClicked(row); }
        void listBoxItemClicked(int row, const juce::MouseEvent& e) override
        {
            if (e.mods.isPopupMenu() && rightClicked)
                rightClicked(row);
        }
    };

    enum class TransferKind { None, Import, Export };
    struct ImportItem {
        std::uint8_t prog = 0;
        juce::File file;
    };
    struct ExportItem {
        std::uint8_t prog = 0;
        juce::String name;
    };

    void changeListenerCallback(juce::ChangeBroadcaster*) override { refresh(); }

    int bankCount() const
    {
        return std::max(type_ == 0 ? kPatchBanks : kPerfBanks, names_.empty() ? 0 : names_.rbegin()->first + 1);
    }

    int targetSlot() const { return type_ == 0 ? slotSeg_.selected() : 4; }
    bool transferring() const { return transferKind_ != TransferKind::None; }

    void rebuildVisiblePrograms()
    {
        const int prevProg = selectedProgram();
        visibleProgs_.clear();
        const auto q = filter_.trim().toLowerCase();
        for (int p = 0; p < kPrograms; ++p) {
            if (q.isNotEmpty()) {
                const auto it = names_[bank_].find(p);
                const auto num = juce::String(p + 1).paddedLeft('0', 3);
                const bool matchNum = num.contains(q);
                const bool matchName = it != names_[bank_].end() && it->second.first.toLowerCase().contains(q);
                const bool matchCat = it != names_[bank_].end() && type_ == 0
                    && juce::String(g2::edit::categoryName(it->second.second)).toLowerCase().contains(q);
                if (!matchNum && !matchName && !matchCat)
                    continue;
            }
            visibleProgs_.push_back(p);
        }
        if (sortMode_ != 0) {
            std::stable_sort(visibleProgs_.begin(), visibleProgs_.end(), [&](int a, int b) {
                const auto ia = names_[bank_].find(a), ib = names_[bank_].find(b);
                const bool ha = ia != names_[bank_].end(), hb = ib != names_[bank_].end();
                if (ha != hb)
                    return ha; // occupied before empty
                if (!ha)
                    return a < b;
                if (sortMode_ == 2 && type_ == 0 && ia->second.second != ib->second.second)
                    return ia->second.second < ib->second.second;
                const int cmp = ia->second.first.compareIgnoreCase(ib->second.first);
                return cmp != 0 ? cmp < 0 : a < b;
            });
        }
        programs_.updateContent();
        if (prevProg >= 0) {
            if (const auto it = std::find(visibleProgs_.begin(), visibleProgs_.end(), prevProg); it != visibleProgs_.end())
                programs_.selectRow(static_cast<int>(it - visibleProgs_.begin()));
        }
        programs_.repaint();
    }

    void updateButtons()
    {
        const bool ready = synth_.ready() && !transferring();
        const int p = selectedProgram();
        const bool used = p >= 0 && names_[bank_].count(p);
        slotSeg_.setVisible(type_ == 0);
        slotLabel_.setVisible(type_ == 0);
        loadBtn_.setEnabled(ready && used);
        storeBtn_.setEnabled(ready && p >= 0);
        deleteBtn_.setEnabled(ready && used);
        importBank_.setEnabled(ready);
        exportBank_.setEnabled(ready && !names_[bank_].empty());
        deleteBank_.setEnabled(ready && !names_[bank_].empty());
        storeBtn_.setButtonText(type_ == 0 ? "Store Slot " + slotLetter(targetSlot()) + " Here"
                                           : juce::String("Store Perf Here"));
        cancelTransfer_.setVisible(transferring());
        resized();
    }

    void loadSelected(int overrideSlot = -1)
    {
        const int p = selectedProgram();
        if (!synth_.ready() || p < 0 || !names_[bank_].count(p))
            return;
        const int slot = overrideSlot >= 0 ? overrideSlot : targetSlot();
        const auto bank = static_cast<std::uint8_t>(bank_), prog = static_cast<std::uint8_t>(p);
        if (openInEditor_.getToggleState())
            confirmDiscard_([safe = juce::Component::SafePointer<SynthMemoryPane>(this), slot, bank, prog] {
                if (safe)
                    safe->synth_.loadFromBank(slot, bank, prog, true);
            });
        else
            synth_.loadFromBank(slot, bank, prog, false);
    }

    void storeSelected(int overrideSlot = -1)
    {
        const int p = selectedProgram();
        if (!synth_.ready() || p < 0)
            return;
        const int slot = overrideSlot >= 0 ? overrideSlot : targetSlot();
        const auto bank = static_cast<std::uint8_t>(bank_), prog = static_cast<std::uint8_t>(p);
        const auto it = names_[bank_].find(p);
        if (it == names_[bank_].end()) {
            synth_.storeToBank(slot, bank, prog);
            return;
        }
        juce::AlertWindow::showOkCancelBox(
            juce::MessageBoxIconType::QuestionIcon, "Replace " + it->second.first + "?",
            "Bank " + juce::String(bank_ + 1) + ", " + juce::String(p + 1) + " holds \"" + it->second.first
                + "\". Store over it? The synth's copy cannot be recovered.",
            "Replace", "Cancel", this,
            juce::ModalCallbackFunction::create([safe = juce::Component::SafePointer<SynthMemoryPane>(this), slot, bank, prog](int r) {
                if (safe && r == 1)
                    safe->synth_.storeToBank(slot, bank, prog);
            }));
    }

    void deleteSelected()
    {
        const int p = selectedProgram();
        if (!synth_.ready() || p < 0 || !names_[bank_].count(p))
            return;
        const auto name = names_[bank_][p].first;
        const auto bank = static_cast<std::uint8_t>(bank_), prog = static_cast<std::uint8_t>(p);
        const int type = type_;
        juce::AlertWindow::showOkCancelBox(
            juce::MessageBoxIconType::WarningIcon, "Delete \"" + name + "\" from Synth?",
            "Delete Bank " + juce::String(bank_ + 1) + ", " + juce::String(p + 1) + " (\"" + name + "\") from the synth's flash memory?",
            "Delete", "Cancel", this,
            juce::ModalCallbackFunction::create([safe = juce::Component::SafePointer<SynthMemoryPane>(this), type, bank, prog](int r) {
                if (safe && r == 1)
                    safe->synth_.deleteFromBank(type, bank, prog);
            }));
    }

    void confirmDeleteBank()
    {
        if (!synth_.ready() || names_[bank_].empty())
            return;
        const int count = static_cast<int>(names_[bank_].size());
        const auto bank = static_cast<std::uint8_t>(bank_);
        const int type = type_;
        juce::AlertWindow::showOkCancelBox(
            juce::MessageBoxIconType::WarningIcon,
            "Delete Bank " + juce::String(bank_ + 1) + "?",
            "Delete all " + juce::String(count) + (type == 0 ? " patches" : " performances")
                + " in Bank " + juce::String(bank_ + 1) + " from the synth's flash memory? This cannot be undone.",
            "Delete Bank", "Cancel", this,
            juce::ModalCallbackFunction::create([safe = juce::Component::SafePointer<SynthMemoryPane>(this), type, bank](int r) {
                if (safe && r == 1)
                    safe->synth_.deleteBank(type, bank);
            }));
    }

    void showProgramMenu(int row)
    {
        if (!juce::isPositiveAndBelow(row, static_cast<int>(visibleProgs_.size())))
            return;
        programs_.selectRow(row);
        const int p = visibleProgs_[static_cast<std::size_t>(row)];
        const bool ready = synth_.ready() && !transferring();
        const bool used = names_[bank_].count(p) != 0;
        juce::PopupMenu menu;
        if (type_ == 0) {
            for (int s = 0; s < 4; ++s)
                menu.addItem(10 + s, "Load into Slot " + slotLetter(s), ready && used);
            menu.addSeparator();
            for (int s = 0; s < 4; ++s)
                menu.addItem(20 + s, "Store Slot " + slotLetter(s) + " Here", ready);
        } else {
            menu.addItem(14, "Load Performance", ready && used);
            menu.addItem(24, "Store Performance Here", ready);
        }
        menu.addSeparator();
        menu.addItem(30, "Delete from Synth", ready && used);
        menu.showMenuAsync(juce::PopupMenu::Options(), [safe = juce::Component::SafePointer<SynthMemoryPane>(this)](int id) {
            if (!safe || id <= 0)
                return;
            if (id >= 10 && id <= 14)
                safe->loadSelected(id - 10);
            else if (id >= 20 && id <= 24)
                safe->storeSelected(id - 20);
            else if (id == 30)
                safe->deleteSelected();
        });
    }

    void startBankImport()
    {
        if (!synth_.ready())
            return;
        if (synth_.link() && synth_.link()->state().settings.memoryProtect) {
            juce::AlertWindow::showMessageBoxAsync(
                juce::MessageBoxIconType::WarningIcon, "Memory Protect Is On",
                "Turn off Memory Protect in Synth > Synth Settings... before importing a bank into the synth.", "OK", this);
            return;
        }
        const auto ext = type_ == 0 ? "*.pch2;*.pchList" : "*.prf2;*.pchList";
        chooser_ = std::make_unique<juce::FileChooser>(
            "Select a folder of " + juce::String(type_ == 0 ? ".pch2 patches" : ".prf2 performances")
                + " to import into Bank " + juce::String(bank_ + 1),
            juce::File::getSpecialLocation(juce::File::userDocumentsDirectory), ext);
        chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                              [safe = juce::Component::SafePointer<SynthMemoryPane>(this)](const juce::FileChooser& fc) {
                                  const auto dir = fc.getResult();
                                  if (!safe || !dir.isDirectory())
                                      return;
                                  safe->beginImportFromFolder(dir);
                              });
    }

    void beginImportFromFolder(const juce::File& dir)
    {
        if (!synth_.ready() || synth_.link() == nullptr)
            return;
        std::vector<ImportItem> items;
        std::vector<BankImportMachine::Item> plan;
        const juce::String pattern = type_ == 0 ? "*.pch2" : "*.prf2";
        // If a .pchList exists in the folder, respect its slot numbers; otherwise import alphabetically 1..128.
        const auto lists = dir.findChildFiles(juce::File::findFiles, false, "*.pchList");
        if (!lists.isEmpty()) {
            juce::StringArray lines;
            lists[0].readLines(lines);
            for (const auto& raw : lines) {
                const auto line = raw.trim();
                if (line.isEmpty())
                    continue;
                const int sep = line.indexOfAnyOf(" \t=:");
                if (sep > 0) {
                    const int num = line.substring(0, sep).getIntValue();
                    const auto fname = line.substring(sep + 1).trim();
                    const auto f = dir.getChildFile(fname);
                    if (num >= 0 && num < kPrograms && f.existsAsFile()) {
                        items.push_back({static_cast<std::uint8_t>(num), f});
                        plan.push_back({static_cast<std::uint8_t>(num),
                                        g2::edit::modularName(f.getFileNameWithoutExtension().toStdString())});
                    }
                }
            }
        }
        if (items.empty()) {
            auto files = dir.findChildFiles(juce::File::findFiles, false, pattern);
            files.sort();
            for (int i = 0; i < files.size() && i < kPrograms; ++i) {
                items.push_back({static_cast<std::uint8_t>(i), files[i]});
                plan.push_back({static_cast<std::uint8_t>(i),
                                g2::edit::modularName(files[i].getFileNameWithoutExtension().toStdString())});
            }
        }
        if (items.empty()) {
            status_.setText("No " + pattern + " files found in " + dir.getFileName(), juce::dontSendNotification);
            return;
        }
        const int scratchSlot = targetSlot();
        const auto bank = static_cast<std::uint8_t>(bank_);
        const std::size_t occupied = BankImportMachine::countOccupied(synth_.link()->state(), type_, bank, plan);
        const juce::String where = type_ == 0 ? ("Slot " + slotLetter(scratchSlot)) : juce::String("the active performance");
        juce::String msg = "Import " + juce::String(static_cast<int>(items.size()))
                         + (type_ == 0 ? " patches" : " performances")
                         + " into Bank " + juce::String(bank + 1) + "?";
        if (occupied > 0)
            msg += "\n\nThis will overwrite " + juce::String(static_cast<int>(occupied))
                 + " occupied flash program(s) in Bank " + juce::String(bank + 1)
                 + ". Their existing contents cannot be recovered.";
        msg += "\n\n" + where + " will be used as a scratch buffer during import.";

        juce::AlertWindow::showOkCancelBox(
            juce::MessageBoxIconType::QuestionIcon, "Import Bank " + juce::String(bank + 1) + "?", msg,
            "Import", "Cancel", this,
            juce::ModalCallbackFunction::create(
                [safe = juce::Component::SafePointer<SynthMemoryPane>(this),
                 capturedItems = std::move(items), capturedPlan = std::move(plan), scratchSlot, bank](int r) mutable {
                    if (!safe || r != 1 || !safe->synth_.ready())
                        return;
                    safe->importFiles_.clear();
                    for (const auto& it : capturedItems)
                        safe->importFiles_[it.prog] = it.file;
                    safe->transferKind_ = TransferKind::Import;
                    safe->importer_.start(safe->type_, scratchSlot, bank, std::move(capturedPlan), 5000);
                    safe->synth_.onFlashResult = [s = juce::Component::SafePointer<SynthMemoryPane>(safe)](const g2::proto::FlashResult& res) {
                        if (s && s->transferKind_ == TransferKind::Import)
                            s->importer_.onFlashResult(res);
                    };
                    safe->updateButtons();
                    safe->startTimer(40);
                }));
    }

    void startBankExport()
    {
        if (!synth_.ready() || names_[bank_].empty())
            return;
        chooser_ = std::make_unique<juce::FileChooser>(
            "Choose a destination folder for Bank " + juce::String(bank_ + 1),
            juce::File::getSpecialLocation(juce::File::userDocumentsDirectory));
        chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                              [safe = juce::Component::SafePointer<SynthMemoryPane>(this)](const juce::FileChooser& fc) {
                                  const auto dir = fc.getResult();
                                  if (!safe || !dir.isDirectory())
                                      return;
                                  safe->beginExportToFolder(dir);
                              });
    }

    void beginExportToFolder(const juce::File& dir)
    {
        if (!synth_.ready())
            return;
        std::vector<BankExportMachine::Item> items;
        for (const auto& [prog, pair] : names_[bank_])
            items.push_back({static_cast<std::uint8_t>(prog), pair.first.toStdString()});
        if (items.empty())
            return;
        const int scratchSlot = targetSlot();
        const auto bank = static_cast<std::uint8_t>(bank_);
        const juce::String where = type_ == 0 ? ("Slot " + slotLetter(scratchSlot)) : juce::String("the active performance");
        const juce::String msg = "Export " + juce::String(static_cast<int>(items.size()))
                               + (type_ == 0 ? " patches" : " performances")
                               + " from Bank " + juce::String(bank + 1) + " to \"" + dir.getFileName() + "\"?\n\n"
                               + "Exporting loads each entry into " + where + ", replacing its current contents.";
        juce::AlertWindow::showOkCancelBox(
            juce::MessageBoxIconType::QuestionIcon, "Export Bank " + juce::String(bank + 1) + "?", msg,
            "Export", "Cancel", this,
            juce::ModalCallbackFunction::create(
                [safe = juce::Component::SafePointer<SynthMemoryPane>(this),
                 dir, capturedItems = std::move(items), scratchSlot, bank](int r) mutable {
                    if (!safe || r != 1 || !safe->synth_.ready())
                        return;
                    safe->exportDir_ = dir;
                    safe->exportListLines_.clear();
                    safe->transferKind_ = TransferKind::Export;
                    safe->exporter_.start(safe->type_, scratchSlot, bank, std::move(capturedItems), 5000);
                    safe->synth_.onSlotArrived = [s = juce::Component::SafePointer<SynthMemoryPane>(safe)](int slot) {
                        if (s && s->transferKind_ == TransferKind::Export)
                            s->exporter_.onSlotChanged(slot);
                    };
                    safe->synth_.onPerformanceArrived = [s = juce::Component::SafePointer<SynthMemoryPane>(safe)] {
                        if (s && s->transferKind_ == TransferKind::Export)
                            s->exporter_.onPerformanceChanged();
                    };
                    safe->updateButtons();
                    safe->startTimer(40);
                }));
    }

    void cancelTransfer(const juce::String& reason)
    {
        stopTimer();
        importer_.cancel();
        exporter_.cancel();
        synth_.onSlotArrived = nullptr;
        synth_.onPerformanceArrived = nullptr;
        synth_.onFlashResult = nullptr;
        transferKind_ = TransferKind::None;
        if (reason.isNotEmpty())
            status_.setText(reason, juce::dontSendNotification);
        updateButtons();
    }

    void timerCallback() override
    {
        if (!synth_.ready() || synth_.link() == nullptr) {
            cancelTransfer("Transfer stopped: synth disconnected");
            return;
        }
        const auto now = static_cast<std::uint64_t>(juce::Time::getMillisecondCounter());
        if (transferKind_ == TransferKind::Import) {
            if (const auto* cur = importer_.currentItem()) {
                status_.setText("Importing " + juce::String(static_cast<int>(importer_.index()) + 1) + " / "
                                    + juce::String(static_cast<int>(importer_.total())) + ": "
                                    + juce::String(cur->name) + "...",
                                juce::dontSendNotification);
            }
            const bool running = importer_.tick(now, [this](const BankImportMachine::Item& item, int scratchSlot, g2::u8 bank) -> bool {
                const auto it = importFiles_.find(item.prog);
                if (it == importFiles_.end())
                    return false;
                juce::MemoryBlock mb;
                if (!it->second.loadFileAsData(mb))
                    return false;
                try {
                    const auto* bytes = static_cast<const std::uint8_t*>(mb.getData());
                    const auto loaded = g2::load({bytes, mb.getSize()}, {true});
                    if (type_ == 0 && !loaded.isPerformance())
                        return synth_.storePatchToBank(std::get<g2::Patch>(loaded.content), item.name, scratchSlot, bank, item.prog);
                    if (type_ == 1 && loaded.isPerformance())
                        return synth_.storePerformanceToBank(std::get<g2::Performance>(loaded.content), item.name, bank, item.prog);
                } catch (const std::exception&) {
                }
                return false;
            });
            if (!running) {
                juce::String summary = "Imported " + juce::String(importer_.succeeded())
                                     + " of " + juce::String(static_cast<int>(importer_.total()))
                                     + " into Bank " + juce::String(importer_.bank() + 1);
                if (importer_.failed() > 0) {
                    summary += " (" + juce::String(importer_.failed()) + " failed";
                    if (!importer_.lastFailure().empty())
                        summary += ": " + juce::String(importer_.lastFailure());
                    summary += ")";
                }
                cancelTransfer(summary);
            }
            return;
        }

        if (transferKind_ == TransferKind::Export) {
            if (const auto* cur = exporter_.currentItem()) {
                status_.setText("Exporting " + juce::String(static_cast<int>(exporter_.index()) + 1) + " / "
                                    + juce::String(static_cast<int>(exporter_.total())) + ": "
                                    + juce::String(cur->name) + "...",
                                juce::dontSendNotification);
            }
            const bool running = exporter_.tick(
                now, synth_.link()->state(),
                [this](int slot, g2::u8 bank, g2::u8 prog) {
                    synth_.loadFromBank(slot, bank, prog, false);
                },
                [this](const BankExportMachine::Item& item, const g2::Patch& patch) -> bool {
                    try {
                        auto p = patch;
                        p.textHeader = g2::firmware::withFirmwareInfoHeader(
                            p.textHeader, g2::file::FileType::Patch, g2::firmware::analyze(p));
                        const auto bytes = g2::savePatch(p);
                        const auto safeBase = juce::String(g2::edit::fileNameForPatch(item.name)).trim();
                        const auto stem = safeBase.isEmpty() ? juce::String("Entry_") + juce::String(item.prog + 1) : safeBase;
                        juce::File out = exportDir_.getChildFile(stem + ".pch2");
                        for (int n = 2; out.existsAsFile(); ++n)
                            out = exportDir_.getChildFile(stem + "_" + juce::String(n) + ".pch2");
                        if (!bytes.empty() && out.replaceWithData(bytes.data(), bytes.size())) {
                            exportListLines_.add(juce::String(item.prog) + " " + out.getFileName());
                            return true;
                        }
                    } catch (const std::exception&) {
                    }
                    return false;
                },
                [this](const BankExportMachine::Item& item, const g2::Performance& perfIn) -> bool {
                    try {
                        auto perf = perfIn;
                        perf.textHeader = g2::firmware::withFirmwareInfoHeader(
                            perf.textHeader, g2::file::FileType::Performance, g2::firmware::analyze(perf));
                        const auto bytes = g2::savePerformance(perf);
                        const auto safeBase = juce::String(g2::edit::fileNameForPatch(item.name)).trim();
                        const auto stem = safeBase.isEmpty() ? juce::String("Entry_") + juce::String(item.prog + 1) : safeBase;
                        juce::File out = exportDir_.getChildFile(stem + ".prf2");
                        for (int n = 2; out.existsAsFile(); ++n)
                            out = exportDir_.getChildFile(stem + "_" + juce::String(n) + ".prf2");
                        if (!bytes.empty() && out.replaceWithData(bytes.data(), bytes.size())) {
                            exportListLines_.add(juce::String(item.prog) + " " + out.getFileName());
                            return true;
                        }
                    } catch (const std::exception&) {
                    }
                    return false;
                });
            if (!running) {
                if (!exportListLines_.isEmpty()) {
                    const juce::String listName = (type_ == 0 ? "PatchBank" : "PerfBank")
                                                + juce::String(exporter_.bank() + 1) + ".pchList";
                    exportDir_.getChildFile(listName).replaceWithText(exportListLines_.joinIntoString("\n") + "\n");
                }
                juce::String summary = "Exported " + juce::String(exporter_.succeeded())
                                     + " of " + juce::String(static_cast<int>(exporter_.total()))
                                     + " from Bank " + juce::String(exporter_.bank() + 1)
                                     + " to " + exportDir_.getFileName();
                if (exporter_.failed() > 0)
                    summary += " (" + juce::String(exporter_.failed()) + " failed)";
                cancelTransfer(summary);
            }
        }
    }

    SynthSync& synth_;
    std::function<void(std::function<void()>)> confirmDiscard_;
    int type_ = 0; // 0 = patches, 1 = performances
    int bank_ = 0;
    int sortMode_ = 0; // 0 = Num, 1 = Name, 2 = Cat
    juce::String filter_;
    std::map<int, std::map<int, std::pair<juce::String, std::uint8_t>>> names_;
    std::vector<int> visibleProgs_;
    ListRows bankRows_, progRows_;
    juce::ListBox banks_{"Banks"}, programs_{"Programs"};
    SegmentedBar sortSeg_{{"Num", "Name", "Cat"}};
    juce::TextButton importBank_{"Import Bank..."}, exportBank_{"Export Bank..."}, deleteBank_{"Delete Bank..."};
    juce::Label status_, slotLabel_{{}, "Slot:"};
    SegmentedBar slotSeg_{{"A", "B", "C", "D"}};
    juce::ToggleButton openInEditor_{"Open in editor"};
    juce::TextButton loadBtn_{"Load"}, storeBtn_{"Store Here"}, deleteBtn_{"Delete"}, cancelTransfer_{"Cancel"};
    std::unique_ptr<juce::FileChooser> chooser_;

    TransferKind transferKind_ = TransferKind::None;
    BankImportMachine importer_;
    BankExportMachine exporter_;
    std::map<std::uint8_t, juce::File> importFiles_;
    juce::File exportDir_;
    juce::StringArray exportListLines_;
};

} // namespace

LibraryStore LibraryStore::userSettings()
{
    LibraryStore store;
    store.get = [](const juce::String& key) { return g2ui::userSettings().getValue(key); };
    store.set = [](const juce::String& key, const juce::String& value) { g2ui::userSettings().setValue(key, value); };
    store.cacheFile = g2ui::userSettings().getFile().getSiblingFile("PatchLibrary.cache");
    return store;
}

// ---- The window's content -------------------------------------------------------------------------------------------------

class PatchLibraryPanel : public juce::Component,
                          private juce::TableListBoxModel,
                          private juce::Timer,
                          private juce::ChangeListener {
public:
    std::function<void()> onClose;

    PatchLibraryPanel(LibraryHost host, LibraryStore store)
        : host_(std::move(host)), store_(std::move(store)), scanner_(store_.cacheFile)
    {
        setLookAndFeel(&lookAndFeel_.get());
        setWantsKeyboardFocus(true);

        folders_.addLines(store_.get(kFoldersKey));
        folders_.removeEmptyStrings();
        {
            // A first use starts on G2fresh/Patches in the Music folder, made if missing (asked for after hand testing).
            std::vector<std::string> stored;
            for (const auto& f : folders_)
                stored.push_back(f.toStdString());
            const juce::File def{juce::String(defaultPatchFolder(
                juce::File::getSpecialLocation(juce::File::userMusicDirectory).getFullPathName().toStdString()))};
            const auto start = startingFolders(stored, store_.get(kDefaultFolderKey) == "1", def.getFullPathName().toStdString());
            if (start.addedDefault && (def.isDirectory() || def.createDirectory())) {
                folders_.add(def.getFullPathName());
                store_.set(kFoldersKey, folders_.joinIntoString("\n"));
                store_.set(kDefaultFolderKey, "1");
            }
        }
        model_.marks.setFavouritesText(store_.get(kFavouritesKey).toStdString());
        model_.marks.setRecentText(store_.get(kRecentKey).toStdString());

        // ---- source tabs (Disk | Synth Patches | Synth Perfs — classic Patch Browser Cmd/Ctrl-B)
        if (host_.synth != nullptr) {
            sourceSeg_.setTooltip("Browse files on disk or patches and performances stored in the synth's flash memory");
            sourceSeg_.onChange = [this](int idx) { setActiveTab(static_cast<PatchLibrary::Tab>(idx)); };
            addAndMakeVisible(sourceSeg_);
            synthPane_ = std::make_unique<SynthMemoryPane>(*host_.synth, host_.confirmDiscard);
            addChildComponent(*synthPane_);
        }

        // ---- search and compact segmented top bar (zero dropdown clutter)
        search_.setFont(theme::font());
        search_.setTextToShowWhenEmpty("Search names, notes, folders, modules, or \"v2.00\" / \"polyat\"...", kFaintText);
        search_.setSelectAllWhenFocused(true);
        search_.onTextChange = [this] {
            clearSearch_.setVisible(search_.getText().isNotEmpty());
            if (activeTab_ == PatchLibrary::Tab::Disk) {
                model_.query.text = search_.getText().toStdString();
                queryChanged();
            } else if (synthPane_) {
                synthPane_->setFilter(search_.getText());
            }
        };
        search_.onReturnKey = [this] { openSelected(); };
        search_.onEscapeKey = [this] { escape(); };
        search_.onListKey = [this](const juce::KeyPress& key) { return listKey(key); };
        addAndMakeVisible(search_);

        clearSearch_.setTooltip("Clear search");
        clearSearch_.onClick = [this] { search_.setText({}); };
        addChildComponent(clearSearch_);

        typeSeg_.onChange = [this](int idx) {
            model_.query.type = static_cast<g2::library::TypeFilter>(idx);
            queryChanged();
        };
        typeSeg_.setTooltip("Show all files, patches only, or performances only");
        addAndMakeVisible(typeSeg_);

        modules_.onClick = [this] { showModuleMenu(); };
        modules_.setTooltip("Filter to files containing specific modules");
        addAndMakeVisible(modules_);

        // ---- left facet sidebar (Smart views, clickable Folders/Banks, Filter pills, Categories with counts)
        FacetSidebar::Callbacks scb;
        scb.onAllFiles = [this] {
            model_.query.favourites = false;
            model_.query.recent = false;
            model_.query.unreadable = false;
            model_.query.folderPrefix.clear();
            queryChanged();
        };
        scb.onToggleStarred = [this] {
            model_.query.favourites = !model_.query.favourites;
            if (model_.query.favourites)
                model_.query.unreadable = false;
            queryChanged();
        };
        scb.onToggleRecent = [this] {
            model_.query.recent = !model_.query.recent;
            if (model_.query.recent)
                model_.query.unreadable = false;
            queryChanged();
        };
        scb.onToggleUnreadable = [this] {
            model_.query.unreadable = !model_.query.unreadable;
            queryChanged();
        };
        scb.onAddFolder = [this] { addFolder(); };
        scb.onSelectFolder = [this](const std::string& prefix) {
            model_.query.folderPrefix = (model_.query.folderPrefix == prefix) ? std::string() : prefix;
            model_.query.unreadable = false;
            queryChanged();
        };
        scb.onFolderContextMenu = [this](const juce::String& rootPath) { showFolderContextMenu(rootPath); };
        scb.onSelectCategory = [this](int cat) {
            model_.query.category = (model_.query.category == cat) ? -1 : cat;
            queryChanged();
        };
        scb.onToggleFilter = [this](FacetSidebar::ActionKind act) {
            if (act == FacetSidebar::ActionKind::ToggleV200)
                model_.query.customFirmwareOnly = !model_.query.customFirmwareOnly;
            else if (act == FacetSidebar::ActionKind::TogglePolyAt)
                model_.query.polyAtOnly = !model_.query.polyAtOnly;
            else if (act == FacetSidebar::ActionKind::ToggleRelVel)
                model_.query.relVelOnly = !model_.query.relVelOnly;
            else if (act == FacetSidebar::ActionKind::ToggleAudioIn)
                model_.query.audioIn = !model_.query.audioIn;
            else if (act == FacetSidebar::ActionKind::ToggleFits4)
                model_.query.fitsUnexpanded = !model_.query.fitsUnexpanded;
            queryChanged();
        };
        scb.onResetFilters = [this] {
            search_.setText({}, false);
            clearSearch_.setVisible(false);
            typeSeg_.setSelected(0);
            model_.clearFilters();
            updateModulesButton();
            rowsChanged(true);
            refreshSidebar();
        };
        sidebar_ = std::make_unique<FacetSidebar>(std::move(scb));
        sidebarViewport_.setViewedComponent(sidebar_.get(), false);
        sidebarViewport_.setScrollBarsShown(true, false);
        sidebarViewport_.setScrollBarThickness(8);
        addAndMakeVisible(sidebarViewport_);

        // ---- the list
        auto& header = table_.getHeader();
        const int sortable = juce::TableHeaderComponent::defaultFlags;
        const int fixed = juce::TableHeaderComponent::visible | juce::TableHeaderComponent::sortable;
        header.addColumn({}, static_cast<int>(Column::Favourite), 28, 28, 28, fixed);
        header.addColumn("Name", static_cast<int>(Column::Name), 240, 120, -1, sortable);
        header.addColumn("Type", static_cast<int>(Column::Type), 54, 50, 90, sortable);
        header.addColumn("Category", static_cast<int>(Column::Category), 84, 70, 130, sortable);
        header.addColumn("Voices", static_cast<int>(Column::Voices), 60, 58, 90, sortable);
        header.addColumn("Modules", static_cast<int>(Column::Modules), 68, 66, 90, sortable);
        header.addColumn("Load", static_cast<int>(Column::Load), 54, 52, 90, sortable);
        header.addColumn("Firmware", static_cast<int>(Column::Firmware), 66, 58, 94, sortable);
        header.addColumn("Version", static_cast<int>(Column::Version), 62, 60, 90, sortable);
        header.addColumn("Date", static_cast<int>(Column::Date), 92, 90, 120, sortable);
        header.addColumn("Folder", static_cast<int>(Column::Folder), 200, 50, -1, sortable);
        header.setSortColumnId(static_cast<int>(Column::Name), true);
        header.setStretchToFitActive(true); // the columns share the list's width
        table_.getViewport()->setScrollBarsShown(true, false);
        header.setColour(juce::TableHeaderComponent::backgroundColourId, juce::Colour(0xff26282c));
        header.setColour(juce::TableHeaderComponent::textColourId, kDimText);
        header.setColour(juce::TableHeaderComponent::outlineColourId, juce::Colour(0xff3a3d44));
        header.setColour(juce::TableHeaderComponent::highlightColourId, juce::Colour(0xff32353b));
        table_.setModel(this);
        table_.setRowHeight(22);
        table_.setHeaderHeight(24);
        table_.setColour(juce::ListBox::backgroundColourId, kListBackground);
        table_.onKey = [this](const juce::KeyPress& key) { return tableKey(key); };
        addAndMakeVisible(table_);
        for (auto* link : {&factoryLink_, &communityLink_}) {
            link->setFont(theme::font(), false, juce::Justification::centred);
            addChildComponent(*link);
        }
        showFolder_.onClick = [this] {
            if (!folders_.isEmpty())
                juce::File(folders_[0]).revealToUser();
        };
        addChildComponent(showFolder_);
        addAndMakeVisible(detail_);

        // ---- the bottom action bar (direct 1-click controls, zero dropdowns)
        status_.setFont(theme::font());
        status_.setMinimumHorizontalScale(0.8f);
        addAndMakeVisible(status_);
        rescan_.onClick = [this] { rescan(); };
        rescan_.setTooltip("Look in the folders again for new, changed and removed files (Cmd/Ctrl-R)");
        onSelect_.setTooltip("Audition every file as it is selected (off: Space auditions the selected file)");
        onSelect_.onClick = [this] {
            if (onSelect_.getToggleState())
                auditionSelected();
        };
        audition_.onClick = [this] { toggleAudition(); };
        slotStrip_.onSlot = [this](int s) { openInSlot(s); };
        open_.onClick = [this] { openSelected(); };
        open_.setTooltip("Open the file in the editor, as File > Open (Return, or a double-click)");
        for (auto* b : {&rescan_, &audition_, &open_})
            addAndMakeVisible(*b);
        addAndMakeVisible(slotStrip_);
        addAndMakeVisible(onSelect_);

        if (host_.synth != nullptr)
            host_.synth->addChangeListener(this);
        host_.doc.addChangeListener(this);
        updateModulesButton();
        setSize(1260, 720);
        rescan();
    }

    ~PatchLibraryPanel() override
    {
        stopAudition();
        host_.doc.removeChangeListener(this);
        if (host_.synth != nullptr)
            host_.synth->removeChangeListener(this);
        table_.setModel(nullptr);
        setLookAndFeel(nullptr);
    }

    bool scanning() const { return scanning_; }

    // The window opened (again): what changed on disk since shows, and typing searches.
    void opened(PatchLibrary::Tab tab = PatchLibrary::Tab::Disk)
    {
        setActiveTab(tab);
        if (tab == PatchLibrary::Tab::Disk && !scanning_)
            rescan();
        startTimerHz(20);
        search_.grabKeyboardFocus();
    }

    void setActiveTab(PatchLibrary::Tab tab)
    {
        if (host_.synth == nullptr)
            tab = PatchLibrary::Tab::Disk;
        if (tab != PatchLibrary::Tab::Disk)
            stopAudition();
        activeTab_ = tab;
        sourceSeg_.setSelected(static_cast<int>(tab));
        const bool disk = (tab == PatchLibrary::Tab::Disk);
        for (juce::Component* c : std::initializer_list<juce::Component*>{
                 &typeSeg_, &modules_, &sidebarViewport_, &table_, &detail_, &rescan_, &audition_, &open_, &slotStrip_,
                 &onSelect_, &status_})
            c->setVisible(disk);
        if (synthPane_) {
            synthPane_->setVisible(!disk);
            if (!disk) {
                synthPane_->setType(tab == PatchLibrary::Tab::SynthPerfs ? 1 : 0);
                synthPane_->setFilter(search_.getText());
                synthPane_->refresh();
            }
        }
        search_.setTextToShowWhenEmpty(
            disk ? "Search names, notes, folders, modules, or \"v2.00\" / \"polyat\"..."
                 : "Filter programs in this bank by number, name, or category...",
            kFaintText);
        if (disk) {
            model_.query.text = search_.getText().toStdString();
            queryChanged();
        }
        updateEmptyLinks();
        resized();
        repaint();
    }
    // The window closed.
    void closed()
    {
        stopAudition();
        onSelect_.setToggleState(false, juce::dontSendNotification);
    }

    void searchFor(const juce::String& words)
    {
        search_.setText(words, false);
        model_.query.text = words.toStdString();
        queryChanged();
    }

    void selectNamed(const juce::String& name)
    {
        for (int row = 0; row < model_.rowCount(); ++row)
            if (text(model_.entry(row).name()).containsIgnoreCase(name)) {
                model_.select(row);
                rowsChanged(true);
                break;
            }
        showPicture(); // now, not when the timer comes to it
    }

    void paint(juce::Graphics& g) override { g.fillAll(kBackground); }

    void paintOverChildren(juce::Graphics& g) override
    {
        if (activeTab_ != PatchLibrary::Tab::Disk)
            return;
        // An empty list says what to do about it.
        juce::String hint;
        if (folders_.isEmpty())
            hint = "Add a folder of G2 patches (.pch2) and performances (.prf2): click \"+ Add\" next to FOLDERS in the sidebar.\n\n"
                   "G2fresh comes without patches. It reads yours where they are, with their subfolders, and never "
                   "changes them.";
        else if (model_.index.size() == 0 && !scanning_)
            hint = "No .pch2 or .prf2 file in "
                 + (folders_.size() == 1 ? juce::File(folders_[0]).getParentDirectory().getFileName() + "/" + juce::File(folders_[0]).getFileName()
                                         : juce::String("the chosen folders"))
                 + " yet. Put your patches there (subfolders too), or click \"+ Add\" next to FOLDERS in the sidebar.\n\n"
                   "G2fresh comes without patches. You can download these, unzip them into the folder, then Rescan:";
        else if (model_.rowCount() == 0 && !scanning_)
            hint = "No file matches the search and the filters.";
        if (hint.isEmpty())
            return;
        g.setColour(kDimText);
        g.setFont(theme::font());
        auto area = table_.getBounds().reduced(40).withTrimmedTop(table_.getHeaderHeight());
        if (factoryLink_.isVisible())
            area = area.withBottom(factoryLink_.getY() - 10); // above the links
        g.drawFittedText(hint, area, juce::Justification::centredBottom, 6);
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced(10);
        // Single sleek top bar: [Disk | Synth Patches | Synth Perfs] | Search (+ clear x) | [All | Patches | Perfs] | + Module filter
        auto top = r.removeFromTop(28);
        if (host_.synth != nullptr) {
            sourceSeg_.setBounds(top.removeFromLeft(252));
            top.removeFromLeft(8);
        }
        if (activeTab_ == PatchLibrary::Tab::Disk) {
            const int modW = model_.query.modules.empty() ? 98 : 176;
            modules_.setBounds(top.removeFromRight(modW));
            top.removeFromRight(8);
            typeSeg_.setBounds(top.removeFromRight(186));
            top.removeFromRight(8);
        }
        search_.setBounds(top);
        clearSearch_.setBounds(top.getRight() - 24, top.getY() + 3, 21, top.getHeight() - 6);
        r.removeFromTop(8);

        if (activeTab_ != PatchLibrary::Tab::Disk && synthPane_) {
            synthPane_->setBounds(r);
            return;
        }

        // Bottom bar: Rescan | Status ... | Auto-Audition | Audition | Slot [A][B][C][D] | Open
        auto bottom = r.removeFromBottom(28);
        rescan_.setBounds(bottom.removeFromLeft(74));
        bottom.removeFromLeft(8);
        open_.setBounds(bottom.removeFromRight(78));
        bottom.removeFromRight(8);
        slotStrip_.setBounds(bottom.removeFromRight(140));
        bottom.removeFromRight(8);
        audition_.setBounds(bottom.removeFromRight(114));
        bottom.removeFromRight(8);
        onSelect_.setBounds(bottom.removeFromRight(136));
        bottom.removeFromRight(8);
        status_.setBounds(bottom);
        r.removeFromBottom(8);

        // 3-pane body: Left Facet Sidebar | Middle Patch Table | Right Preview & Details
        const int sidebarW = juce::jlimit(188, 224, getWidth() * 17 / 100);
        sidebarViewport_.setBounds(r.removeFromLeft(sidebarW));
        r.removeFromLeft(8);
        detail_.setBounds(r.removeFromRight(juce::jlimit(270, 360, getWidth() * 27 / 100)));
        r.removeFromRight(8);
        table_.setBounds(r);
        refreshSidebar();
        {
            // The links under the empty list's hint.
            auto links = r.withTrimmedTop(r.getHeight() / 2 + 30).reduced(40, 0);
            factoryLink_.setBounds(links.removeFromTop(24));
            communityLink_.setBounds(links.removeFromTop(24));
            links.removeFromTop(8);
            showFolder_.setBounds(links.removeFromTop(26).withSizeKeepingCentre(220, 26));
        }
        updateEmptyLinks();
        pictureDue_ = juce::Time::getMillisecondCounter() + 150; // the picture's room may have changed
    }

    bool keyPressed(const juce::KeyPress& key) override
    {
        const auto cmd = juce::ModifierKeys::commandModifier;
        if (key == juce::KeyPress::escapeKey)
            return escape(), true;
        if (key == juce::KeyPress::returnKey)
            return openSelected(), true;
        if (key == juce::KeyPress('f', cmd, 0))
            return search_.grabKeyboardFocus(), true;
        if (key == juce::KeyPress('d', cmd, 0))
            return toggleStar(model_.selectedRow()), true;
        if (key == juce::KeyPress('r', cmd, 0))
            return rescan(), true;
        if ((key == juce::KeyPress('w', cmd, 0) || key == juce::KeyPress('b', cmd, 0)) && onClose)
            return onClose(), true;
        return listKey(key);
    }

private:
    // ---- TableListBoxModel
    int getNumRows() override { return model_.rowCount(); }

    void paintRowBackground(juce::Graphics& g, int row, int, int, bool selected) override
    {
        if (selected)
            g.fillAll(table_.hasKeyboardFocus(true) || search_.hasKeyboardFocus(true) ? kSelection : kSelection.withMultipliedSaturation(0.55f));
        else if (row % 2 != 0)
            g.fillAll(juce::Colour(0xff222428));
    }

    void paintCell(juce::Graphics& g, int row, int columnId, int width, int height, bool selected) override
    {
        if (row >= model_.rowCount())
            return;
        const Entry& e = model_.entry(row);
        const auto column = static_cast<Column>(columnId);
        const auto area = juce::Rectangle<int>(0, 0, width, height);
        if (column == Column::Favourite) {
            juce::Path star;
            star.addStar(area.toFloat().getCentre(), 5, 3.2f, 7.0f);
            if (model_.marks.favourite(e.path)) {
                g.setColour(kStar);
                g.fillPath(star);
            } else {
                g.setColour(selected ? juce::Colours::white.withAlpha(0.5f) : juce::Colour(0xff4a4f58));
                g.strokePath(star, juce::PathStrokeType(1.0f));
            }
            return;
        }
        auto r = area.reduced(6, 0);
        juce::Colour colour = column == Column::Name ? juce::Colours::white : kDimText;
        if (!e.readable())
            colour = kProblem;
        else if (column == Column::Firmware) {
            if (e.requiresCustomFirmware())
                colour = kAmber;
            else if (e.recommendsCustomFirmware())
                colour = juce::Colour(0xff67c7e8);
            else
                colour = kFaintText;
        }
        else if (column == Column::Version && e.converted())
            colour = kAmber; // converted when it is opened
        else if (column == Column::Load && e.voiceLoad() > 1000)
            colour = kProblem;
        if (selected)
            colour = juce::Colours::white;
        if (column == Column::Name && e.path == auditioned_) {
            // The file that plays.
            juce::Path play;
            const auto c = r.removeFromLeft(14).toFloat().getCentre();
            play.addTriangle(c.x - 4.0f, c.y - 5.0f, c.x - 4.0f, c.y + 5.0f, c.x + 5.0f, c.y);
            g.setColour(selected ? juce::Colours::white : kPlaying);
            g.fillPath(play);
            if (!selected)
                colour = kPlaying;
        }
        const bool number = column == Column::Voices || column == Column::Modules || column == Column::Load || column == Column::Version;
        g.setColour(colour);
        g.setFont(theme::font());
        auto shown = text(PatchLibraryModel::cell(e, column));
        if (column == Column::Folder) {
            // A folder too long for its column keeps its end: the folder the file is in says the most.
            const auto ellipsis = juce::String::fromUTF8("\xe2\x80\xa6/");
            const auto whole = shown;
            while (shown.containsChar('/') && juce::GlyphArrangement::getStringWidthInt(theme::font(), ellipsis + shown) > r.getWidth())
                shown = shown.fromFirstOccurrenceOf("/", false, false);
            if (shown != whole)
                shown = ellipsis + shown;
        }
        g.drawText(shown, r, number ? juce::Justification::centredRight : juce::Justification::centredLeft, true);
    }

    void sortOrderChanged(int columnId, bool forwards) override
    {
        model_.sortBy(static_cast<Column>(columnId), forwards);
        rowsChanged(true);
    }

    void cellClicked(int row, int columnId, const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu())
            showRowMenu(row);
        else if (static_cast<Column>(columnId) == Column::Favourite)
            toggleStar(row);
    }

    void cellDoubleClicked(int, int columnId, const juce::MouseEvent&) override
    {
        if (static_cast<Column>(columnId) != Column::Favourite)
            openSelected();
    }

    void selectedRowsChanged(int row) override
    {
        if (updating_)
            return;
        model_.select(row);
        selectionChanged();
    }

    void returnKeyPressed(int) override { openSelected(); }

    juce::String getCellTooltip(int row, int columnId) override
    {
        if (row >= model_.rowCount())
            return {};
        const Entry& e = model_.entry(row);
        if (!e.readable())
            return text(e.name() + "\nCannot be read: " + e.error);
        switch (static_cast<Column>(columnId)) {
        case Column::Favourite: return "Star this file (Cmd/Ctrl-D)";
        case Column::Firmware: {
            if (e.requiresCustomFirmware()) {
                std::string custom;
                for (const auto& m : e.modules) {
                    if (const auto* def = g2::db::find(m.type); def != nullptr && def->minFirmware >= 200) {
                        if (!custom.empty())
                            custom += ", ";
                        custom += def->shortName;
                    }
                }
                return text("Requires G2X+ firmware " + g2::firmware::formatVersion(e.minFirmware)
                            + (custom.empty() ? std::string() : " (custom modules: " + custom + ")"));
            }
            if (e.recommendsCustomFirmware())
                return text("Stock OS compatible (falls back to channel aftertouch); full per-voice PolyAT on G2X+ "
                            + g2::firmware::formatVersion(e.recFirmware)
                            + (e.usesRelVel ? " + Release Velocity" : ""));
            if (e.usesRelVel)
                return "Stock OS v1.40+ (uses Release Velocity)";
            return "Stock OS v1.40+";
        }
        case Column::Version: return e.converted() ? "An older file format: converted when it is opened" : juce::String();
        case Column::Load: return "One voice's share of a DSP, estimated by G2fresh (the larger of cycles and memory)";
        case Column::Folder: return text(e.path);
        case Column::Name:
        case Column::Type:
        case Column::Category:
        case Column::Voices:
        case Column::Modules:
        case Column::Date: break;
        }
        return {};
    }

    // ---- Keys
    // Up, Down, Page Up and Page Down move the selection from anywhere in the window.
    bool listKey(const juce::KeyPress& key)
    {
        const int page = std::max(1, table_.getHeight() / table_.getRowHeight() - 2);
        int delta = 0;
        if (key.isKeyCode(juce::KeyPress::upKey))
            delta = -1;
        else if (key.isKeyCode(juce::KeyPress::downKey))
            delta = 1;
        else if (key.isKeyCode(juce::KeyPress::pageUpKey))
            delta = -page;
        else if (key.isKeyCode(juce::KeyPress::pageDownKey))
            delta = page;
        else
            return false;
        model_.step(delta);
        rowsChanged(true);
        // The keyboard is in the list from here (Space auditions there); typing takes it back to the search field.
        if (!table_.hasKeyboardFocus(true))
            table_.grabKeyboardFocus();
        return true;
    }

    // In the list: Space auditions, and typing goes on in the search field.
    bool tableKey(const juce::KeyPress& key)
    {
        if (key.getModifiers().isCommandDown() || key.getModifiers().isCtrlDown())
            return false;
        if (key == juce::KeyPress::spaceKey) {
            toggleAudition();
            return true;
        }
        if (key == juce::KeyPress::backspaceKey) {
            search_.setText(search_.getText().dropLastCharacters(1));
            return true;
        }
        const auto c = key.getTextCharacter();
        if (c > ' ' && c != 0x7f && !key.isKeyCode(juce::KeyPress::deleteKey)) {
            search_.setText(search_.getText() + juce::String::charToString(c));
            search_.grabKeyboardFocus();
            search_.setHighlightedRegion({});
            search_.moveCaretToEnd();
            return true;
        }
        return false;
    }

    // Escape: stops an audition, else empties the search, else closes the window.
    void escape()
    {
        if (!auditioned_.empty())
            stopAudition();
        else if (search_.getText().isNotEmpty())
            search_.setText({});
        else if (onClose)
            onClose();
    }

    // ---- Rows and selection
    void refreshSidebar()
    {
        if (sidebar_ != nullptr) {
            const int w = juce::jmax(160, sidebarViewport_.getWidth() - sidebarViewport_.getScrollBarThickness());
            sidebar_->rebuild(model_, folders_, w);
        }
    }

    void queryChanged()
    {
        model_.refresh();
        rowsChanged(true);
        refreshSidebar();
    }

    // The model's rows changed: the list follows. `show` scrolls to the selection (not while a scan adds rows).
    void rowsChanged(bool show)
    {
        updating_ = true;
        table_.updateContent();
        // (the width left beside the scroll bar, which comes and goes with the rows)
        table_.getHeader().resizeAllColumnsToFit(table_.getVisibleContentWidth());
        const int row = model_.selectedRow();
        if (row >= 0)
            table_.selectRow(row, !show, true);
        else
            table_.deselectAllRows();
        updating_ = false;
        table_.repaint();
        updateEmptyLinks();
        repaint(); // the hint over an empty list
        selectionChanged();
    }

    void selectionChanged()
    {
        const Entry* e = model_.selected();
        const bool starred = e != nullptr && model_.marks.favourite(e->path);
        if ((e == nullptr) != !shown_ || (e != nullptr && (!(*e == *shown_) || starred != shownStarred_))) {
            const bool sameFile = e != nullptr && shown_ && e->path == shown_->path && e->size == shown_->size && e->mtime == shown_->mtime;
            shown_ = e != nullptr ? std::optional<Entry>(*e) : std::nullopt;
            shownStarred_ = starred;
            detail_.show(e, starred);
            if (!sameFile) {
                detail_.setPicture({});
                pictureDue_ = juce::Time::getMillisecondCounter() + 120; // not for every row an arrow key passes
                if (onSelect_.getToggleState())
                    auditionDue_ = juce::Time::getMillisecondCounter() + 300;
            }
        }
        updateButtons();
    }

    void updateStatus()
    {
        const auto* synth = host_.synth;
        if (!auditioned_.empty() && synth != nullptr) {
            Entry playing;
            playing.path = auditioned_;
            status_.setText("Auditioning \"" + text(playing.name()) + "\" on " + synth->statusText()
                                + ". The open patch is untouched: Space or Escape stops the audition, Return opens the file.",
                            juce::dontSendNotification);
            status_.setColour(juce::Label::textColourId, kPlaying);
            return;
        }
        juce::String s = text(model_.status(scanning_));
        if (message_.isNotEmpty())
            s << "  |  " << message_;
        else if (synth == nullptr || !synth->ready())
            s << "  |  To hear a file with Space, connect a G2 (Synth menu)";
        status_.setText(s, juce::dontSendNotification);
        status_.setColour(juce::Label::textColourId, kDimText);
    }

    void updateButtons()
    {
        const Entry* e = model_.selected();
        const bool ready = host_.synth != nullptr && host_.synth->ready();
        const bool playing = e != nullptr && e->path == auditioned_;
        open_.setEnabled(e != nullptr);
        audition_.setEnabled(ready && ((e != nullptr && e->readable()) || !auditioned_.empty()));
        audition_.setButtonText(playing || (e == nullptr && !auditioned_.empty()) ? "Stop Audition" : "Audition");
        audition_.setTooltip(ready ? "Play the selected file on " + host_.synth->statusText()
                                         + " without changing the open patch (Space); what was there comes back when "
                                           "the audition stops or this window closes"
                                   : juce::String("Connect a G2 first (Synth menu): the Emulated G2, or a G2 on USB"));
        onSelect_.setEnabled(ready);
        slotStrip_.setSlotsEnabled(
            e != nullptr && slotsOffered(*e),
            host_.doc.isPerformance()
                ? "Click A, B, C, or D to load the selected patch into that performance slot"
                : "Click A, B, C, or D to open the selected patch and send it directly to that synth slot");
        updateStatus();
    }

    // ---- The scan
    void rescan()
    {
        std::vector<std::filesystem::path> folders;
        for (const auto& f : folders_)
            folders.push_back(toPath(juce::File(f)));
        // The files of a folder that is no longer chosen go at once; the others stay until the scan says otherwise.
        std::vector<std::string> gone;
        for (const auto& e : model_.index.entries()) {
            bool chosen = false;
            for (const auto& f : folders_)
                chosen = chosen || juce::File(text(e.path)).isAChildOf(juce::File(f));
            if (!chosen)
                gone.push_back(e.path);
        }
        for (const auto& path : gone)
            model_.index.remove(path);
        if (!gone.empty()) {
            model_.refresh();
            rowsChanged(false);
        }
        scanner_.start(std::move(folders));
        scanning_ = true;
        message_.clear();
        startTimerHz(20);
        updateStatus();
    }

    void timerCallback() override
    {
        const auto now = juce::Time::getMillisecondCounter();
        if (scanning_) {
            auto update = scanner_.take();
            for (auto& e : update.found)
                model_.index.upsert(std::move(e));
            for (const auto& path : update.removed)
                model_.index.remove(path);
            rowsStale_ = rowsStale_ || !update.found.empty() || !update.removed.empty();
            if (update.finished || (!scanner_.running() && !rowsStale_)) {
                scanning_ = false;
                updateEmptyLinks();

                if (update.finished && update.stats.read > 0)
                    message_ = "Read " + juce::String(static_cast<int>(update.stats.read)) + " new or changed "
                               + (update.stats.read == 1 ? "file" : "files") + " in "
                               + juce::String(update.milliseconds / 1000.0, 1) + " s";
            }
            // The list fills as the scan goes, a few times a second.
            if (rowsStale_ && (!scanning_ || now - lastRefresh_ > 250)) {
                rowsStale_ = false;
                lastRefresh_ = now;
                model_.refresh();
                rowsChanged(false);
                refreshSidebar();
            }
            if (!scanning_)
                updateStatus();
        }
        if (pictureDue_ != 0 && now >= pictureDue_)
            showPicture();
        if (auditionDue_ != 0 && now >= auditionDue_) {
            auditionDue_ = 0;
            if (onSelect_.getToggleState())
                auditionSelected();
        }
        if (!scanning_ && pictureDue_ == 0 && auditionDue_ == 0 && !isShowing())
            stopTimer(); // nothing to wait for behind a closed window
    }

    // ---- Files
    // Loads a file as File > Open would (conversion and repairs included) into a document of its own. Returns why
    // not, or "".
    static juce::String load(const Entry& e, PatchDocument& into)
    {
        const auto file = toFile(e.path);
        juce::MemoryBlock data;
        if (!file.loadFileAsData(data))
            return "cannot be read";
        try {
            const auto* p = static_cast<const std::uint8_t*>(data.getData());
            into.loadBytes(std::vector<std::uint8_t>(p, p + data.getSize()));
            into.setFile(file);
        } catch (const g2::ChecksumError&) {
            return "its checksum is wrong (Open asks what to do)";
        } catch (const std::exception& ex) {
            return ex.what();
        }
        return {};
    }

    void showPicture()
    {
        pictureDue_ = 0;
        const Entry* e = model_.selected();
        const auto room = detail_.pictureArea().reduced(4);
        if (e == nullptr || !e->readable() || room.isEmpty()) {
            detail_.setPicture({});
            return;
        }
        PatchDocument doc;
        if (load(*e, doc).isNotEmpty()) {
            detail_.setPicture({});
            return;
        }
        const float pixels = static_cast<float>(juce::jlimit(1.0, 2.0, juce::Desktop::getInstance().getDisplays().getPrimaryDisplay() != nullptr
                                                                           ? juce::Desktop::getInstance().getDisplays().getPrimaryDisplay()->scale
                                                                           : 1.0));
        detail_.setPicture(filePicture(doc, room.getWidth(), room.getHeight(), pixels));
    }

    void openSelected()
    {
        const Entry* e = model_.selected();
        if (e == nullptr || !host_.confirmDiscard || !host_.openFile)
            return;
        const auto path = e->path;
        host_.confirmDiscard([safe = juce::Component::SafePointer<PatchLibraryPanel>(this), path] {
            if (safe != nullptr)
                safe->open(path, -1);
        });
    }

    // Opens a file in the editor (the document is replaced); `slot` >= 0 also sends it to that slot of the synth, as
    // the original's Open To.
    void open(const std::string& path, int slot)
    {
        const auto file = toFile(path);
        // The file that plays, opened where the editor is live: it stays in its slot and the sound goes on. Else
        // the synth gets back what it had before the document changes.
        const bool adopted = path == auditioned_ && host_.synth != nullptr && !host_.doc.isPerformance() && host_.synth->adoptAudition(0);
        stopAudition();
        host_.openFile(file);
        if (host_.doc.file() != file) {
            if (adopted)
                host_.doc.sendChangeMessage(); // not opened after all: the live editing brings the document back
            return; // (unreadable, or a question is being asked)
        }
        model_.opened(path);
        store_.set(kRecentKey, text(model_.marks.recentText()));
        auto* synth = host_.synth;
        if (synth != nullptr && synth->ready()) {
            if (slot >= 0 && !host_.doc.isPerformance())
                synth->sendPatch(slot);
            // The original's Open downloads to the synth (CPatchFilePort::LoadComplete 0x6cbce). G2fresh's does not on a
            // G2 (see README), but the Emulated G2 is there to play the document: when the editor is not live on it,
            // or will not be (a performance opened over a live patch, or the reverse, ends the live editing), the
            // document is sent.
            else if (synth->kind() == SynthSync::Kind::Emulated
                     && (host_.doc.isPerformance() ? !synth->performanceBound() : synth->boundSlot() < 0)) {
                if (host_.doc.isPerformance())
                    synth->sendPerformance();
                else
                    synth->sendPatchAlone();
            }
        }
        rowsChanged(false);
    }

    // Whether "Open in Slot" applies: a patch, into the open performance, or to a slot of the connected synth.
    bool slotsOffered(const Entry& e) const
    {
        if (!e.readable() || e.performance)
            return false;
        return host_.doc.isPerformance() || (host_.synth != nullptr && host_.synth->ready());
    }

    void openInSlot(int slot)
    {
        const Entry* e = model_.selected();
        if (e == nullptr || !slotsOffered(*e))
            return;
        const auto path = e->path;
        if (!host_.doc.isPerformance()) {
            if (host_.confirmDiscard)
                host_.confirmDiscard([safe = juce::Component::SafePointer<PatchLibraryPanel>(this), path, slot] {
                    if (safe != nullptr)
                        safe->open(path, slot);
                });
            return;
        }
        // Into the performance: the slot's patch is replaced, as one undo step.
        PatchDocument loaded;
        if (const auto error = load(*e, loaded); error.isNotEmpty() || loaded.isPerformance()) {
            say(text(e->name()) + ": " + (error.isNotEmpty() ? error : juce::String("not a patch")));
            return;
        }
        host_.doc.setSlot(slot);
        if (path == auditioned_ && host_.synth != nullptr)
            host_.synth->adoptAudition(slot); // it plays there already: it stays
        stopAudition();
        const g2::Patch patch = loaded.patch();
        if (host_.doc.perform("Open in Slot " + slotLetter(slot), [&patch](g2::Patch& p) { p = patch; })) {
            host_.doc.setName(loaded.name());
            model_.opened(path);
            store_.set(kRecentKey, text(model_.marks.recentText()));
            say("\"" + loaded.name() + "\" is in slot " + slotLetter(slot) + " of the performance (Edit > Undo takes it out)");
        }
    }

    // ---- Audition
    void toggleAudition()
    {
        const Entry* e = model_.selected();
        if (!auditioned_.empty() && (e == nullptr || e->path == auditioned_))
            stopAudition();
        else
            auditionSelected();
    }

    void auditionSelected()
    {
        auditionDue_ = 0;
        const Entry* e = model_.selected();
        auto* synth = host_.synth;
        if (e == nullptr || synth == nullptr || !synth->ready() || e->path == auditioned_)
            return;
        if (!e->readable()) {
            say(text(e->name()) + " cannot be read");
            return;
        }
        PatchDocument loaded;
        if (const auto error = load(*e, loaded); error.isNotEmpty()) {
            say(text(e->name()) + ": " + error);
            return;
        }
        message_.clear();
        if (loaded.isPerformance())
            synth->audition(*loaded.performance(), loaded.performanceName().toStdString());
        else
            synth->audition(loaded.patch(), loaded.name().toStdString());
        auditioned_ = e->path;
        table_.repaint();
        updateButtons();
    }

    void stopAudition()
    {
        auditionDue_ = 0;
        if (host_.synth != nullptr)
            host_.synth->endAudition();
        if (auditioned_.empty())
            return;
        auditioned_.clear();
        table_.repaint();
        updateButtons();
    }

    void changeListenerCallback(juce::ChangeBroadcaster* source) override
    {
        // The synth went, or got something else: no audition left to stop.
        if (source == host_.synth && !auditioned_.empty() && !host_.synth->auditioning()) {
            auditioned_.clear();
            table_.repaint();
        }
        if (isShowing())
            updateButtons();
    }

    // ---- Stars
    void toggleStar(int row)
    {
        if (row < 0 || row >= model_.rowCount())
            return;
        model_.toggleFavourite(row);
        store_.set(kFavouritesKey, text(model_.marks.favouritesText()));
        rowsChanged(false);
        refreshSidebar();
    }

    // ---- Menus
    void say(const juce::String& message)
    {
        message_ = message;
        updateStatus();
    }

    void updateModulesButton()
    {
        juce::StringArray names;
        for (const auto type : model_.query.modules)
            if (const auto* def = g2::db::find(type))
                names.add(def->shortName);
        modules_.setButtonText(names.isEmpty() ? juce::String("+ Module") : "Mod: " + names.joinIntoString(" + "));
        resized();
    }

    void showModuleMenu()
    {
        juce::PopupMenu menu;
        menu.addItem(1, "Any Modules", !model_.query.modules.empty());
        menu.addSeparator();
        const auto categories = g2::db::categories();
        for (std::size_t c = 0; c < categories.size(); ++c) {
            std::vector<const g2::db::ModuleDef*> defs;
            for (const auto& def : g2::db::modules())
                if (def.selectable && def.kind == g2::db::ModuleKind::Module && def.category == static_cast<int>(c))
                    defs.push_back(&def);
            std::sort(defs.begin(), defs.end(), [](const auto* a, const auto* b) { return a->browserOrder < b->browserOrder; });
            juce::PopupMenu sub;
            bool any = false;
            for (const auto* def : defs) {
                const bool chosen = std::find(model_.query.modules.begin(), model_.query.modules.end(), def->typeId)
                                    != model_.query.modules.end();
                any = any || chosen;
                sub.addItem(100 + def->typeId, def->longName != nullptr ? juce::String(def->shortName) + "  -  " + def->longName
                                                                         : juce::String(def->shortName),
                            true, chosen);
            }
            if (!defs.empty())
                menu.addSubMenu(categories[c].name, sub, true, juce::Image(), any);
        }
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(modules_),
                           [safe = juce::Component::SafePointer<PatchLibraryPanel>(this)](int id) {
                               if (safe == nullptr || id == 0)
                                   return;
                               auto& chosen = safe->model_.query.modules;
                               if (id == 1) {
                                   chosen.clear();
                               } else {
                                   const auto type = static_cast<std::uint8_t>(id - 100);
                                   if (const auto it = std::find(chosen.begin(), chosen.end(), type); it != chosen.end())
                                       chosen.erase(it);
                                   else
                                       chosen.push_back(type);
                               }
                               safe->updateModulesButton();
                               safe->queryChanged();
                           });
    }

    void showFolderContextMenu(const juce::String& rootPath)
    {
        const juce::File folder(rootPath);
        juce::PopupMenu menu;
#if JUCE_MAC
        menu.addItem(1, "Show Folder in Finder", folder.isDirectory());
#else
        menu.addItem(1, "Show Folder", folder.isDirectory());
#endif
        menu.addItem(2, "Remove from Library (files stay on disk)");
        menu.showMenuAsync(juce::PopupMenu::Options(),
                           [safe = juce::Component::SafePointer<PatchLibraryPanel>(this), rootPath](int id) {
                               if (safe == nullptr || id == 0)
                                   return;
                               if (id == 1)
                                   juce::File(rootPath).revealToUser();
                               else if (id == 2) {
                                   const std::string leaf = juce::File(rootPath).getFileName().toStdString();
                                   if (safe->model_.query.folderPrefix == leaf
                                       || safe->model_.query.folderPrefix.rfind(leaf + "/", 0) == 0)
                                       safe->model_.query.folderPrefix.clear();
                                   safe->folders_.removeString(rootPath);
                                   safe->foldersChanged();
                               }
                           });
    }

    void addFolder()
    {
        const auto start = folders_.isEmpty() ? juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
                                              : juce::File(folders_[folders_.size() - 1]).getParentDirectory();
        chooser_ = std::make_unique<juce::FileChooser>("Add a folder of G2 patches to the library", start);
        chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                              [safe = juce::Component::SafePointer<PatchLibraryPanel>(this)](const juce::FileChooser& fc) {
                                  const auto folder = fc.getResult();
                                  if (safe == nullptr || !folder.isDirectory())
                                      return;
                                  safe->folders_.addIfNotAlreadyThere(folder.getFullPathName());
                                  safe->foldersChanged();
                              });
    }

    void foldersChanged()
    {
        store_.set(kFoldersKey, folders_.joinIntoString("\n"));
        refreshSidebar();
        rescan();
        repaint();
    }

    // A right-click on a file: as the original's (a slot per item for a patch, Load for a performance), without its
    // Save In Synth, and with G2fresh's own items.
    void showRowMenu(int row)
    {
        if (row < 0 || row >= model_.rowCount())
            return;
        const Entry& e = model_.entry(row);
        const bool ready = host_.synth != nullptr && host_.synth->ready();
        juce::PopupMenu menu;
        menu.addItem(1, "Open");
        if (!e.performance)
            for (int s = 0; s < 4; ++s)
                menu.addItem(10 + s, "Open in Slot " + slotLetter(s), slotsOffered(e));
        menu.addSeparator();
        menu.addItem(2, e.path == auditioned_ ? "Stop Audition" : "Audition", ready && e.readable());
        menu.addItem(5, "Store in Synth...", ready && e.readable());
        menu.addItem(3, model_.marks.favourite(e.path) ? "Remove the Star" : "Star");
        menu.addSeparator();
        menu.addItem(4, "Show the File");
        menu.showMenuAsync(juce::PopupMenu::Options(), [safe = juce::Component::SafePointer<PatchLibraryPanel>(this), path = e.path](int id) {
            if (safe == nullptr || id == 0)
                return;
            // The row the menu was for, wherever it is now.
            const int at = safe->model_.rowOf(path);
            if (at < 0)
                return;
            safe->model_.select(at);
            safe->rowsChanged(false);
            if (id == 1)
                safe->openSelected();
            else if (id == 2)
                safe->toggleAudition();
            else if (id == 3)
                safe->toggleStar(at);
            else if (id == 4)
                toFile(path).revealToUser();
            else if (id == 5)
                safe->promptStoreFileInSynth(safe->model_.entry(at));
            else if (id >= 10)
                safe->openInSlot(id - 10);
        });
    }

    void promptStoreFileInSynth(const Entry& e)
    {
        if (host_.synth == nullptr || !host_.synth->ready() || !e.readable())
            return;
        const int maxBanks = e.performance ? SynthMemoryPane::kPerfBanks : SynthMemoryPane::kPatchBanks;
        const int defBank = synthPane_ ? juce::jlimit(1, maxBanks, synthPane_->selectedBank() + 1) : 1;
        const int defProg = synthPane_ && synthPane_->selectedProgram() >= 0 ? synthPane_->selectedProgram() + 1 : 1;

        auto* w = new juce::AlertWindow("Store \"" + text(e.name()) + "\" in Synth",
                                        "Choose the destination bank (1-" + juce::String(maxBanks) + ") and program (1-128):",
                                        juce::MessageBoxIconType::NoIcon);
        w->addTextEditor("bank", juce::String(defBank), "Bank (1-" + juce::String(maxBanks) + "):");
        w->addTextEditor("prog", juce::String(defProg), "Program (1-128):");
        if (auto* ed = w->getTextEditor("bank"))
            ed->setInputRestrictions(2, "0123456789");
        if (auto* ed = w->getTextEditor("prog"))
            ed->setInputRestrictions(3, "0123456789");
        w->addButton("Store", 1, juce::KeyPress(juce::KeyPress::returnKey));
        w->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
        w->enterModalState(true, juce::ModalCallbackFunction::create(
            [safe = juce::Component::SafePointer<PatchLibraryPanel>(this), path = e.path, isPerf = e.performance, maxBanks, w](int r) {
                if (!safe || r != 1 || safe->host_.synth == nullptr || !safe->host_.synth->ready()
                    || safe->host_.synth->link() == nullptr)
                    return;
                const int bank = juce::jlimit(1, maxBanks, w->getTextEditorContents("bank").getIntValue()) - 1;
                const int prog = juce::jlimit(1, SynthMemoryPane::kPrograms, w->getTextEditorContents("prog").getIntValue()) - 1;
                const auto performStore = [safe, path, isPerf, bank, prog]() {
                    if (!safe || safe->host_.synth == nullptr || !safe->host_.synth->ready())
                        return;
                    juce::MemoryBlock mb;
                    const auto f = toFile(path);
                    if (!f.loadFileAsData(mb)) {
                        safe->message_ = "Could not read \"" + f.getFileName() + "\"";
                        safe->updateStatus();
                        return;
                    }
                    try {
                        const auto* bytes = static_cast<const std::uint8_t*>(mb.getData());
                        const auto loaded = g2::load({bytes, mb.getSize()}, {true});
                        const std::string name = g2::edit::modularName(f.getFileNameWithoutExtension().toStdString());
                        bool queued = false;
                        if (!isPerf && !loaded.isPerformance()) {
                            const int slot = safe->host_.synth->boundSlot() >= 0 ? safe->host_.synth->boundSlot() : 0;
                            queued = safe->host_.synth->storePatchToBank(std::get<g2::Patch>(loaded.content), name, slot,
                                                                         static_cast<std::uint8_t>(bank), static_cast<std::uint8_t>(prog));
                        } else if (isPerf && loaded.isPerformance()) {
                            queued = safe->host_.synth->storePerformanceToBank(std::get<g2::Performance>(loaded.content), name,
                                                                               static_cast<std::uint8_t>(bank), static_cast<std::uint8_t>(prog));
                        }
                        if (!queued) {
                            safe->message_ = "Could not store \"" + juce::String(name) + "\" (incompatible or synth not ready)";
                            safe->updateStatus();
                            return;
                        }
                        safe->message_ = "Storing \"" + juce::String(name) + "\" in Bank " + juce::String(bank + 1)
                                       + ", " + juce::String(prog + 1) + "...";
                        safe->updateStatus();
                        // Report success only once the synth confirms via FlashResult (X-11).
                        safe->host_.synth->onNextFlashResult = [safe, name, bank, prog](const g2::proto::FlashResult& res) {
                            if (!safe)
                                return;
                            if (flashResultAccepted(res)) {
                                safe->message_ = "Stored \"" + juce::String(name) + "\" in Bank " + juce::String(bank + 1)
                                               + ", " + juce::String(prog + 1);
                            } else {
                                const char* reason = g2::proto::flashResultText(res.result);
                                safe->message_ = "Store failed for \"" + juce::String(name) + "\": "
                                               + juce::String((reason && *reason) ? reason : "refused by synth");
                            }
                            safe->updateStatus();
                        };
                    } catch (const std::exception& ex) {
                        safe->message_ = "Store failed: " + juce::String(ex.what());
                        safe->updateStatus();
                    }
                };

                // Confirm before overwriting an occupied flash program (X-11).
                const auto occupant = flashOccupantName(safe->host_.synth->link()->state(), isPerf ? 1 : 0,
                                                        static_cast<g2::u8>(bank), static_cast<g2::u8>(prog));
                if (occupant.has_value()) {
                    juce::AlertWindow::showOkCancelBox(
                        juce::MessageBoxIconType::QuestionIcon,
                        "Replace \"" + juce::String(*occupant) + "\"?",
                        "Bank " + juce::String(bank + 1) + ", " + juce::String(prog + 1)
                            + " already holds \"" + juce::String(*occupant)
                            + "\". Store over it? The synth's copy cannot be recovered.",
                        "Replace", "Cancel", safe.getComponent(),
                        juce::ModalCallbackFunction::create([performStore](int confirm) {
                            if (confirm == 1)
                                performStore();
                        }));
                } else {
                    performStore();
                }
            }), true);
    }

    LibraryHost host_;
    LibraryStore store_;
    PatchLibraryModel model_;
    Scanner scanner_;
    juce::StringArray folders_;
    bool scanning_ = false, rowsStale_ = false, updating_ = false;
    juce::uint32 lastRefresh_ = 0, pictureDue_ = 0, auditionDue_ = 0;
    std::optional<Entry> shown_; // what the detail pane shows
    bool shownStarred_ = false;
    std::string auditioned_;     // the file that plays on the synth, or ""
    juce::String message_;       // the last thing to tell, in the status line

    juce::SharedResourcePointer<theme::LookAndFeel> lookAndFeel_;
    juce::TooltipWindow tooltips_{this, 600};
    PatchLibrary::Tab activeTab_ = PatchLibrary::Tab::Disk;
    SegmentedBar sourceSeg_{{"Disk", "Synth Patches", "Synth Perfs"}};
    std::unique_ptr<SynthMemoryPane> synthPane_;
    SearchField search_;
    juce::TextButton clearSearch_{"x"};
    SegmentedBar typeSeg_{{"All", "Patches", "Perfs"}};
    juce::TextButton modules_;
    std::unique_ptr<FacetSidebar> sidebar_;
    juce::Viewport sidebarViewport_;
    Table table_;
    Detail detail_;
    juce::Label status_;
    juce::TextButton rescan_{"Rescan"}, audition_{"Audition"}, open_{"Open"};
    SlotStrip slotStrip_;
    juce::ToggleButton onSelect_{"Auto-Audition"};
    std::unique_ptr<juce::FileChooser> chooser_;
    // An empty library says where patches come from (asked for after hand testing). G2fresh ships none: Clavia's
    // banks are Clavia's (Nord no longer hosts them; the Internet Archive keeps the copy), the users' are theirs.
    juce::HyperlinkButton factoryLink_{"Clavia's G2 factory bank v1.24 (a zip, from the Internet Archive's copy of nordkeyboards.com)",
                                       juce::URL("https://web.archive.org/web/2020id_/http://www.nordkeyboards.com/sites/default/files/files/"
                                                 "sound-libraries/product-libraries/nord-modular-g2/"
                                                 "Nord%20Modular%20G2%20Factory%20Bank%20v1.24%20revA.zip")};
    juce::HyperlinkButton communityLink_{"G2 patches by users (a GitHub mirror of the electro-music.com forum's archive)",
                                         juce::URL("https://github.com/DatanoiseTV/NordModularPatches")};
#if JUCE_MAC
    juce::TextButton showFolder_{"Show the Folder in the Finder"};
#else
    juce::TextButton showFolder_{"Show the Folder"};
#endif

    void updateEmptyLinks()
    {
        const bool empty = activeTab_ == PatchLibrary::Tab::Disk && model_.index.size() == 0 && !scanning_;
        for (juce::Component* c : std::initializer_list<juce::Component*>{&factoryLink_, &communityLink_, &showFolder_})
            c->setVisible(empty);
        showFolder_.setVisible(empty && !folders_.isEmpty());
    }
};

// ---- The window ------------------------------------------------------------------------------------------------------------

PatchLibrary::PatchLibrary(LibraryHost host, LibraryStore store)
    : DocumentWindow("Patch Browser", kBackground, DocumentWindow::closeButton),
      panel_(std::make_unique<PatchLibraryPanel>(std::move(host), std::move(store)))
{
    panel_->onClose = [this] { closeButtonPressed(); };
    setUsingNativeTitleBar(true);
    setContentNonOwned(panel_.get(), true);
    setResizable(true, false);
    setResizeLimits(980, 480, 4000, 3000);
    centreWithSize(getWidth(), getHeight());
}

PatchLibrary::~PatchLibrary()
{
    clearContentComponent();
}

void PatchLibrary::open(Tab tab)
{
    setVisible(true);
    toFront(true);
    panel_->opened(tab);
}

void PatchLibrary::closeButtonPressed()
{
    panel_->closed();
    setVisible(false);
}

std::unique_ptr<juce::Component> makePatchLibraryPanel(LibraryHost host, LibraryStore store)
{
    return std::make_unique<PatchLibraryPanel>(std::move(host), std::move(store));
}

bool libraryScanning(juce::Component& panel)
{
    auto* p = dynamic_cast<PatchLibraryPanel*>(&panel);
    return p != nullptr && p->scanning();
}

void librarySearch(juce::Component& panel, const juce::String& words)
{
    if (auto* p = dynamic_cast<PatchLibraryPanel*>(&panel))
        p->searchFor(words);
}

void librarySelect(juce::Component& panel, const juce::String& text)
{
    if (auto* p = dynamic_cast<PatchLibraryPanel*>(&panel))
        p->selectNamed(text);
}

} // namespace g2ui
