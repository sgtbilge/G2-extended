#include "ParameterPagesWindow.h"

#include "AssignMenus.h"
#include "Dialogs.h"
#include "Skin.h"
#include "Theme.h"

#include "g2/edit.hpp"

#include <algorithm>
#include <cmath>

namespace g2ui {
namespace {

namespace edit = g2::edit;

const juce::Colour kBg(0xff1e2025), kSurface(0xff262930), kCard(0xff2d313a), kBorder(0xff3e434f);
const juce::Colour kInk(0xffe8ebf0), kDim(0xff9aa1ad), kAccent(0xff3478d4), kAmber(0xffffb347);
const juce::Colour kCyan(0xff67c7e8), kLcdBg(0xff1c2b22), kLcdInk(0xffc9f7d5), kLcdDim(0xff7cb08b);

struct KnobInfo {
    bool assigned = false;
    bool isLed = false;
    int slot = 0; // patch slot (0..3 in global mode, else current slot)
    g2::edit::Target target{};
    juce::String moduleLabel;
    juce::String paramLabel;
    juce::String valueText;
    int value = 0;
    int max = 127;
    std::optional<std::uint8_t> midiCc;
};

juce::String pageTitle(int page)
{
    return juce::String::charToString(static_cast<juce::juce_wchar>('A' + page / 3))
         + juce::String((page % 3) + 1);
}

KnobInfo describeKnob(const PatchDocument& doc, bool globalMode, int knobIndex)
{
    KnobInfo info;
    const g2::Patch* patch = &doc.patch();
    std::optional<g2::KnobAssign> assign;
    int slot = doc.slot();
    if (globalMode) {
        const auto* perf = doc.performance();
        if (!perf || knobIndex < 0 || static_cast<std::size_t>(knobIndex) >= perf->globalKnobs.size())
            return info;
        assign = perf->globalKnobs[static_cast<std::size_t>(knobIndex)];
        if (!assign || assign->slot >= 4)
            return info;
        slot = assign->slot;
        patch = &perf->slots[assign->slot];
    } else {
        if (knobIndex < 0 || static_cast<std::size_t>(knobIndex) >= patch->knobs.size())
            return info;
        assign = patch->knobs[static_cast<std::size_t>(knobIndex)];
    }
    if (!assign)
        return info;
    info.assigned = true;
    info.slot = slot;
    info.isLed = (assign->assignType == edit::kKnobToLed);
    info.target = {static_cast<g2::Location>(assign->location), assign->module, assign->param};
    const auto variation = static_cast<std::uint8_t>(
        globalMode ? std::min<int>(g2::kUserVariations - 1, patch->header.activeVariation) : doc.focusedVariation());
    if (info.isLed) {
        if (info.target.location == g2::Location::Va || info.target.location == g2::Location::Fx) {
            if (const auto* m = patch->area(info.target.location).find(info.target.module))
                info.moduleLabel = PatchDocument::fromG2Bytes(m->name);
        }
        info.paramLabel = "LED " + juce::String(info.target.param + 1);
        info.valueText = "LED";
        return info;
    }

    const juce::String full(edit::targetName(*patch, info.target));
    const int sp = full.indexOfChar(' ');
    if (sp > 0) {
        info.moduleLabel = full.substring(0, sp);
        info.paramLabel = full.substring(sp + 1);
    } else {
        info.moduleLabel = full;
        info.paramLabel = {};
    }
    if (globalMode)
        info.moduleLabel = juce::String::charToString(static_cast<juce::juce_wchar>('A' + slot)) + ":" + info.moduleLabel;
    info.value = edit::targetValue(*patch, info.target, variation).value_or(0);
    info.max = std::max(1, edit::targetMax(*patch, info.target));
    info.valueText = juce::String(edit::targetText(*patch, info.target, variation));
    info.midiCc = edit::midiCcOf(*patch, info.target.location, info.target.module, info.target.param);
    return info;
}

bool pageHasAssignments(const PatchDocument& doc, bool globalMode, int page)
{
    const int base = page * edit::kKnobsPerPage;
    if (globalMode) {
        const auto* perf = doc.performance();
        if (!perf)
            return false;
        for (int k = 0; k < edit::kKnobsPerPage; ++k)
            if (static_cast<std::size_t>(base + k) < perf->globalKnobs.size()
                && perf->globalKnobs[static_cast<std::size_t>(base + k)].has_value())
                return true;
        return false;
    }
    return edit::isKnobPageUsed(doc.patch(), page);
}

int countAssignedKnobs(const PatchDocument& doc, bool globalMode)
{
    int n = 0;
    if (globalMode) {
        if (const auto* perf = doc.performance())
            for (const auto& k : perf->globalKnobs)
                if (k.has_value())
                    ++n;
        return n;
    }
    for (const auto& k : doc.patch().knobs)
        if (k.has_value())
            ++n;
    return n;
}

class ModeSegment : public juce::Component {
public:
    std::function<void(int)> onChange;

    ModeSegment(juce::String a, juce::String b) : labels_{std::move(a), std::move(b)} {}

    void setSelected(int idx)
    {
        if (selected_ != idx) {
            selected_ = idx;
            repaint();
        }
    }
    int selected() const { return selected_; }

