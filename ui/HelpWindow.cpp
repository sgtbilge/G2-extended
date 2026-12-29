#include "HelpWindow.h"

#include "ModuleHelp.h"

#include <algorithm>
#include <cctype>
#include <string>
#include <vector>

namespace g2ui {
namespace {

std::string toLowerCopy(const std::string& s)
{
    std::string out;
    out.reserve(s.size());
    for (char c : s)
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    return out;
}

} // namespace

// =============================================================================
// ModuleHelpWindow
// =============================================================================

class ModuleHelpWindow::Content final : public juce::Component,
                                        private juce::ListBoxModel,
                                        private juce::TextEditor::Listener {
public:
    Content() : all_(helpableModules())
    {
        search_.setTextToShowWhenEmpty("Filter modules...", juce::Colour(0xff8a8f98));
        search_.setColour(juce::TextEditor::backgroundColourId, juce::Colour(0xff1e2024));
        search_.setColour(juce::TextEditor::textColourId, juce::Colour(0xffe6e9ef));
        search_.setColour(juce::TextEditor::outlineColourId, juce::Colour(0xff42464f));
        search_.addListener(this);
        addAndMakeVisible(search_);

        list_.setModel(this);
        list_.setRowHeight(22);
        list_.setColour(juce::ListBox::backgroundColourId, juce::Colour(0xff1e2024));
        list_.setColour(juce::ListBox::outlineColourId, juce::Colour(0xff383c44));
        list_.setOutlineThickness(1);
        addAndMakeVisible(list_);

        detail_.setMultiLine(true, true);
        detail_.setReadOnly(true);
        detail_.setScrollbarsShown(true);
        detail_.setCaretVisible(false);
        detail_.setColour(juce::TextEditor::backgroundColourId, juce::Colour(0xff1a1c20));
        detail_.setColour(juce::TextEditor::textColourId, juce::Colour(0xffe8ebf0));
        detail_.setColour(juce::TextEditor::outlineColourId, juce::Colour(0xff383c44));
        detail_.setFont(juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), 12.5f, juce::Font::plain));
        addAndMakeVisible(detail_);

        refilter();
        if (!filtered_.empty())
            selectRowAndDisplay(0);
    }

    void showModule(std::uint8_t typeId)
    {
        if (search_.getText().isNotEmpty()) {
            search_.setText({}, false);
            refilter();
        }
        for (int i = 0; i < static_cast<int>(filtered_.size()); ++i) {
            if (filtered_[static_cast<std::size_t>(i)]->typeId == typeId) {
                selectRowAndDisplay(i);
                return;
            }
        }
        if (const auto* def = g2::db::find(typeId))
            displayDef(*def);
    }

    void paint(juce::Graphics& g) override
    {
        g.fillAll(juce::Colour(0xff25282e));

        // Header banner over the right-hand detail pane
        const auto hdr = headerBounds_;
        if (hdr.isEmpty() || currentDef_ == nullptr)
            return;
        g.setColour(juce::Colour(0xff2d3139));
        g.fillRoundedRectangle(hdr.toFloat(), 4.0f);
        g.setColour(juce::Colour(0xff424752));
        g.drawRoundedRectangle(hdr.toFloat().reduced(0.5f), 4.0f, 1.0f);

        const auto doc = formatModuleHelp(*currentDef_);
        auto r = hdr.reduced(10, 6);

        // Firmware badge pill on the right
        const bool custom = doc.requiresCustomFirmware;
        const bool polyEnhanced = !custom && doc.typeId == 30;
        const juce::String badge = custom ? "G2X+ v2.00" : (polyEnhanced ? "Stock / v2.00*" : "Stock OS");
        const juce::Colour badgeBg = custom ? juce::Colour(0xff9c382c)
                                            : (polyEnhanced ? juce::Colour(0xff2f6587) : juce::Colour(0xff3c424d));
        const int badgeW = 104;
        const auto badgeBox = r.removeFromRight(badgeW).withSizeKeepingCentre(badgeW, 20);
        g.setColour(badgeBg);
        g.fillRoundedRectangle(badgeBox.toFloat(), 3.0f);
        g.setColour(juce::Colours::white);
        g.setFont(juce::FontOptions(11.0f, juce::Font::bold));
        g.drawText(badge, badgeBox, juce::Justification::centred);

        r.removeFromRight(8);
        g.setColour(juce::Colour(0xfff2f4f8));
        g.setFont(juce::FontOptions(16.0f, juce::Font::bold));
        const juce::String heading = juce::String(doc.longName)
                                     + (doc.longName != doc.shortName ? "  (" + juce::String(doc.shortName) + ")" : juce::String());
        g.drawText(heading, r.removeFromTop(22), juce::Justification::centredLeft, true);

        g.setColour(juce::Colour(0xffa7b0be));
        g.setFont(juce::FontOptions(11.5f, juce::Font::plain));
        g.drawText(juce::String(doc.category) + "  |  ID " + juce::String(static_cast<int>(doc.typeId))
                       + "  |  " + juce::String(doc.areasText),
                   r, juce::Justification::centredLeft, true);
    }

    void resized() override
    {
        auto b = getLocalBounds().reduced(10);
        auto left = b.removeFromLeft(185);
        search_.setBounds(left.removeFromTop(26));
        left.removeFromTop(6);
        list_.setBounds(left);

        b.removeFromLeft(10);
        headerBounds_ = b.removeFromTop(52);
        b.removeFromTop(8);
        detail_.setBounds(b);
    }

