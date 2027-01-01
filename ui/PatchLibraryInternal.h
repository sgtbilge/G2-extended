// Internal shared components for PatchLibrary (X-44):
//   - Palette & helpers (WCAG AA contrast >= 5.3:1 on muted labels, X-39)
//   - SegmentedBar toggle control
//   - LibraryScanner (PatchLibraryScanner.cpp)
//   - FacetSidebar (FacetSidebar.cpp)
//   - SynthMemoryPane (SynthMemoryPane.cpp)
#pragma once

#include "BankTransfer.h"
#include "PatchLibraryModel.h"
#include "SynthSync.h"
#include "Theme.h"

#include "g2/library.hpp"

#include <juce_gui_basics/juce_gui_basics.h>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace g2ui::library_ui {

using Entry = g2::library::Entry;
using Column = PatchLibraryModel::Column;

inline const juce::Colour kBackground{0xff2a2c31};
inline const juce::Colour kListBackground{0xff1f2125};
inline const juce::Colour kSelection{0xff3478d4};
inline const juce::Colour kDimText{0xffb8bec8};   // ~7.6:1 on kBackground
inline const juce::Colour kFaintText{0xff9aa1ad}; // ~5.4:1 on kBackground, >= 6.0:1 on list/sidebar (X-39)
inline const juce::Colour kStar{0xffffc94a};
inline const juce::Colour kPlaying{0xff6fd06f};
inline const juce::Colour kAmber{0xffffb347};
inline const juce::Colour kCyan{0xff67c7e8};
inline const juce::Colour kRose{0xffe87a90};
inline const juce::Colour kSidebarBg{0xff1b1d22};
inline const juce::Colour kProblem{0xffff8a7a};

inline juce::String text(const std::string& utf8)
{
    return juce::String::fromUTF8(utf8.data(), static_cast<int>(utf8.size()));
}

inline std::filesystem::path toPath(const juce::File& f)
{
    const auto s = f.getFullPathName().toStdString();
    return std::filesystem::path(std::u8string(s.begin(), s.end()));
}

inline juce::File toFile(const std::string& path)
{
    return juce::File(text(path));
}

inline juce::String slotLetter(int slot)
{
    return juce::String::charToString(static_cast<juce::juce_wchar>('A' + slot));
}

// Compact segmented pill toggle (replaces dropdowns for small fixed option sets).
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

// Background directory scanner & index cache (PatchLibraryScanner.cpp).
class LibraryScanner : private juce::Thread, private g2::library::ScanSink {
public:
    struct Update {
        std::vector<Entry> found;
        std::vector<std::string> removed;
        bool finished = false;
        g2::library::ScanStats stats;
        double milliseconds = 0.0;
    };

    explicit LibraryScanner(juce::File cacheFile);
    ~LibraryScanner() override;

    void start(std::vector<std::filesystem::path> folders);
    bool running() const { return isThreadRunning(); }
    Update take();

private:
    void run() override;
    void found(std::vector<Entry> entries) override;
    void removed(std::vector<std::string> paths) override;
    bool cancelled() override { return threadShouldExit(); }

    juce::File cacheFile_;
    std::vector<std::filesystem::path> folders_;
    g2::library::Cache cache_;
    bool cacheLoaded_ = false;
    juce::CriticalSection lock_;
    Update pending_;
};

// Scrollable left facet sidebar (FacetSidebar.cpp).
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

    explicit FacetSidebar(Callbacks cb);

    void rebuild(const PatchLibraryModel& model, const juce::StringArray& rootFolders, int width);
    void paint(juce::Graphics& g) override;
    void mouseMove(const juce::MouseEvent& e) override;
    void mouseExit(const juce::MouseEvent&) override;
    void mouseDown(const juce::MouseEvent& e) override;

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

    void updateHover(juce::Point<int> pos);

    Callbacks cb_;
    std::vector<Row> rows_;
    std::vector<Pill> pills_;
    int hoveredRow_ = -1;
    int hoveredPill_ = -1;
    bool hoveredAdd_ = false;
};

// Integrated Synth Memory pane: flash banks, Load/Store/Delete, Bank Import/Export (SynthMemoryPane.cpp).
class SynthMemoryPane : public juce::Component,
                        private juce::ChangeListener,
                        private juce::Timer {
public:
    static constexpr int kPrograms = 128;
    static constexpr int kPatchBanks = 32;
    static constexpr int kPerfBanks = 8;

    SynthMemoryPane(SynthSync& synth, std::function<void(std::function<void()>)> confirmDiscard);
    ~SynthMemoryPane() override;

    void setType(int type);
    void setFilter(const juce::String& filter);
    int selectedBank() const { return bank_; }
    int selectedProgram() const;

    void resized() override;
    void refresh();

private:
    struct ListRows : public juce::ListBoxModel {
        std::function<int()> count;
        std::function<juce::String(int)> text;
        std::function<bool(int)> dim;
        std::function<void(int)> selected, doubleClicked, rightClicked;

        int getNumRows() override { return count ? count() : 0; }
        void paintListBoxItem(int row, juce::Graphics& g, int width, int height, bool isSelected) override;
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

    void changeListenerCallback(juce::ChangeBroadcaster*) override { refresh(); }
    int bankCount() const;
    int targetSlot() const { return type_ == 0 ? slotSeg_.selected() : 4; }
    bool transferring() const { return transferKind_ != TransferKind::None; }
    void rebuildVisiblePrograms();
    void updateButtons();
    void loadSelected(int overrideSlot = -1);
    void storeSelected(int overrideSlot = -1);
    void deleteSelected();
    void confirmDeleteBank();
    void showProgramMenu(int row);
    void startBankImport();
    void beginImportFromFolder(const juce::File& dir);
    void startBankExport();
    void beginExportToFolder(const juce::File& dir);
    void cancelTransfer(const juce::String& reason);
    void stepTransfer();
    void timerCallback() override;

    SynthSync& synth_;
    std::function<void(std::function<void()>)> confirmDiscard_;
    int type_ = 0;
    int bank_ = 0;
    int sortMode_ = 0;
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
    std::optional<std::pair<int, std::pair<g2::Patch, std::string>>> savedScratchSlot_;
    bool steppingTransfer_ = false;
};

} // namespace g2ui::library_ui