    void paint(juce::Graphics& g) override
    {
        const auto r = getLocalBounds().toFloat();
        g.setColour(kSurface);
        g.fillRoundedRectangle(r, 5.0f);
        g.setColour(kBorder);
        g.drawRoundedRectangle(r.reduced(0.5f), 5.0f, 1.0f);
        const float w = r.getWidth() * 0.5f;
        for (int i = 0; i < 2; ++i) {
            const auto cell = juce::Rectangle<float>(r.getX() + static_cast<float>(i) * w, r.getY(), w, r.getHeight()).reduced(2.0f);
            if (i == selected_) {
                g.setColour(kAccent);
                g.fillRoundedRectangle(cell, 3.5f);
            }
            g.setColour(i == selected_ ? juce::Colours::white : kDim);
            g.setFont(theme::font(i == selected_));
            g.drawText(labels_[i], cell.toNearestInt(), juce::Justification::centred);
        }
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        const int idx = e.x < getWidth() / 2 ? 0 : 1;
        if (idx != selected_) {
            selected_ = idx;
            repaint();
            if (onChange)
                onChange(idx);
        }
    }

private:
    juce::String labels_[2];
    int selected_ = 0;
};

} // namespace

class ParameterPagesPanel : public juce::Component,
                            public juce::DragAndDropContainer,
                            private juce::ChangeListener {
public:
    ParameterPagesPanel(PatchDocument& doc, SynthSync* synth) : doc_(doc), synth_(synth)
    {
        mode_.onChange = [this](int idx) {
            overviewMode_ = (idx == 1);
            rebuildLayout();
        };
        addAndMakeVisible(mode_);

        globalToggle_.setClickingTogglesState(true);
        globalToggle_.setTooltip("Switch between this patch's 120 knobs and the Performance's 120 Global Knobs (across Slots A-D)");
        globalToggle_.onClick = [this] {
            globalMode_ = globalToggle_.getToggleState() && doc_.isPerformance();
            globalToggle_.setToggleState(globalMode_, juce::dontSendNotification);
            refresh();
        };
        addAndMakeVisible(globalToggle_);

        viewMidi_.setClickingTogglesState(true);
        viewMidi_.setTooltip("Display assigned MIDI CC numbers on mapped knobs (manual p127)");
        viewMidi_.onClick = [this] {
            showMidi_ = viewMidi_.getToggleState();
            repaint();
            pagesView_->repaint();
            overviewView_->repaint();
        };
        addAndMakeVisible(viewMidi_);

        assignFocused_.setTooltip("Assign the currently focused parameter on the patch to the selected knob");
        assignFocused_.onClick = [this] { assignFocusedTo(selectedKnob_); };
        addAndMakeVisible(assignFocused_);

        assignMidi_.setTooltip("Auto-assign MIDI CCs to all knob-mapped parameters in this patch (manual p127)");
        assignMidi_.onClick = [this] {
            doc_.perform("Assign MIDI to Parameter Pages", [](g2::Patch& p) { edit::autoAssignMidiCcsFromKnobs(p); });
        };
        addAndMakeVisible(assignMidi_);

        clearMidi_.setTooltip("Clear all assigned MIDI CCs in this patch (undoable)");
        clearMidi_.onClick = [this] {
            doc_.perform("Deassign All MIDI", [](g2::Patch& p) { edit::deassignAllMidiCcs(p); });
        };
        addAndMakeVisible(clearMidi_);

        pagesView_ = std::make_unique<PagesView>(*this);
        overviewView_ = std::make_unique<OverviewView>(*this);
        addAndMakeVisible(*pagesView_);
        addChildComponent(*overviewView_);

        status_.setFont(theme::font());
        status_.setColour(juce::Label::textColourId, kDim);
        count_.setFont(theme::font(true));
        count_.setColour(juce::Label::textColourId, kInk);
        count_.setJustificationType(juce::Justification::centredRight);
        addAndMakeVisible(status_);
        addAndMakeVisible(count_);

        doc_.addChangeListener(this);
        setSize(880, 520);
        refresh();
    }

    ~ParameterPagesPanel() override { doc_.removeChangeListener(this); }

    std::function<void()> onJumpToFocus;

    void setSynth(SynthSync* synth) { synth_ = synth; }

    void setOverviewMode(bool overview)
    {
        overviewMode_ = overview;
        mode_.setSelected(overview ? 1 : 0);
        rebuildLayout();
    }

    void refresh()
    {
        if (!doc_.isPerformance() && globalMode_) {
            globalMode_ = false;
            globalToggle_.setToggleState(false, juce::dontSendNotification);
        }
        globalToggle_.setEnabled(doc_.isPerformance());
        assignMidi_.setEnabled(!globalMode_);
        clearMidi_.setEnabled(!globalMode_);

        const auto focus = doc_.focus();
        const auto focusName = edit::targetName(doc_.patch(), {focus.location, focus.module, focus.param});
        const bool canAssignFocus = !focusName.empty();
        assignFocused_.setEnabled(canAssignFocus);
        const auto knobLabel = juce::String(edit::knobName(selectedKnob_));
        assignFocused_.setButtonText("Assign -> " + knobLabel);
        status_.setText(canAssignFocus
                            ? "Focused parameter: " + juce::String(focusName)
                                  + "   |   Click a cell & press Assign, or drag cells to reorganize"
                            : "Click any parameter on the patch to focus it, then assign it to a knob",
                        juce::dontSendNotification);
        const int assigned = countAssignedKnobs(doc_, globalMode_);
        count_.setText(juce::String(assigned) + " / 120 " + (globalMode_ ? "global" : "patch") + " knobs",
                       juce::dontSendNotification);
        pagesView_->refresh();
        overviewView_->refresh();
        repaint();
    }

    void paint(juce::Graphics& g) override
    {
        g.fillAll(kBg);
        g.setColour(kBorder);
        g.drawHorizontalLine(44, 0.0f, static_cast<float>(getWidth()));
        g.drawHorizontalLine(getHeight() - 28, 0.0f, static_cast<float>(getWidth()));
    }

    void resized() override
    {
        auto r = getLocalBounds();
        auto top = r.removeFromTop(44).reduced(10, 8);
        mode_.setBounds(top.removeFromLeft(166));
        top.removeFromLeft(10);
        globalToggle_.setBounds(top.removeFromLeft(104));
        top.removeFromLeft(10);
        viewMidi_.setBounds(top.removeFromLeft(84));
        top.removeFromLeft(8);
        assignMidi_.setBounds(top.removeFromLeft(94));
        top.removeFromLeft(4);
        clearMidi_.setBounds(top.removeFromLeft(84));
        assignFocused_.setBounds(top.removeFromRight(std::min(156, top.getWidth())));

        auto bottom = r.removeFromBottom(28).reduced(10, 4);
        count_.setBounds(bottom.removeFromRight(170));
        status_.setBounds(bottom);

        pagesView_->setBounds(r);
        overviewView_->setBounds(r);
    }

    void selectPage(int page)
    {
        page = juce::jlimit(0, 14, page);
        currentPage_ = page;
        selectedKnob_ = page * edit::kKnobsPerPage + (selectedKnob_ % edit::kKnobsPerPage);
        if (synth_ && synth_->ready()) {
            const int slot = globalMode_ ? -1 : (synth_->boundSlot() >= 0 ? synth_->boundSlot() : doc_.slot());
            synth_->hardwareSetPageFocus(slot, static_cast<std::uint8_t>(page));
        }
        refresh();
    }

    void selectKnob(int knobIndex)
    {
        selectedKnob_ = juce::jlimit(0, g2::kKnobCount - 1, knobIndex);
        currentPage_ = selectedKnob_ / edit::kKnobsPerPage;
        refresh();
    }

    void assignFocusedTo(int knobIndex)
    {
        const auto focus = doc_.focus();
        const auto name = edit::targetName(doc_.patch(), {focus.location, focus.module, focus.param});
        if (name.empty())
            return;
        if (globalMode_) {
            const int slot = doc_.slot();
            doc_.editGlobalKnobs([=](g2::Performance& perf) {
                edit::assignGlobalKnob(perf, knobIndex, slot, focus.location, focus.module, focus.param);
            });
        } else {
            doc_.perform("Assign knob " + juce::String(edit::knobName(knobIndex)), [=](g2::Patch& p) {
                edit::assignKnob(p, knobIndex, focus.location, focus.module, focus.param);
            });
        }
        selectKnob(knobIndex);
    }

    void clearKnobAt(int knobIndex)
    {
        if (globalMode_) {
            doc_.editGlobalKnobs([=](g2::Performance& perf) { edit::clearGlobalKnob(perf, knobIndex); });
        } else {
            doc_.perform("Clear knob " + juce::String(edit::knobName(knobIndex)),
                         [=](g2::Patch& p) { edit::clearKnob(p, knobIndex); });
        }
        refresh();
    }

    void moveKnobTo(int fromKnob, int toKnob)
    {
        if (fromKnob == toKnob)
            return;
        if (globalMode_) {
            doc_.editGlobalKnobs([=](g2::Performance& perf) { edit::moveGlobalKnob(perf, fromKnob, toKnob); });
        } else {
            doc_.perform("Move knob assignment", [=](g2::Patch& p) { edit::moveKnob(p, fromKnob, toKnob); });
        }
        selectKnob(toKnob);
    }

    void setKnobValue(int knobIndex, int newValue, bool coalesce)
    {
        const auto info = describeKnob(doc_, globalMode_, knobIndex);
        if (!info.assigned || info.isLed)
            return;
        const auto val = static_cast<std::uint8_t>(juce::jlimit(0, info.max, newValue));
        if (globalMode_ && info.slot != doc_.slot()) {
            const auto* perf = doc_.performance();
            if (!perf)
                return;
            const auto v = static_cast<std::uint8_t>(
                std::min<int>(g2::kUserVariations - 1, perf->slots[static_cast<std::size_t>(info.slot)].header.activeVariation));
            doc_.performLiveOnSlot(info.slot, [=](g2::Patch& p) { edit::setTargetValue(p, info.target, v, val); });
            if (synth_ && synth_->ready())
                synth_->hardwareSetParam(info.slot, info.target.location, info.target.module, info.target.param, val, v);
            return;
        }
        const auto v = static_cast<std::uint8_t>(doc_.focusedVariation());
        auto apply = [=](g2::Patch& p) { edit::setTargetValue(p, info.target, v, val); };
        if (coalesce)
            doc_.performCoalesced("knobpage:" + juce::String(knobIndex), apply);
        else
            doc_.perform("Change knob " + juce::String(edit::knobName(knobIndex)), apply);
    }

    void focusTarget(int knobIndex)
    {
        const auto info = describeKnob(doc_, globalMode_, knobIndex);
        if (!info.assigned || info.isLed)
            return;
        if (globalMode_ && doc_.isPerformance() && info.slot != doc_.slot())
            doc_.setSlot(info.slot);
        doc_.setFocus({info.target.location, info.target.module, info.target.param});
        if (onJumpToFocus)
            onJumpToFocus();
    }

    void showKnobContextMenu(int knobIndex, juce::Component* targetComp)
    {
        selectKnob(knobIndex);
        const auto info = describeKnob(doc_, globalMode_, knobIndex);
        const auto focus = doc_.focus();
        const auto focusName = edit::targetName(doc_.patch(), {focus.location, focus.module, focus.param});

        enum { kAssignFocused = 1, kClearKnob = 2, kFocusOnPatch = 3, kOpenInPages = 4 };
        juce::PopupMenu menu;
        menu.addSectionHeader((globalMode_ ? "Global Knob " : "Knob ") + juce::String(edit::knobName(knobIndex)));
        menu.addItem(kAssignFocused,
                     focusName.empty() ? juce::String("Assign Focused Parameter")
                                       : "Assign Focused: " + juce::String(focusName),
                     !focusName.empty());
        if (info.assigned) {
            menu.addItem(kClearKnob, "Clear Knob");
            if (!info.isLed)
                menu.addItem(kFocusOnPatch, "Jump to Parameter on Patch");
        }
        if (overviewMode_)
            menu.addItem(kOpenInPages, "Open Page " + pageTitle(knobIndex / 8) + " in Pages View");

        if (!globalMode_ && info.assigned && !info.isLed) {
            const auto lastCc = synth_ ? synth_->lastMidiCc() : std::nullopt;
            const auto ccs = assignmenus::ccMenu(doc_.patch(), info.target.location, info.target.module, info.target.param, lastCc);
            if (ccs.getNumItems() > 0) {
                menu.addSeparator();
                menu.addSubMenu("MIDI Controller"
                                    + (info.midiCc ? " (CC " + juce::String(*info.midiCc) + ")" : juce::String()),
                                ccs);
            }
        }

        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(targetComp),
                           [safe = juce::Component::SafePointer<ParameterPagesPanel>(this), knobIndex, info](int r) {
                               if (!safe || r <= 0)
                                   return;
                               if (r == kAssignFocused)
                                   safe->assignFocusedTo(knobIndex);
                               else if (r == kClearKnob)
                                   safe->clearKnobAt(knobIndex);
                               else if (r == kFocusOnPatch)
                                   safe->focusTarget(knobIndex);
                               else if (r == kOpenInPages) {
                                   safe->selectPage(knobIndex / 8);
                                   safe->setOverviewMode(false);
                               } else if (assignmenus::isAssignItem(r) && !safe->globalMode_ && info.assigned && !info.isLed) {
                                   assignmenus::apply(safe->doc_, r, info.target.location, info.target.module,
                                                      info.target.param, safe.getComponent());
                               }
                           });
    }