private:
    int getNumRows() override { return static_cast<int>(filtered_.size()); }

    void paintListBoxItem(int row, juce::Graphics& g, int w, int h, bool selected) override
    {
        if (row < 0 || row >= static_cast<int>(filtered_.size()))
            return;
        const auto* def = filtered_[static_cast<std::size_t>(row)];
        if (selected)
            g.fillAll(juce::Colour(0xff38577a));
        else if ((row & 1) != 0)
            g.fillAll(juce::Colour(0xff22252a));

        auto r = juce::Rectangle<int>(0, 0, w, h).reduced(6, 0);
        if (def->minFirmware >= g2::firmware::kG2xV200) {
            auto tag = r.removeFromRight(42).withSizeKeepingCentre(40, 14);
            g.setColour(juce::Colour(0xff9c382c));
            g.fillRoundedRectangle(tag.toFloat(), 2.5f);
            g.setColour(juce::Colours::white);
            g.setFont(juce::FontOptions(9.5f, juce::Font::bold));
            g.drawText("v2.00", tag, juce::Justification::centred);
            r.removeFromRight(4);
        }
        g.setColour(selected ? juce::Colours::white : juce::Colour(0xffdde2ea));
        g.setFont(juce::FontOptions(12.5f, juce::Font::plain));
        g.drawText(def->shortName ? def->shortName : "", r, juce::Justification::centredLeft, true);
    }

    void selectedRowsChanged(int lastRowSelected) override
    {
        if (lastRowSelected >= 0 && lastRowSelected < static_cast<int>(filtered_.size()))
            displayDef(*filtered_[static_cast<std::size_t>(lastRowSelected)]);
    }

    void textEditorTextChanged(juce::TextEditor&) override
    {
        const std::uint8_t prevId = currentDef_ ? currentDef_->typeId : 0;
        refilter();
        int keep = -1;
        for (int i = 0; i < static_cast<int>(filtered_.size()); ++i) {
            if (filtered_[static_cast<std::size_t>(i)]->typeId == prevId) {
                keep = i;
                break;
            }
        }
        if (keep >= 0)
            selectRowAndDisplay(keep);
        else if (!filtered_.empty())
            selectRowAndDisplay(0);
    }

    void refilter()
    {
        const auto query = toLowerCopy(search_.getText().trim().toStdString());
        filtered_.clear();
        const auto cats = g2::db::categories();
        for (const auto* def : all_) {
            if (query.empty()) {
                filtered_.push_back(def);
                continue;
            }
            std::string hay;
            if (def->shortName)
                hay += def->shortName;
            hay += ' ';
            if (def->longName)
                hay += def->longName;
            hay += ' ';
            if (def->category >= 0 && static_cast<std::size_t>(def->category) < cats.size())
                hay += cats[static_cast<std::size_t>(def->category)].name;
            hay += ' ';
            if (def->description)
                hay += def->description;
            if (def->minFirmware >= g2::firmware::kG2xV200)
                hay += " g2x v2.00 custom";
            if (toLowerCopy(hay).find(query) != std::string::npos)
                filtered_.push_back(def);
        }
        list_.updateContent();
        list_.repaint();
    }

    void selectRowAndDisplay(int row)
    {
        list_.selectRow(row);
        list_.scrollToEnsureRowIsOnscreen(row);
        if (row >= 0 && row < static_cast<int>(filtered_.size()))
            displayDef(*filtered_[static_cast<std::size_t>(row)]);
    }

    void displayDef(const g2::db::ModuleDef& def)
    {
        currentDef_ = &def;
        detail_.setText(juce::String::fromUTF8(formatModuleHelp(def).toPlainText().c_str()), false);
        detail_.setCaretPosition(0);
        repaint();
    }

    std::vector<const g2::db::ModuleDef*> all_;
    std::vector<const g2::db::ModuleDef*> filtered_;
    const g2::db::ModuleDef* currentDef_ = nullptr;
    juce::TextEditor search_;
    juce::ListBox list_;
    juce::TextEditor detail_;
    juce::Rectangle<int> headerBounds_;
};