    PatchDocument& doc_;
    SynthSync* synth_ = nullptr;
    bool overviewMode_ = false;
    bool globalMode_ = false;
    bool showMidi_ = false;
    int currentPage_ = 0;  // 0..14 (A1..E3)
    int selectedKnob_ = 0; // 0..119

private:
    // Single-page interactive view: 5x3 page tabs + 8 rotary encoder strips.
    class PagesView : public juce::Component {
    public:
        explicit PagesView(ParameterPagesPanel& owner) : owner_(owner)
        {
            for (int i = 0; i < 8; ++i)
                addAndMakeVisible(knobs_.add(new KnobStrip(owner, i)));
        }

        void refresh()
        {
            for (auto* k : knobs_)
                k->repaint();
            repaint();
        }

        void paint(juce::Graphics& g) override
        {
            auto r = getLocalBounds().reduced(12, 10);
            auto selector = r.removeFromTop(66);
            g.setColour(kSurface);
            g.fillRoundedRectangle(selector.toFloat(), 6.0f);
            g.setColour(kBorder);
            g.drawRoundedRectangle(selector.toFloat().reduced(0.5f), 6.0f, 1.0f);

            // 5 Page groups (A..E), each with 3 sub-page buttons (1..3).
            const int groupW = selector.getWidth() / 5;
            for (int letter = 0; letter < 5; ++letter) {
                auto grp = juce::Rectangle<int>(selector.getX() + letter * groupW, selector.getY(), groupW, selector.getHeight())
                               .reduced(6, 6);
                g.setColour(kDim);
                g.setFont(theme::font(true));
                g.drawText("Page " + juce::String::charToString(static_cast<juce::juce_wchar>('A' + letter)),
                           grp.removeFromTop(18), juce::Justification::centred);
                const int bw = grp.getWidth() / 3;
                for (int col = 0; col < 3; ++col) {
                    const int page = letter * 3 + col;
                    const auto b = juce::Rectangle<int>(grp.getX() + col * bw, grp.getY() + 2, bw, grp.getHeight() - 4).reduced(2, 0);
                    pageRects_[static_cast<std::size_t>(page)] = b;
                    const bool active = (page == owner_.currentPage_);
                    const bool used = pageHasAssignments(owner_.doc_, owner_.globalMode_, page);
                    g.setColour(active ? kAccent : (used ? juce::Colour(0xff383e4a) : kCard));
                    g.fillRoundedRectangle(b.toFloat(), 4.0f);
                    g.setColour(active ? juce::Colours::white : kBorder);
                    g.drawRoundedRectangle(b.toFloat().reduced(0.5f), 4.0f, 1.0f);
                    g.setColour(active ? juce::Colours::white : (used ? kInk : kDim));
                    g.setFont(theme::font(active));
                    g.drawText(pageTitle(page), b, juce::Justification::centred);
                    if (used) {
                        g.setColour(active ? kAmber : kCyan);
                        g.fillEllipse(static_cast<float>(b.getRight() - 8), static_cast<float>(b.getY() + 4), 4.0f, 4.0f);
                    }
                }
            }
        }

        void mouseDown(const juce::MouseEvent& e) override
        {
            for (int p = 0; p < 15; ++p) {
                if (pageRects_[static_cast<std::size_t>(p)].contains(e.getPosition())) {
                    owner_.selectPage(p);
                    return;
                }
            }
        }

        void resized() override
        {
            auto r = getLocalBounds().reduced(12, 10);
            r.removeFromTop(78);
            // 2 rows x 4 columns if narrow, or 1 row x 8 columns (classic G2 front panel) when wide enough.
            const bool singleRow = r.getWidth() >= 760;
            const int cols = singleRow ? 8 : 4;
            const int rows = singleRow ? 1 : 2;
            const int gap = 8;
            const int cw = (r.getWidth() - (cols - 1) * gap) / cols;
            const int ch = std::min(singleRow ? 290 : 195, (r.getHeight() - (rows - 1) * gap) / rows);
            const int startY = r.getY() + std::max(0, (r.getHeight() - (rows * ch + (rows - 1) * gap)) / 2);
            for (int i = 0; i < 8; ++i) {
                const int col = i % cols, row = i / cols;
                knobs_[i]->setBounds(r.getX() + col * (cw + gap), startY + row * (ch + gap), cw, ch);
            }
        }

    private:
        class KnobStrip : public juce::Component, public juce::DragAndDropTarget {
        public:
            KnobStrip(ParameterPagesPanel& owner, int indexInPage) : owner_(owner), index_(indexInPage) {}