ModuleHelpWindow::ModuleHelpWindow()
    : DocumentWindow("Module Reference", juce::Colour(0xff25282e),
                     DocumentWindow::closeButton | DocumentWindow::minimiseButton)
{
    setUsingNativeTitleBar(true);
    setResizable(true, false);
    setResizeLimits(520, 380, 1100, 900);
    auto c = std::make_unique<Content>();
    content_ = c.get();
    setContentOwned(c.release(), false);
    centreWithSize(680, 540);
}

ModuleHelpWindow::~ModuleHelpWindow() = default;

void ModuleHelpWindow::showModule(std::uint8_t typeId)
{
    if (content_ != nullptr)
        content_->showModule(typeId);
}

// =============================================================================
// QuickReferenceWindow
// =============================================================================

class QuickReferenceWindow::Content final : public juce::Component {
public:
    Content()
    {
#if JUCE_MAC
        sections_ = quickReferenceSections(true);
#else
        sections_ = quickReferenceSections(false);
#endif
        for (int i = 0; i < static_cast<int>(sections_.size()); ++i) {
            auto* b = tabs_.add(new juce::TextButton(sections_[static_cast<std::size_t>(i)].title));
            b->setClickingTogglesState(true);
            b->setRadioGroupId(42);
            b->onClick = [this, i] { showTab(i); };
            addAndMakeVisible(b);
        }

        body_.setMultiLine(true, true);
        body_.setReadOnly(true);
        body_.setScrollbarsShown(true);
        body_.setCaretVisible(false);
        body_.setColour(juce::TextEditor::backgroundColourId, juce::Colour(0xff1a1c20));
        body_.setColour(juce::TextEditor::textColourId, juce::Colour(0xffe8ebf0));
        body_.setColour(juce::TextEditor::outlineColourId, juce::Colour(0xff383c44));
        body_.setFont(juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), 12.5f, juce::Font::plain));
        addAndMakeVisible(body_);

        if (!sections_.empty())
            showTab(0);
    }

    void paint(juce::Graphics& g) override
    {
        g.fillAll(juce::Colour(0xff25282e));
    }

    void resized() override
    {
        auto b = getLocalBounds().reduced(10);
        auto bar = b.removeFromTop(28);
        const int n = tabs_.size();
        const int w = n > 0 ? (bar.getWidth() - (n - 1) * 6) / n : 0;
        for (int i = 0; i < n; ++i) {
            tabs_[i]->setBounds(bar.removeFromLeft(w));
            bar.removeFromLeft(6);
        }
        b.removeFromTop(8);
        body_.setBounds(b);
    }

private:
    void showTab(int index)
    {
        if (index < 0 || index >= static_cast<int>(sections_.size()))
            return;
        tabs_[index]->setToggleState(true, juce::dontSendNotification);
        body_.setText(juce::String::fromUTF8(sections_[static_cast<std::size_t>(index)].body.c_str()), false);
        body_.setCaretPosition(0);
    }

    std::vector<QuickRefSection> sections_;
    juce::OwnedArray<juce::TextButton> tabs_;
    juce::TextEditor body_;
};

QuickReferenceWindow::QuickReferenceWindow()
    : DocumentWindow("G2-extended Quick Reference & Shortcuts", juce::Colour(0xff25282e),
                     DocumentWindow::closeButton | DocumentWindow::minimiseButton)
{
    setUsingNativeTitleBar(true);
    setResizable(true, false);
    setResizeLimits(540, 380, 1100, 900);
    auto c = std::make_unique<Content>();
    content_ = c.get();
    setContentOwned(c.release(), false);
    centreWithSize(720, 560);
}

QuickReferenceWindow::~QuickReferenceWindow() = default;

} // namespace g2ui