            int knobIndex() const { return owner_.currentPage_ * edit::kKnobsPerPage + index_; }

            void paint(juce::Graphics& g) override
            {
                const int k = knobIndex();
                const auto info = describeKnob(owner_.doc_, owner_.globalMode_, k);
                const bool selected = (k == owner_.selectedKnob_);
                const auto r = getLocalBounds().toFloat();

                g.setColour(dropTarget_ ? kAccent.withAlpha(0.25f) : kCard);
                g.fillRoundedRectangle(r, 6.0f);
                g.setColour(dropTarget_ ? kAmber : (selected ? kAccent : kBorder));
                g.drawRoundedRectangle(r.reduced(0.5f), 6.0f, selected || dropTarget_ ? 1.8f : 1.0f);

                // Top header: knob slot id ("A1-1") + optional MIDI CC badge.
                auto area = getLocalBounds().reduced(6, 6);
                auto hdr = area.removeFromTop(18);
                g.setColour(selected ? kAmber : kDim);
                g.setFont(theme::font(true));
                g.drawText(juce::String(edit::knobName(k)), hdr.removeFromLeft(44), juce::Justification::centredLeft);
                if (owner_.showMidi_ && info.midiCc) {
                    const auto pill = hdr.removeFromRight(42).reduced(0, 1);
                    g.setColour(juce::Colour(0xff234866));
                    g.fillRoundedRectangle(pill.toFloat(), 3.0f);
                    g.setColour(kCyan);
                    g.setFont(theme::font(true));
                    g.drawFittedText("CC" + juce::String(*info.midiCc), pill, juce::Justification::centred, 1);
                }

                // Classic G2 LCD readout box.
                area.removeFromTop(4);
                auto lcd = area.removeFromTop(54);
                g.setColour(kLcdBg);
                g.fillRoundedRectangle(lcd.toFloat(), 4.0f);
                g.setColour(juce::Colour(0xff2d4a38));
                g.drawRoundedRectangle(lcd.toFloat().reduced(0.5f), 4.0f, 1.0f);
                auto inner = lcd.reduced(4, 3);
                if (info.assigned) {
                    g.setColour(kLcdDim);
                    g.setFont(theme::font());
                    g.drawFittedText(info.moduleLabel, inner.removeFromTop(15), juce::Justification::centred, 1, 0.75f);
                    g.setColour(kLcdInk);
                    g.setFont(theme::font(true));
                    g.drawFittedText(info.paramLabel, inner.removeFromTop(16), juce::Justification::centred, 1, 0.75f);
                    g.setColour(kAmber);
                    g.setFont(theme::font(true));
                    g.drawFittedText(info.valueText, inner, juce::Justification::centred, 1, 0.8f);
                } else {
                    g.setColour(kLcdDim.withAlpha(0.45f));
                    g.setFont(theme::font());
                    g.drawFittedText("(unassigned)", inner, juce::Justification::centred, 1);
                }

                // Rotary encoder with 15-LED ring.
                area.removeFromTop(8);
                const float dialSize = std::min(static_cast<float>(area.getWidth()), static_cast<float>(area.getHeight()) - 22.0f);
                const auto dialBox = area.removeFromTop(static_cast<int>(std::max(44.0f, dialSize))).toFloat();
                const auto c = dialBox.getCentre();
                const float ringR = std::max(18.0f, std::min(dialBox.getWidth(), dialBox.getHeight()) * 0.42f);
                const float knobR = ringR * 0.72f;
                const float norm = info.assigned && !info.isLed ? static_cast<float>(info.value) / static_cast<float>(info.max) : 0.0f;

                constexpr int kLeds = 15;
                const int litIndex = info.assigned ? juce::jlimit(0, kLeds - 1, juce::roundToInt(norm * (kLeds - 1))) : -1;
                for (int l = 0; l < kLeds; ++l) {
                    const float deg = -135.0f + 270.0f * static_cast<float>(l) / static_cast<float>(kLeds - 1);
                    const float rad = juce::degreesToRadians(deg);
                    const float lx = c.x + ringR * std::sin(rad);
                    const float ly = c.y - ringR * std::cos(rad);
                    const bool lit = info.assigned && !info.isLed && l <= litIndex;
                    g.setColour(lit ? (l == litIndex ? kAmber : kCyan) : juce::Colour(0xff3a3f4a));
                    g.fillEllipse(lx - 2.3f, ly - 2.3f, 4.6f, 4.6f);
                }

                g.setColour(info.assigned ? juce::Colour(0xff3e4450) : juce::Colour(0xff2a2d34));
                g.fillEllipse(c.x - knobR, c.y - knobR, knobR * 2.0f, knobR * 2.0f);
                g.setColour(hovered_ ? kAmber : kBorder);
                g.drawEllipse(c.x - knobR, c.y - knobR, knobR * 2.0f, knobR * 2.0f, 1.3f);

                if (info.assigned && !info.isLed) {
                    const float angle = juce::degreesToRadians(-135.0f + 270.0f * norm);
                    g.setColour(kInk);
                    g.drawLine(c.x + knobR * 0.25f * std::sin(angle), c.y - knobR * 0.25f * std::cos(angle),
                               c.x + knobR * 0.82f * std::sin(angle), c.y - knobR * 0.82f * std::cos(angle), 2.2f);
                }

                // Bottom hint
                if (area.getHeight() >= 16) {
                    g.setColour(kDim.withAlpha(0.75f));
                    g.setFont(theme::font());
                    g.drawFittedText(info.assigned ? "Drag to edit" : "Right-click", area, juce::Justification::centredBottom, 1, 0.8f);
                }
            }

            void mouseEnter(const juce::MouseEvent&) override { hovered_ = true; repaint(); }
            void mouseExit(const juce::MouseEvent&) override { hovered_ = false; repaint(); }

            void mouseDown(const juce::MouseEvent& e) override
            {
                const int k = knobIndex();
                owner_.selectKnob(k);
                if (e.mods.isPopupMenu()) {
                    owner_.showKnobContextMenu(k, this);
                    return;
                }
                const auto info = describeKnob(owner_.doc_, owner_.globalMode_, k);
                // Dragging from the top LCD moves/reorganizes the knob assignment; dragging on the dial tweaks value.
                draggingAssignment_ = (e.y < 82 && info.assigned);
                dragStartValue_ = info.value;
                dragMax_ = info.max;
                canTweak_ = !draggingAssignment_ && info.assigned && !info.isLed;
            }

            void mouseDrag(const juce::MouseEvent& e) override
            {
                if (e.mods.isPopupMenu())
                    return;
                if (draggingAssignment_) {
                    if (e.getDistanceFromDragStart() >= 6) {
                        draggingAssignment_ = false;
                        owner_.startDragging("g2knob:" + juce::String(knobIndex()), this);
                    }
                    return;
                }
                if (!canTweak_)
                    return;
                const int perStep = std::max(1, 200 / (dragMax_ + 1)) * (e.mods.isShiftDown() ? 4 : 1);
                const int delta = knobControlMode() == KnobControlMode::Horizontal
                    ? (e.x - e.getMouseDownX())
                    : (e.getMouseDownY() - e.y);
                owner_.setKnobValue(knobIndex(), dragStartValue_ + delta / perStep, true);
            }

            void mouseDoubleClick(const juce::MouseEvent&) override
            {
                owner_.focusTarget(knobIndex());
            }

            bool isInterestedInDragSource(const SourceDetails& details) override
            {
                return details.description.toString().startsWith("g2knob:");
            }
            void itemDragEnter(const SourceDetails&) override { dropTarget_ = true; repaint(); }
            void itemDragExit(const SourceDetails&) override { dropTarget_ = false; repaint(); }
            void itemDropped(const SourceDetails& details) override
            {
                dropTarget_ = false;
                repaint();
                const int from = details.description.toString().fromFirstOccurrenceOf("g2knob:", false, false).getIntValue();
                owner_.moveKnobTo(from, knobIndex());
            }

        private:
            ParameterPagesPanel& owner_;
            int index_ = 0;
            bool hovered_ = false;
            bool dropTarget_ = false;
            bool draggingAssignment_ = false;
            bool canTweak_ = false;
            int dragStartValue_ = 0;
            int dragMax_ = 127;
        };

        ParameterPagesPanel& owner_;
        std::array<juce::Rectangle<int>, 15> pageRects_;
        juce::OwnedArray<KnobStrip> knobs_;
    };

    // Classic Parameter Overview: 5 rows (Pages A..E) x 3 columns (1..3) x 8 knobs = all 120 slots at once.
    class OverviewView : public juce::Component, public juce::DragAndDropTarget {
    public:
        explicit OverviewView(ParameterPagesPanel& owner) : owner_(owner) {}

        void refresh() { repaint(); }

        void paint(juce::Graphics& g) override
        {
            computeCells();
            g.setFont(theme::font());
            for (int page = 0; page < 15; ++page) {
                const auto block = blockRects_[static_cast<std::size_t>(page)];
                const bool pageSelected = (page == owner_.currentPage_);
                g.setColour(kSurface);
                g.fillRoundedRectangle(block.toFloat(), 5.0f);
                g.setColour(pageSelected ? kAccent.withAlpha(0.7f) : kBorder);
                g.drawRoundedRectangle(block.toFloat().reduced(0.5f), 5.0f, 1.0f);

                auto hdr = block.withHeight(18).reduced(6, 0);
                g.setColour(pageSelected ? kAmber : kDim);
                g.setFont(theme::font(true));
                g.drawText("Page " + pageTitle(page), hdr, juce::Justification::centredLeft);

                for (int k = 0; k < 8; ++k) {
                    const int idx = page * 8 + k;
                    const auto cell = cellRects_[static_cast<std::size_t>(idx)];
                    const auto info = describeKnob(owner_.doc_, owner_.globalMode_, idx);
                    const bool sel = (idx == owner_.selectedKnob_);
                    const bool drop = (idx == dropHover_);

                    g.setColour(drop ? kAccent.withAlpha(0.45f)
                                     : sel ? kAccent.withAlpha(0.28f)
                                           : info.assigned ? kCard : juce::Colour(0xff22252b));
                    g.fillRoundedRectangle(cell.toFloat(), 3.0f);
                    if (sel || drop) {
                        g.setColour(drop ? kAmber : kAccent);
                        g.drawRoundedRectangle(cell.toFloat().reduced(0.5f), 3.0f, 1.2f);
                    }

                    auto row = cell.reduced(4, 0);
                    g.setColour(kDim);
                    g.setFont(theme::font());
                    g.drawText(juce::String(k + 1), row.removeFromLeft(13), juce::Justification::centredLeft);

                    if (info.assigned) {
                        const juce::String rightText = (owner_.showMidi_ && info.midiCc)
                            ? ("CC" + juce::String(*info.midiCc))
                            : info.valueText;
                        const int rw = std::min(56, row.getWidth() / 3);
                        auto rightBox = row.removeFromRight(rw);
                        g.setColour(owner_.showMidi_ && info.midiCc ? kCyan : kAmber);
                        g.setFont(theme::font(owner_.showMidi_ && info.midiCc));
                        g.drawFittedText(rightText, rightBox, juce::Justification::centredRight, 1, 0.7f);
                        g.setColour(kInk);
                        g.setFont(theme::font());
                        const juce::String label = info.paramLabel.isNotEmpty()
                            ? (info.moduleLabel + " " + info.paramLabel)
                            : info.moduleLabel;
                        g.drawFittedText(label, row.withTrimmedRight(3), juce::Justification::centredLeft, 1, 0.75f);
                    } else {
                        g.setColour(kDim.withAlpha(0.32f));
                        g.drawText("-", row, juce::Justification::centredLeft);
                    }
                }
            }
        }

        void mouseDown(const juce::MouseEvent& e) override
        {
            const int idx = cellAt(e.getPosition());
            if (idx < 0)
                return;
            owner_.selectKnob(idx);
            if (e.mods.isPopupMenu()) {
                owner_.showKnobContextMenu(idx, this);
                return;
            }
            dragFrom_ = describeKnob(owner_.doc_, owner_.globalMode_, idx).assigned ? idx : -1;
        }

        void mouseDrag(const juce::MouseEvent& e) override
        {
            if (dragFrom_ >= 0 && e.getDistanceFromDragStart() >= 5) {
                const int from = dragFrom_;
                dragFrom_ = -1;
                owner_.startDragging("g2knob:" + juce::String(from), this);
            }
        }

        void mouseDoubleClick(const juce::MouseEvent& e) override
        {
            const int idx = cellAt(e.getPosition());
            if (idx < 0)
                return;
            owner_.selectPage(idx / 8);
            owner_.setOverviewMode(false);
        }

        bool isInterestedInDragSource(const SourceDetails& details) override
        {
            return details.description.toString().startsWith("g2knob:");
        }
        void itemDragMove(const SourceDetails& details) override
        {
            const int next = cellAt(details.localPosition);
            if (next != dropHover_) {
                dropHover_ = next;
                repaint();
            }
        }
        void itemDragExit(const SourceDetails&) override
        {
            dropHover_ = -1;
            repaint();
        }
        void itemDropped(const SourceDetails& details) override
        {
            const int target = cellAt(details.localPosition);
            dropHover_ = -1;
            repaint();
            if (target < 0)
                return;
            const int from = details.description.toString().fromFirstOccurrenceOf("g2knob:", false, false).getIntValue();
            owner_.moveKnobTo(from, target);
        }

    private:
        void computeCells()
        {
            auto r = getLocalBounds().reduced(10, 8);
            constexpr int cols = 3, rows = 5, gapX = 8, gapY = 6;
            const int bw = (r.getWidth() - (cols - 1) * gapX) / cols;
            const int bh = (r.getHeight() - (rows - 1) * gapY) / rows;
            for (int row = 0; row < rows; ++row) {
                for (int col = 0; col < cols; ++col) {
                    const int page = row * cols + col;
                    const auto block = juce::Rectangle<int>(r.getX() + col * (bw + gapX), r.getY() + row * (bh + gapY), bw, bh);
                    blockRects_[static_cast<std::size_t>(page)] = block;
                    auto inner = block.withTrimmedTop(19).reduced(4, 3);
                    // 2 columns x 4 rows inside each page block for clean readability even at default height!
                    const int cellW = (inner.getWidth() - 4) / 2;
                    const int cellH = std::max(13, (inner.getHeight() - 3 * 2) / 4);
                    for (int k = 0; k < 8; ++k) {
                        const int cx = k / 4; // 0: knobs 1..4, 1: knobs 5..8
                        const int cy = k % 4;
                        cellRects_[static_cast<std::size_t>(page * 8 + k)] = {
                            inner.getX() + cx * (cellW + 4),
                            inner.getY() + cy * (cellH + 2),
                            cellW,
                            cellH,
                        };
                    }
                }
            }
        }

        int cellAt(juce::Point<int> p) const
        {
            for (int i = 0; i < g2::kKnobCount; ++i)
                if (cellRects_[static_cast<std::size_t>(i)].contains(p))
                    return i;
            return -1;
        }

        ParameterPagesPanel& owner_;
        std::array<juce::Rectangle<int>, 15> blockRects_;
        std::array<juce::Rectangle<int>, g2::kKnobCount> cellRects_;
        int dragFrom_ = -1;
        int dropHover_ = -1;
    };

    void rebuildLayout()
    {
        pagesView_->setVisible(!overviewMode_);
        overviewView_->setVisible(overviewMode_);
        refresh();
    }

    void changeListenerCallback(juce::ChangeBroadcaster*) override { refresh(); }

    ModeSegment mode_{"Pages", "Overview"};
    juce::TextButton globalToggle_{"Global Pages"};
    juce::TextButton viewMidi_{"View MIDI"};
    juce::TextButton assignMidi_{"Assign MIDI"};
    juce::TextButton clearMidi_{"Clear MIDI"};
    juce::TextButton assignFocused_{"Assign"};
    std::unique_ptr<PagesView> pagesView_;
    std::unique_ptr<OverviewView> overviewView_;
    juce::Label status_, count_;
};

ParameterPagesWindow::ParameterPagesWindow(PatchDocument& doc, SynthSync* synth)
    : DocumentWindow("Parameter Pages & Overview", kBg,
                     DocumentWindow::closeButton | DocumentWindow::minimiseButton | DocumentWindow::maximiseButton),
      panel_(std::make_unique<ParameterPagesPanel>(doc, synth))
{
    panel_->onJumpToFocus = [this] {
        if (onJumpToFocus)
            onJumpToFocus();
    };
    setUsingNativeTitleBar(true);
    setContentNonOwned(panel_.get(), true);
    setResizable(true, true);
    setResizeLimits(680, 440, 1600, 1100);
    centreWithSize(panel_->getWidth(), panel_->getHeight());
}

ParameterPagesWindow::~ParameterPagesWindow()
{
    clearContentComponent();
}

void ParameterPagesWindow::setSynth(SynthSync* synth)
{
    panel_->setSynth(synth);
}

void ParameterPagesWindow::open(bool overviewMode)
{
    panel_->setOverviewMode(overviewMode);
    setVisible(true);
    toFront(true);
}

void ParameterPagesWindow::closeButtonPressed()
{
    setVisible(false);
}

} // namespace g2ui
