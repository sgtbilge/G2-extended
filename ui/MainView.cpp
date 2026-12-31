#include "MainView.h"

#include "BackgroundMenu.h"
#include "CableColours.h"

#include "g2/proto/logging_transport.hpp"
#include "CableLayout.h"

#include "Dialogs.h"
#include "LiveEditing.h"
#include "LiveShow.h"
#include "MenuBar.h"
#include "MenuIds.h"
#include "PatchKeys.h"
#include "PatchLibrary.h"
#include "PatchLibraryModel.h"
#include "PlatformShortcuts.h"
#include "SynthSettingsWindow.h"
#include "ToolbarLayout.h"
#include "ZoomFit.h"

#include "g2/patch_load.hpp"

#include <algorithm>
#include <cmath>

namespace g2ui {
namespace {

using namespace menuid;

} // namespace

// Classic toolbar cable-visibility strip (manual p62): 7 colored toggles + H (Hide All) + S (Shake).
class MainView::CableToolbar : public juce::Component, public juce::SettableTooltipClient {
public:
    explicit CableToolbar(MainView& owner) : owner_(owner)
    {
        setTitle("Cable Visibility Controls");
        setDescription("Toggle 7 cable colors, Hide All cables, or Shake curved cables");
        setAccessible(true);
        setTooltip("Toggle cable colors (click dots), Hide All cables (H / Space), or Shake curved cables (S / Ctrl+Space)");
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
    }

    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override
    {
        return std::make_unique<juce::AccessibilityHandler>(*this, juce::AccessibilityRole::group);
    }

    static constexpr int kWidth = 7 * 15 + 4 + 22 + 2 + 22 + 6; // 161 px

    void paint(juce::Graphics& g) override
    {
        const auto b = getLocalBounds().toFloat();
        g.setColour(juce::Colour(0xff23252a));
        g.fillRoundedRectangle(b, 5.0f);
        g.setColour(juce::Colour(0xff3b3e47));
        g.drawRoundedRectangle(b.reduced(0.5f), 5.0f, 1.0f);

        const auto& vis = owner_.doc_.patch().header.cablesVisible;
        const bool allHidden = !owner_.doc_.cablesShown();
        for (int c = 0; c < 7; ++c) {
            const auto cell = dotRect(c);
            const auto rgb = originalCableRgb(static_cast<g2::CableColor>(c));
            const juce::Colour col(rgb.r, rgb.g, rgb.b);
            const bool on = vis[static_cast<std::size_t>(c)];
            const auto d = cell.withSizeKeepingCentre(9.5f, 9.5f);
            if (on) {
                g.setColour(allHidden ? col.withAlpha(0.38f) : col);
                g.fillEllipse(d);
            } else {
                g.setColour(col.withAlpha(0.55f));
                g.drawEllipse(d.reduced(0.75f), 1.3f);
            }
            if (hovered_ == c) {
                g.setColour(juce::Colours::white.withAlpha(0.85f));
                g.drawEllipse(d.expanded(1.2f), 1.0f);
            }
        }

        auto drawBtn = [&](int idx, juce::Rectangle<float> r, const juce::String& label, bool active, bool enabled) {
            g.setColour(active ? juce::Colour(0xffd08020)
                               : (hovered_ == idx && enabled ? juce::Colour(0xff3e424c) : juce::Colour(0xff2e3139)));
            g.fillRoundedRectangle(r, 3.5f);
            g.setColour(active ? juce::Colours::white : (enabled ? juce::Colour(0xffd2d6de) : juce::Colour(0xff646973)));
            g.setFont(theme::font(true));
            g.drawText(label, r.toNearestInt(), juce::Justification::centred, false);
        };
        drawBtn(7, hideRect(), "H", allHidden, true);
        drawBtn(8, shakeRect(), "S", false, isCurved(cableStyle()));
    }

    void mouseMove(const juce::MouseEvent& e) override { setHover(hitAt(e.position)); }
    void mouseExit(const juce::MouseEvent&) override { setHover(-1); }
    void mouseDown(const juce::MouseEvent& e) override
    {
        const int h = hitAt(e.position);
        if (h >= 0 && h < 7) {
            const auto colour = static_cast<g2::CableColor>(h);
            const bool visible = !owner_.doc_.patch().header.cablesVisible[static_cast<std::size_t>(colour)];
            owner_.doc_.perform(visible ? "Show cables" : "Hide cables",
                                [&](g2::Patch& p) { g2::edit::setCablesVisible(p, colour, visible); });
            repaint();
        } else if (h == 7) {
            owner_.doc_.toggleCablesShown();
            owner_.setStatus(owner_.doc_.cablesShown() ? "Cables shown" : "All cables hidden (Space shows them)");
            repaint();
        } else if (h == 8 && isCurved(cableStyle())) {
            owner_.va_.shakeCables();
            owner_.fx_.shakeCables();
            owner_.setStatus("Shook curved cables");
        }
    }

private:
    juce::Rectangle<float> dotRect(int c) const
    {
        return {4.0f + static_cast<float>(c) * 15.0f, 3.0f, 15.0f, static_cast<float>(getHeight() - 6)};
    }
    juce::Rectangle<float> hideRect() const
    {
        return {4.0f + 7.0f * 15.0f + 3.0f, 3.0f, 22.0f, static_cast<float>(getHeight() - 6)};
    }
    juce::Rectangle<float> shakeRect() const
    {
        return {4.0f + 7.0f * 15.0f + 27.0f, 3.0f, 22.0f, static_cast<float>(getHeight() - 6)};
    }
    int hitAt(juce::Point<float> p) const
    {
        for (int c = 0; c < 7; ++c)
            if (dotRect(c).contains(p))
                return c;
        if (hideRect().contains(p))
            return 7;
        if (shakeRect().contains(p))
            return 8;
        return -1;
    }
    void setHover(int h)
    {
        if (hovered_ != h) {
            hovered_ = h;
            repaint();
        }
    }

    MainView& owner_;
    int hovered_ = -1;
};

// Classic 4-bar visual load meter (VA Cycles, VA Mem, FX Cycles, FX Mem) beside the text load readout.
class MainView::LoadMeters : public juce::Component, public juce::SettableTooltipClient {
public:
    static constexpr int kWidth = 96;

    LoadMeters()
    {
        setTitle("DSP Load Meters");
        setDescription("Patch DSP load inactive");
        setAccessible(true);
    }

    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override
    {
        return std::make_unique<juce::AccessibilityHandler>(*this, juce::AccessibilityRole::progressBar);
    }

    void setValues(bool active, float vaCyc, float vaMem, float fxCyc, float fxMem)
    {
        active_ = active;
        vals_ = {vaCyc, vaMem, fxCyc, fxMem};
        if (active) {
            const auto summary = "VA Cycles " + juce::String(juce::roundToInt(vaCyc * 100.0f)) + "%, "
                               + "VA Mem " + juce::String(juce::roundToInt(vaMem * 100.0f)) + "%, "
                               + "FX Cycles " + juce::String(juce::roundToInt(fxCyc * 100.0f)) + "%, "
                               + "FX Mem " + juce::String(juce::roundToInt(fxMem * 100.0f)) + "%";
            setDescription(summary);
            setTooltip(summary);
        } else {
            setDescription("Patch DSP load inactive");
            setTooltip({});
        }
        repaint();
    }

    void paint(juce::Graphics& g) override
    {
        g.fillAll(juce::Colour(0xff26282c));
        const auto area = getLocalBounds().reduced(4, 4).toFloat();
        const float bw = (area.getWidth() - 9.0f) * 0.25f;
        for (int i = 0; i < 4; ++i) {
            const float x = area.getX() + static_cast<float>(i) * (bw + 3.0f);
            const auto track = juce::Rectangle<float>(x, area.getY(), bw, area.getHeight());
            g.setColour(juce::Colour(0xff191b1f));
            g.fillRoundedRectangle(track, 1.5f);
            g.setColour(juce::Colour(0xff3a3e47));
            g.drawRoundedRectangle(track.reduced(0.5f), 1.5f, 0.8f);
            if (!active_)
                continue;
            const float v = vals_[static_cast<std::size_t>(i)];
            const float fillH = std::max(1.5f, track.getHeight() * juce::jlimit(0.0f, 1.0f, v));
            const auto col = v > 1.0f ? juce::Colour(0xffff5a5a)
                           : v > 0.85f ? juce::Colour(0xffffb347)
                           : (i < 2 ? juce::Colour(0xff4fa8e8) : juce::Colour(0xffb36ad6));
            g.setColour(col);
            g.fillRoundedRectangle(track.withTop(track.getBottom() - fillH).reduced(1.0f, 0.5f), 1.0f);
        }
    }

private:
    bool active_ = false;
    std::array<float, 4> vals_{0.0f, 0.0f, 0.0f, 0.0f};
};

MainView::MainView(PatchDocument& doc, bool standalone)
    : doc_(doc), standalone_(standalone), va_(doc, g2::Location::Va), fx_(doc, g2::Location::Fx)
{
    setLookAndFeel(&lookAndFeel_.get());
    recent_.setMaxNumberOfItems(kRecentMax);
    recent_.restoreFromString(userSettings().getValue("recentFiles"));

    if (standalone_) {
#if JUCE_MAC
        juce::MenuBarModel::setMacMainMenu(this);
#else
        menuBar_ = std::make_unique<juce::MenuBarComponent>(this);
        addAndMakeVisible(*menuBar_);
#endif
    } else {
        menuButton_.setTooltip("File, Edit and View commands");
        menuButton_.onClick = [this] {
            juce::PopupMenu menu;
            const auto names = getMenuBarNames();
            for (int i = 0; i < names.size(); ++i)
                menu.addSubMenu(names[i], getMenuForIndex(i, names[i]));
            menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&menuButton_),
                               [safe = juce::Component::SafePointer<MainView>(this)](int id) {
                                   if (safe && id > 0)
                                       safe->menuItemSelected(id, 0);
                               });
        };
        addAndMakeVisible(menuButton_);
    }

    // The patch name: double-click to edit (16 characters, as on the G2).
    name_.setFont(theme::font(true));
    name_.setEditable(false, true, false);
    name_.setTooltip("Patch name: double-click to rename (up to 16 characters)");
    name_.onEditorShow = [this] {
        // The G2's 16 characters, from its set (CNameDialog refuses other keys).
        if (auto* editor = name_.getCurrentTextEditor())
            editor->setInputRestrictions(PatchDocument::kMaxNameLength, PatchDocument::allowedNameCharacters());
    };
    name_.onTextChange = [this] { doc_.setName(name_.getText()); };
    slotPrefix_.setFont(theme::font());
    slotPrefix_.setColour(juce::Label::textColourId, juce::Colour(0xffa8adb6));
    edited_.setFont(theme::font());
    edited_.setColour(juce::Label::textColourId, juce::Colour(0xffa8adb6));
    for (auto* l : {&slotPrefix_, &name_, &edited_})
        addAndMakeVisible(l);

    variationLabel_.setFont(theme::font());
    variationLabel_.setColour(juce::Label::textColourId, juce::Colour(0xffa8adb6));
    variationLabel_.setJustificationType(juce::Justification::centredRight);
    variationLabel_.setTooltip("A patch holds 8 variations: complete sets of knob and setting values, switchable "
                               "live. Pick the one to see and edit (keys 1-8).");
    addAndMakeVisible(variationLabel_);
    for (int i = 0; i < g2::kUserVariations; ++i) {
        auto* b = variations_.add(new VariationButton(juce::String(i + 1)));
        b->setClickingTogglesState(true);
        b->setRadioGroupId(1);
        b->setTooltip("Variation " + juce::String(i + 1)
                      + ": left-click to select (keys 1-8), right-click to Copy To another variation or Init");
        b->setColour(juce::TextButton::buttonOnColourId, juce::Colour(0xffd08020));
        b->onClick = [this, i] { doc_.setVariation(i); };
        b->onPopup = [this, i, b] { showVariationMenu(i, b); };
        addAndMakeVisible(b);
    }
    // The original's Init button beside the variations: the init variation into the one shown.
    varInit_.setTooltip("Init: recall the variation init (the Init variation's values into this variation)");
    varInit_.onClick = [this] { recallVariationInit(); };
    addAndMakeVisible(varInit_);
    cableBar_ = std::make_unique<CableToolbar>(*this);
    addAndMakeVisible(*cableBar_);
    clockBpm_.setRange(30, 240, 1);
    clockBpm_.setSliderStyle(juce::Slider::IncDecButtons);
    clockBpm_.setTextBoxStyle(juce::Slider::TextBoxLeft, false, 44, 24);
    clockBpm_.setTextValueSuffix(" BPM");
    clockBpm_.setTooltip("Performance Master Clock tempo (30-240 BPM, manual p59)");
    clockBpm_.onValueChange = [this] {
        const auto bpm = static_cast<std::uint8_t>(clockBpm_.getValue());
        if (const auto* perf = doc_.performance(); perf && perf->header.masterClockBpm != bpm)
            doc_.editPerformance([bpm](g2::file::PerfHeader& h) { h.masterClockBpm = bpm; });
    };
    clockRun_.setClickingTogglesState(true);
    clockRun_.setColour(juce::TextButton::buttonOnColourId, juce::Colour(0xff2c8a4b));
    clockRun_.setTooltip("Start / stop Performance Master Clock (R key, manual p59)");
    clockRun_.onClick = [this] {
        const std::uint8_t run = clockRun_.getToggleState() ? 1 : 0;
        doc_.editPerformance([run](g2::file::PerfHeader& h) { h.masterClockRun = run; });
    };
    addChildComponent(clockBpm_);
    addChildComponent(clockRun_);
    for (int i = 0; i < 4; ++i) {
        auto* b = slots_.add(new juce::TextButton(juce::String::charToString(static_cast<juce::juce_wchar>('A' + i))));
        b->setClickingTogglesState(true);
        b->setRadioGroupId(2);
        b->setColour(juce::TextButton::buttonOnColourId, juce::Colour(0xff3070c0));
        b->onClick = [this, i] { slotClicked(i); };
        addChildComponent(b);
        addChildComponent(keyboardMarks_.add(new KeyboardMark()));
    }
    status_.setFont(theme::font());
    status_.setTitle("Status");
    status_.setColour(juce::Label::backgroundColourId, juce::Colour(0xff26282c));
    addAndMakeVisible(status_);
    load_.setFont(theme::font());
    load_.setTitle("Patch DSP Load");
    load_.setJustificationType(juce::Justification::centredRight);
    load_.setColour(juce::Label::backgroundColourId, juce::Colour(0xff26282c));
    load_.setTooltip("Patch load as the synth reports it while the patch is live on it (\"--\" until then, as in "
                     "the original editor). View > Show Load Estimate Offline shows G2-extended's estimate instead.");
    addAndMakeVisible(load_);
    loadMeters_ = std::make_unique<LoadMeters>();
    addAndMakeVisible(*loadMeters_);
    synthStatus_.setFont(theme::font());
    synthStatus_.setTitle("Synth Connection");
    synthStatus_.setColour(juce::Label::backgroundColourId, juce::Colour(0xff26282c));
    synthStatus_.setTooltip("The connection to the G2 (Synth menu). \"live\": edits go to the synth as you make them.");
    synthStatus_.onClick = [this] { showFirstRunSetup(); };
    addChildComponent(synthStatus_);

    settings_.onStatus = [this](const juce::String& s) { setStatus(s); };
    settings_.onLayoutChanged = [this] { resized(); };
    // The background pop-up's synth items (BackgroundMenu.h): a patch to a slot or Local, a performance on or off.
    auto lastCc = [this] { return synth_ != nullptr ? synth_->lastMidiCc() : std::nullopt; };
    settings_.lastMidiCc = lastCc;
    for (auto* area : {&va_, &fx_})
        area->lastMidiCc = lastCc;
    for (auto* area : {&va_, &fx_})
        area->addSynthItems = [this](juce::PopupMenu& m) {
            if (synth_ == nullptr)
                return;
            const auto items = synthItems(synth_->ready(), doc_.isPerformance(), synth_->performanceBound(), synth_->boundSlot());
            for (std::size_t i = 0; i < items.size(); ++i) {
                juce::PopupMenu::Item it(items[i].label);
                it.itemID = 20000 + static_cast<int>(i); // not one of the area's own ids
                it.isTicked = items[i].ticked;
                const int slot = static_cast<int>(i);
                if (doc_.isPerformance())
                    it.action = [this] { synth_->performanceBound() ? synth_->unbind() : synth_->sendPerformance(); };
                else if (slot < 4)
                    it.action = [this, slot] { synth_->sendPatch(slot); };
                else
                    it.action = [this] { synth_->unbind(); };
                m.addItem(std::move(it));
            }
        };
    settings_.voicesOnSynth = [this] {
        return synth_ != nullptr ? std::pair{synth_->patchConnected(), synth_->currentVoices()}
                                 : std::pair<bool, std::optional<std::uint8_t>>{false, std::nullopt};
    };
    addAndMakeVisible(settings_);
    // Into the area last clicked, below its selection (CTabButton::Action).
    browser_.onAdd = [this](std::uint8_t type) { activeArea().insertModule(type); };
    browser_.onStatus = [this](const juce::String& s) { setStatus(s); };
    addAndMakeVisible(browser_);

    for (auto* area : {&va_, &fx_}) {
        area->onStatus = [this](const juce::String& s) { setStatus(s); };
        area->onShowModuleHelp = [this](std::uint8_t typeId) { showModuleHelp(typeId); };
        area->onActivated = [this](AreaView* a) {
            activeArea_ = a;
            // One selection at a time: clicking an area clears the other's.
            (a == &va_ ? fx_ : va_).clearSelection();
            menuItemsChanged();
        };
        area->onZoom = [this, area](float factor, juce::Point<int> where) { setZoom(zoom_ * factor, area, where); };
        area->onArrowKey = [this](const juce::KeyPress& key) { return keyPressed(key); };
    }
    vaPort_.setViewedComponent(&vaZoom_, false);
    fxPort_.setViewedComponent(&fxZoom_, false);

    const juce::String modKey(shortcuts::modKeyName());
    const juce::String altKey(shortcuts::altKeyName());
    zoomOut_.setTitle("Zoom Out");
    zoomIn_.setTitle("Zoom In");
    zoomReset_.setTitle("Reset Zoom");
    zoomOut_.setTooltip("Zoom out (" + modKey + " -)");
    zoomIn_.setTooltip("Zoom in (" + modKey + " +)");
    zoomReset_.setTooltip("Actual size (" + modKey + " 0). " + modKey + " + scroll or pinch to zoom around the mouse");
    zoomOut_.onClick = [this] { setZoom(zoom_ / 1.25f); };
    zoomIn_.onClick = [this] { setZoom(zoom_ * 1.25f); };
    zoomReset_.onClick = [this] { setZoom(1.0f); };
    for (auto* b : {&zoomOut_, &zoomReset_, &zoomIn_})
        addAndMakeVisible(b);
    randomizeButton_.setTitle("Randomize");
    randomizeButton_.setTooltip("Randomize the current variation (or the selected modules). Modules excluded from mutation, "
                                "switches and modes are kept. Undo to go back.");
    randomizeButton_.onClick = [this] { randomize(false); };
    mutatorButton_.setTitle("Patch Mutator");
    mutatorButton_.setTooltip("Breed new versions of the current variation: randomize, mutate, cross, audition");
    mutatorButton_.onClick = [this] { showMutator(); };
    addAndMakeVisible(randomizeButton_);
    // The focused morph group, beside Randomize and the Mutator: the original keeps its morph dials in the patch
    // window's toolbar (a click on one focuses its group, CMorphContainer::Click @00123a84); G2-extended's dials are in the
    // settings strip, collapsed by default, so the group can be chosen here too.
    morphGroup_.setTitle("Focused Morph Group");
    morphGroup_.setTooltip("The focused morph group: the one Morph Assign, the morph drag and " + altKey + "+arrows act on");
    morphGroup_.onChange = [this] {
        if (const int id = morphGroup_.getSelectedId(); id > 0 && id - 1 != doc_.focusedMorphGroup())
            doc_.setFocusedMorphGroup(id - 1);
    };
    addAndMakeVisible(morphGroup_);
    colourButton_.setTitle("Module Color");
    colourButton_.setTooltip("Module colour: new modules get it; choosing one paints the selected modules");
    colourButton_.setColour(juce::TextButton::buttonColourId, ModulePainter::moduleColour(0));
    colourButton_.onClick = [this] { chooseModuleColour(); };
    bucketButton_.setTitle("Paint Selected Modules");
    bucketButton_.setTooltip("Paint the selected modules with the module colour");
    bucketButton_.onClick = [this] {
        if (auto* a = areaWithSelection())
            a->colourSelection(moduleColour_);
    };
    addAndMakeVisible(colourButton_);
    addAndMakeVisible(bucketButton_);
    addAndMakeVisible(mutatorButton_);
    // Edit / Live: the patch, or the front panel and keyboard (Emulated G2 or hardware G2 on USB)
    editButton_.setTitle("Edit Mode");
    liveButton_.setTitle("Live Panel Mode");
    editButton_.setTooltip("Edit the patch: modules and cables (" + modKey + " L switches)");
    liveButton_.setTooltip("Live front panel and keyboard: plays the Emulated G2 or syncs with a connected G2 on USB (" + modKey + " L switches)");
    for (auto* b : {&editButton_, &liveButton_}) {
        b->setClickingTogglesState(false);
        b->setRadioGroupId(4711);
        addAndMakeVisible(b);
    }
    editButton_.setConnectedEdges(juce::Button::ConnectedOnRight);
    liveButton_.setConnectedEdges(juce::Button::ConnectedOnLeft);
    editButton_.setToggleState(true, juce::dontSendNotification);
    editButton_.onClick = [this] { setLiveMode(false); };
    liveButton_.onClick = [this] { setLiveMode(true); };
    // The original's Init 1 and Init 2, after New (manual p59): the init patch, into the active slot of a performance.
    for (auto [b, n] : {std::pair{&init1_, 1}, std::pair{&init2_, 2}}) {
        b->setTooltip("Init " + juce::String(n) + ": a new patch from Init Patch " + juce::String(n)
                      + " (File > Save InitPatch " + juce::String(n) + " makes it)");
        b->onClick = [this, n] { recallInitPatch(n); };
        addAndMakeVisible(b);
    }
    init1_.setConnectedEdges(juce::Button::ConnectedOnRight);
    init2_.setConnectedEdges(juce::Button::ConnectedOnLeft);
    live_.onOpenLibrary = [this] { showLibrary(); };
    addChildComponent(live_);
    vaPort_.setScrollBarsShown(true, true);
    fxPort_.setScrollBarsShown(true, true);
    addAndMakeVisible(vaPane_);
    addAndMakeVisible(divider_);
    addAndMakeVisible(fxPane_);
    fxPane_.setText("FX AREA", "Monophonic: runs once, shared by all voices. Put effects here (reverb, chorus, delay...).",
                    "The FX area processes the mix of all voices once. Route voices here with the Fx/Bus outputs of "
                    "the voice area, e.g. 2-Out set to Fx.");
    divider_.setTooltip("Drag to share the window between the areas. Its buttons: only the FX Area, only the Voice "
                        "Area, back to before (keys F and V switch too)");

    setWantsKeyboardFocus(true);
    doc_.addChangeListener(this);
    updateG2xModuleVisibility();
    updateToolbar();
    setZoom(static_cast<float>(userSettings().getDoubleValue("zoom", 1.0)), nullptr, std::nullopt, false);
}

MainView::~MainView()
{
#if JUCE_MAC
    if (standalone_)
        juce::MenuBarModel::setMacMainMenu(nullptr);
#endif
    setLookAndFeel(nullptr);
    doc_.removeChangeListener(this);
    synthSettings_.reset();
    paramPages_.reset();
    adjuster_.reset();
    notesWindow_.reset();
    moduleHelp_.reset();
    quickRef_.reset();
    library_.reset(); // ends an audition while the synth is still there
    if (synth_ != nullptr) {
        synth_->removeChangeListener(this);
        synth_->onFlashProblem = nullptr;
        synth_->onAlert = nullptr;
        synth_->onStatus = nullptr;
    }
}

void MainView::setSynth(SynthSync* synth)
{
    synthSettings_.reset();
    library_.reset();
    if (synth_ != nullptr) {
        synth_->removeChangeListener(this);
        synth_->onFlashProblem = nullptr;
        synth_->onAlert = nullptr;
        synth_->onStatus = nullptr;
    }
    synth_ = synth;
    if (paramPages_)
        paramPages_->setSynth(synth_);
    if (synth_ != nullptr) {
        synth_->addChangeListener(this);
        synth_->onFlashProblem = [this](const juce::String& text) { showFlashProblem(text); };
        // The original's alert when the synth reports an exception (7E).
        synth_->onAlert = [safe = juce::Component::SafePointer<MainView>(this)](const juce::String& title,
                                                                                  const juce::String& text) {
            if (safe)
                juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, title, text, "OK", safe);
        };
        synth_->onStatus = [this](const juce::String& text) { setStatus(text); };
    }
    synthStatus_.setVisible(synth_ != nullptr);
    va_.setLiveLeds(synth_);
    fx_.setLiveLeds(synth_);
    updateSynthStatus();
    menuItemsChanged();
    resized();
}

void MainView::updateLoad()
{
    // What the synth reports while the patch is live on it. Offline the
    // original shows "--" (CTBWindow::SetupLoadMeter); G2fresh's estimate
    // (some tables are approximate, patch-load.md section 2) is opt-in.
    const auto reported = synth_ != nullptr ? synth_->reportedLoad() : std::nullopt;
    if (!reported && !showLoadEstimate()) {
        load_.setText("Load   VA -- cycles, -- memory   FX -- cycles, -- memory  ", juce::dontSendNotification);
        load_.setColour(juce::Label::textColourId, juce::Colour(0xffa8adb6));
        if (loadMeters_)
            loadMeters_->setValues(false, 0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }
    const auto load = reported ? *reported : g2::patchload::compute(doc_.patch());
    auto pct = [](float f) { return juce::String(juce::roundToInt(f * 100.0f)) + "%"; };
    load_.setText(juce::String(reported ? "Load (synth)" : "Load (estimate)") + "   VA " + pct(load.vaCycles) + " cycles, "
                      + pct(load.vaMemory) + " memory   FX " + pct(load.fxCycles) + " cycles, " + pct(load.fxMemory)
                      + " memory  ",
                  juce::dontSendNotification);
    const float worst = std::max({load.vaCycles, load.vaMemory, load.fxCycles, load.fxMemory});
    load_.setColour(juce::Label::textColourId, worst > 1.0f    ? juce::Colour(0xffff5a5a)
                                               : worst > 0.85f ? juce::Colour(0xffffb347)
                                                               : juce::Colour(0xffa8adb6));
    if (loadMeters_)
        loadMeters_->setValues(true, load.vaCycles, load.vaMemory, load.fxCycles, load.fxMemory);
}

// "Low (9 ms)": a buffer of the emulated G2 with the latency it gives in this host now.
void MainView::offerExpansion(const ExpansionTest& t)
{
    updateSynthStatus();
    if (t.error.isNotEmpty()) {
        setStatus("The computer test did not finish (" + t.error + "): the voice expansion board is not fitted");
        return;
    }
    const auto speed = juce::String(t.speed, 1) + " x real time";
    juce::String text = "This computer ran a heavy patch on eight DSPs (" + juce::String(t.voices) + " voices) at " + speed
                      + ", on " + juce::String(t.threads) + " DSP threads.\n\n";
    if (t.advice == ExpansionTest::Holds)
        text << "That is enough for a host: heavy patches should play without clicks or gaps.";
    else if (t.advice == ExpansionTest::QuietOnly)
        text << "That is enough on a quiet computer only: in a busy project, heavy patches will click or drop out. "
                "Light patches play.";
    else
        text << "That is slower than real time: heavy patches will lose their audio. Light patches may play.";
    if (t.othersRunning > 0)
        text << "\n\n" << t.othersRunning << " other Emulated G2(s) ran meanwhile, which slowed the test down.";
    text << "\n\nFit the voice expansion board (twice the voices, twice the CPU)? You can remove it again in the Synth menu.";
    juce::Component::SafePointer<MainView> self(this);
    juce::AlertWindow::showOkCancelBox(
        t.advice == ExpansionTest::Holds ? juce::MessageBoxIconType::QuestionIcon : juce::MessageBoxIconType::WarningIcon,
        "Voice Expansion Board", text, "Fit the Board", "Keep Four DSPs", this,
        juce::ModalCallbackFunction::create([self](int fit) {
            if (self == nullptr || self->emulator_ == nullptr)
                return;
            if (fit != 0) {
                self->emulator_->setEmulatorExpansion(true);
                self->setStatus("Voice expansion board fitted: eight DSPs, as a G2X");
            } else {
                self->setStatus("Four DSPs kept");
            }
            self->updateSynthStatus();
            self->menuItemsChanged();
        }));
}

juce::String MainView::emulatorBufferName(int buffer) const
{
    static const char* const names[] = {"Low", "Normal", "Safe"};
    juce::String text = names[juce::jlimit(0, 2, buffer)];
    if (const double ms = emulator_ != nullptr ? emulator_->emulatorLatencyMs(buffer) : 0.0; ms > 0)
        text << " (" << juce::String(ms, 1) << " ms)";
    return text;
}

bool MainView::effectiveShowG2xModules() const
{
    return showG2xModules() || (synth_ != nullptr && synth_->supportsG2xModules());
}

void MainView::updateG2xModuleVisibility()
{
    const bool show = effectiveShowG2xModules();
    browser_.setIncludeG2xModules(show);
    va_.setIncludeG2xModules(show);
    fx_.setIncludeG2xModules(show);
}

void MainView::updateSynthStatus()
{
    // Live view works with both the Emulated G2 and a hardware/virtual G2 (LiveShow.h).
    liveButton_.setEnabled(liveAvailable());
    if (liveMode_ && !liveAvailable())
        setLiveMode(false);
    if (synth_ == nullptr) {
        updateG2xModuleVisibility();
        return;
    }
    updateG2xModuleVisibility();
    juce::String text = synth_->statusText();
    bool clickable = false;
    bool hasError = false;
    bool firstRunPrompt = false;
    if (emulator_ != nullptr && emulator_->emulatorAvailable()) {
        const int others = emulator_->emulatorsInHost() - (emulator_->emulatorRunning() ? 1 : 0);
        const juce::String emuErr = emulator_->lastEmulatorError();
        if (synth_->kind() == SynthSync::Kind::None && emuErr.isNotEmpty() && !emulator_->emulatorRunning()) {
            // Surface missing saved firmware or startup error prominently instead of silent failure (X-33).
            text = "Emulated G2: " + emuErr;
            clickable = true;
            hasError = true;
        } else if (synth_->kind() == SynthSync::Kind::None && others > 0) {
            text = "Not connected: another G2-extended here runs the Emulated G2 (Synth > Emulated G2 starts one "
                   "more, about 1.5 cores each)";
        } else if (synth_->kind() == SynthSync::Kind::None && !emulator_->emulatorRunning()
                   && userSettings().getValue("emulatorFirmware").isEmpty()) {
            // First-run guidance when no synth is connected and no G2 OS has been configured yet (X-32).
            text = "No sound yet — connect a G2 or click to set up Emulated G2";
            clickable = true;
            firstRunPrompt = true;
        } else if (emulator_->emulatorRunning() && others > 0) {
            text << "  |  " << (others + 1) << " Emulated G2s run in this host: heavy on the CPU";
        }
        if (const int dropouts = emulator_->emulatorRunning() ? emulator_->emulatorDropouts() : 0; dropouts > 0)
            text << "  |  " << dropouts << (dropouts == 1 ? " dropout" : " dropouts")
                 << (emulator_->emulatorBuffer() < 2 ? ": try Synth > Emulated G2 > Buffer" : ": the computer is too busy for the Emulated G2");
    }
    if (synth_->boundSlot() >= 0)
        text << "  |  live: slot " << juce::String::charToString(static_cast<juce::juce_wchar>('A' + synth_->boundSlot()));
    else if (synth_->performanceBound())
        text << "  |  live: performance";
    synthStatus_.setText(text, juce::dontSendNotification);
    synthStatus_.setTooltip(text);
    synthStatus_.setDescription(text);
    synthStatus_.setClickable(clickable);
    const auto colour = hasError       ? juce::Colour(0xffff9c6e)
                      : firstRunPrompt ? juce::Colour(0xff7ec4ff)
                      : synth_->ready() ? (synth_->bound() ? juce::Colour(0xff6fd06f) : juce::Colour(0xffd0d0d0))
                                        : juce::Colour(0xffa8adb6);
    synthStatus_.setColour(juce::Label::textColourId, colour);
}

void MainView::startEmulator(bool chooseFirmware)
{
    if (emulator_ == nullptr || !emulator_->emulatorAvailable())
        return;
    auto start = [this](const juce::File& firmware) {
        const auto error = emulator_->startEmulator(firmware);
        if (error.isNotEmpty()) {
            setStatus("Emulated G2: " + error);
            updateSynthStatus();
            return;
        }
        userSettings().setValue("emulatorFirmware", firmware.getFullPathName());
        setStatus("Emulated G2: starting the G2 OS from " + firmware.getFileName()
                  + " (a few seconds; the patch then plays in G2-extended)");
        updateSynthStatus();
    };
    const juce::File known{userSettings().getValue("emulatorFirmware")};
    if (!chooseFirmware && known.exists()) {
        start(known);
        return;
    }
    chooseClaviaDownload("Locate Nord Modular G2 OS v1.62 (.dmg / updater app) or a .nmg2 OS image", start);
}

void MainView::chooseClaviaDownload(const juce::String& title, std::function<void(const juce::File&)> chosen)
{
    // Clavia's free OS updater for the Mac (.dmg / updater app / .rsrc) or a direct .nmg2 OS image (X-36).
    juce::File known;
    for (const auto& path : classicSkinSources())
        if (juce::File(path).exists() && known == juce::File())
            known = juce::File(path);
    chooser_ = std::make_unique<juce::FileChooser>(
        title, known.exists() ? known : juce::File::getSpecialLocation(juce::File::userHomeDirectory),
        "*.dmg;*.nmg2;*.app;*.rsrc;*.bin");
    chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles
                              | juce::FileBrowserComponent::canSelectDirectories,
                          [done = std::move(chosen)](const juce::FileChooser& fc) {
                              if (const auto f = fc.getResult(); f != juce::File())
                                  done(f);
                          });
}

void MainView::startForLive()
{
    const bool otherSynth = synth_ != nullptr && synth_->kind() != SynthSync::Kind::None
                         && synth_->kind() != SynthSync::Kind::Emulated;
    const bool available = emulator_ != nullptr && emulator_->emulatorAvailable();
    const bool editorOnIt = synth_ != nullptr && synth_->kind() == SynthSync::Kind::Emulated;
    switch (liveShow(available, available && emulator_->emulatorRunning(), editorOnIt, otherSynth,
                     available ? emulator_->emulatorsInHost() : 0)) {
    case LiveShow::Start:
        startEmulator(false); // asks for the G2 OS the first time
        break;
    case LiveShow::Nothing:
        break;
    case LiveShow::NoEmulator:
        setStatus("This build of G2-extended has no Emulated G2: the Live panel plays nothing");
        break;
    case LiveShow::OtherSynth:
        if (synth_ != nullptr && synth_->kind() == SynthSync::Kind::G2) {
            const bool hasMidiOut = midiOut_ != nullptr && midiOut_->deviceIdentifier().isNotEmpty();
            setStatus(hasMidiOut
                          ? juce::String("Live view synced to hardware G2 (USB front panel + MIDI output)")
                          : juce::String("Live view synced to hardware G2 via USB: notes play via USB (select Settings > Forward MIDI to Hardware G2 for full velocity/aftertouch/wheels)"));
        } else {
            setStatus("Live view synced to Virtual G2");
        }
        break;
    case LiveShow::OtherInstance:
        setStatus("Another G2-extended in this host runs an Emulated G2: Synth > Emulated G2 starts this "
                  "one too (two at once can drop out)");
        break;
    }
}

void MainView::setLiveMode(bool live)
{
    if (live && !liveAvailable()) {
        setStatus("Live view requires the Emulated G2 or a connected G2 on USB");
        live = false;
    }
    liveMode_ = live;
    (live ? liveButton_ : editButton_).setToggleState(true, juce::dontSendNotification);
    for (juce::Component* c : std::initializer_list<juce::Component*>{&settings_, &browser_, &vaPane_, &divider_, &fxPane_})
        c->setVisible(!live);
    live_.setVisible(live);
    resized();
    if (live) {
        live_.focusKeyboard();
        startForLive();
    }
    menuItemsChanged();
}

AreaView* MainView::areaWithSelection()
{
    if (activeArea_ && activeArea_->hasSelection())
        return activeArea_;
    return va_.hasSelection() ? &va_ : fx_.hasSelection() ? &fx_ : nullptr;
}

void MainView::copySelection(bool cut)
{
    if (auto* a = areaWithSelection()) {
        AreaView::clipboard() = a->copySelection();
        if (cut)
            a->deleteSelected();
        setStatus(juce::String(static_cast<int>(AreaView::clipboard().modules.size())) + " module(s) "
                  + (cut ? "cut" : "copied"));
        menuItemsChanged();
    }
}

void MainView::randomize(bool mutateOnly)
{
    g2::mutate::Scope scope;
    scope.variation = static_cast<std::uint8_t>(doc_.variation());
    if (auto* a = areaWithSelection())
        for (auto index : a->selection())
            scope.modules.emplace_back(a->location(), index);
    const g2::mutate::Settings settings; // the original dialog's defaults
    auto& rng = random_;
    doc_.perform(mutateOnly ? "Mutate" : "Randomize", [&](g2::Patch& p) {
        if (mutateOnly)
            g2::mutate::mutate(p, scope, settings, rng);
        else
            g2::mutate::randomize(p, scope, settings, rng);
    });
    setStatus(juce::String(mutateOnly ? "Mutated " : "Randomized ")
              + (scope.modules.empty() ? "variation " + juce::String(doc_.variation() + 1)
                                       : juce::String(static_cast<int>(scope.modules.size())) + " module(s)")
              + " (modules excluded from mutation, and switches, are kept)");
}

void MainView::showMutator()
{
    if (!mutator_)
        mutator_ = std::make_unique<MutatorWindow>(doc_);
    mutator_->setVisible(true);
    mutator_->toFront(true);
}

void MainView::showParameterPages(bool overview)
{
    if (paramPages_ != nullptr && paramPages_->isVisible() && paramPages_->isActiveWindow()) {
        paramPages_->setVisible(false);
        return;
    }
    if (!paramPages_) {
        paramPages_ = std::make_unique<ParameterPagesWindow>(doc_, synth_);
        paramPages_->onJumpToFocus = [this] {
            if (liveMode_)
                setLiveMode(false);
            showFocus();
            toFront(true);
        };
    }
    paramPages_->open(overview);
}

void MainView::showAdjuster()
{
    if (adjuster_ != nullptr && adjuster_->isVisible() && adjuster_->isActiveWindow()) {
        adjuster_->setVisible(false);
        return;
    }
    if (!adjuster_)
        adjuster_ = std::make_unique<PatchAdjusterWindow>(doc_);
    adjuster_->open();
}

void MainView::showNotesWindow()
{
    if (notesWindow_ != nullptr && notesWindow_->isVisible() && notesWindow_->isActiveWindow()) {
        notesWindow_->closeButtonPressed();
        return;
    }
    if (!notesWindow_)
        notesWindow_ = makePatchNotesWindow(doc_);
    notesWindow_->setVisible(true);
    notesWindow_->toFront(true);
}

void MainView::showModuleHelp(std::optional<std::uint8_t> typeId)
{
    if (!typeId) {
        if (auto* a = areaWithSelection(); a != nullptr && !a->selection().empty()) {
            const auto loc = a == &va_ ? g2::Location::Va : g2::Location::Fx;
            if (const auto* m = doc_.patch().area(loc).find(a->selection().front()))
                typeId = m->type;
        } else if (const auto f = doc_.focus(); f.location != g2::Location::Settings) {
            if (const auto* m = doc_.patch().area(f.location).find(f.module))
                typeId = m->type;
        }
    }
    if (!moduleHelp_)
        moduleHelp_ = std::make_unique<ModuleHelpWindow>();
    if (typeId)
        moduleHelp_->showModule(*typeId);
    moduleHelp_->setVisible(true);
    moduleHelp_->toFront(true);
}

void MainView::showQuickReference()
{
    if (quickRef_ != nullptr && quickRef_->isVisible() && quickRef_->isActiveWindow()) {
        quickRef_->setVisible(false);
        return;
    }
    if (!quickRef_)
        quickRef_ = std::make_unique<QuickReferenceWindow>();
    quickRef_->setVisible(true);
    quickRef_->toFront(true);
}

void MainView::showVariationMenu(int varIndex, juce::Component* target)
{
    // Right-clicking a Variation 1..8 button copies it to another variation or Init (manual p62).
    const auto from = static_cast<std::uint8_t>(varIndex);
    juce::PopupMenu copy;
    for (int v = 0; v < g2::kFileVariations; ++v)
        copy.addItem(10 + v, v < g2::kUserVariations ? "Variation " + juce::String(v + 1) : juce::String("Init"),
                     v != varIndex);
    juce::PopupMenu menu;
    menu.addSectionHeader("Variation " + juce::String(varIndex + 1));
    menu.addSubMenu("Copy Variation " + juce::String(varIndex + 1) + " To", copy);
    menu.addItem(1, "Recall Init into Variation " + juce::String(varIndex + 1));
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(target),
                       [safe = juce::Component::SafePointer<MainView>(this), from](int r) {
                           if (!safe || r <= 0)
                               return;
                           if (r == 1) {
                               safe->doc_.perform("Recall Init",
                                                  [from](g2::Patch& p) { g2::edit::recallVariationInit(p, from); });
                               safe->setStatus("Recalled the Init variation into variation " + juce::String(from + 1));
                           } else if (r >= 10 && r < 10 + g2::kFileVariations) {
                               const auto to = static_cast<std::uint8_t>(r - 10);
                               safe->doc_.perform("Copy variation",
                                                  [from, to](g2::Patch& p) { g2::edit::copyVariation(p, from, to); });
                               safe->setStatus("Copied variation " + juce::String(from + 1) + " to "
                                               + (to < g2::kUserVariations ? "variation " + juce::String(to + 1)
                                                                           : juce::String("the init variation")));
                           }
                       });
}

void MainView::pasteClipboard()
{
    activeArea().paste(AreaView::clipboard());
}

void MainView::setLook(Look look)
{
    if (look == Look::Classic && !Skin::get().classicLoaded()) {
        // The Classic look's graphics come from the user's own copy of Clavia's
        // download: the one already chosen (for the Emulated G2 too), else ask.
        juce::MouseCursor::showWaitCursor(); // the first time, a second or so to extract them
        const auto error = ensureClassicSkin();
        juce::MouseCursor::hideWaitCursor();
        if (error.isNotEmpty()) {
            setStatus(error);
            chooseClaviaDownload("Locate your copy of Clavia's \"Nord Modular G2 OS v1.62 Update.dmg\" (the Classic look "
                                 "is drawn with the original editor's graphics in it)",
                                 [this](const juce::File& f) {
                                     juce::MouseCursor::showWaitCursor();
                                     const auto e = Skin::get().loadClassic(f);
                                     juce::MouseCursor::hideWaitCursor();
                                     if (e.isNotEmpty()) {
                                         setStatus("Classic look: " + e);
                                         return;
                                     }
                                     rememberClassicSkinSource(f);
                                     setStatus("Classic look: the original editor's graphics, from " + f.getFileName());
                                     setLook(Look::Classic);
                                 });
            return;
        }
    }
    setCurrentLook(look);
    for (auto* a : {&va_, &fx_}) {
        a->settingsChanged();
        a->repaint();
    }
    menuItemsChanged();
}

void MainView::setAnimation(bool on)
{
    setCableAnimation(on);
    va_.settingsChanged();
    fx_.settingsChanged();
    menuItemsChanged();
}

// ---- Zoom ----------------------------------------------------------------------

void MainView::slotClicked(int slot)
{
    const auto m = juce::ModifierKeys::getCurrentModifiers();
#if JUCE_MAC
    const bool morph = m.isAltDown();
#else
    const bool morph = m.isCtrlDown();
#endif
    std::string refused;
    switch (slotClick(m.isShiftDown(), morph)) {
    case SlotClick::Focus:
        doc_.setSlot(slot);
        break;
    case SlotClick::ToggleActive:
        doc_.editPerformance([&](g2::file::PerfHeader& h) { refused = g2::edit::toggleSlotEnabled(h, slot); });
        if (const auto* perf = doc_.performance(); perf && perf->header.focusedSlot != doc_.slot())
            doc_.setSlot(perf->header.focusedSlot); // a slot turned on takes the focus, one turned off gives it
        break;
    case SlotClick::ToggleKeyboard:
        doc_.editPerformance([&](g2::file::PerfHeader& h) { refused = g2::edit::toggleSlotKeyboard(h, slot); });
        break;
    }
    if (!refused.empty())
        setStatus(juce::String(refused));
    updateToolbar();
}

void MainView::chooseModuleColour()
{
    juce::PopupMenu colours;
    for (int c : ModulePainter::moduleColourMenuOrder()) {
        juce::PopupMenu::Item item(c == 0 ? juce::String("Default") : juce::String("Colour ") + juce::String(c));
        item.itemID = 1 + c;
        item.colour = ModulePainter::moduleColour(c);
        item.isTicked = moduleColour_ == c;
        colours.addItem(std::move(item));
    }
    colours.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(colourButton_),
                          [safe = juce::Component::SafePointer<MainView>(this)](int r) {
                              if (!safe || r <= 0)
                                  return;
                              safe->moduleColour_ = static_cast<std::uint8_t>(r - 1);
                              safe->colourButton_.setColour(juce::TextButton::buttonColourId, ModulePainter::moduleColour(r - 1));
                              for (auto* area : {&safe->va_, &safe->fx_})
                                  area->setNewModuleColour(safe->moduleColour_);
                              if (auto* a = safe->areaWithSelection())
                                  a->colourSelection(safe->moduleColour_);
                          });
}

void MainView::recallVariationInit()
{
    const auto to = static_cast<std::uint8_t>(doc_.variation());
    doc_.perform("Recall Init", [&](g2::Patch& p) { g2::edit::recallVariationInit(p, to); });
    setStatus("Recalled the Init variation into variation " + juce::String(to + 1));
}

void MainView::zoomToFit()
{
    // G2fresh's own (ZoomFit.h): the largest zoom at which both areas' modules fit their panes, from their tops.
    std::vector<FitArea> areas;
    for (auto [view, port] : {std::pair<AreaView*, juce::Viewport*>{&va_, &vaPort_}, {&fx_, &fxPort_}}) {
        const auto extent = view->contentExtent();
        areas.push_back({extent.x, extent.y, port->getViewWidth(), port->getViewHeight()});
    }
    setZoom(fitZoom(areas, kMinZoom, kMaxZoom, 12));
    vaPort_.setViewPosition(0, 0);
    fxPort_.setViewPosition(0, 0);
}

void MainView::setZoom(float zoom, const AreaView* area, std::optional<juce::Point<int>> anchor, bool remember)
{
    zoom = juce::jlimit(kMinZoom, kMaxZoom, zoom);
    if (std::abs(zoom - 1.0f) < 0.03f)
        zoom = 1.0f; // snap to 100%
    const float old = zoom_;
    // Without a mouse anchor, focus on the module last added or edited.
    const AreaView* focusArea = nullptr;
    std::optional<juce::Point<int>> focus;
    if (!anchor) {
        for (const AreaView* a : {&va_, &fx_})
            if (const auto fp = a->focusPoint(); fp && (!focusArea || a->lastTouchTime() > focusArea->lastTouchTime())) {
                focusArea = a;
                focus = fp;
            }
    }
    struct Pane { juce::Viewport& port; ZoomHolder& holder; const AreaView& view; };
    for (Pane p : {Pane{vaPort_, vaZoom_, va_}, Pane{fxPort_, fxZoom_, fx_}}) {
        const auto viewSize = juce::Point<float>(static_cast<float>(p.port.getViewWidth()), static_cast<float>(p.port.getViewHeight()));
        p.holder.setZoom(zoom);
        const_cast<AreaView&>(p.view).setMinimumSize(juce::roundToInt(viewSize.x / zoom), juce::roundToInt(viewSize.y / zoom));
        if (focus && focusArea == &p.view) {
            // Centre the focused module in its view.
            p.port.setViewPosition((focus->toFloat() * zoom - viewSize * 0.5f).roundToInt());
            continue;
        }
        // Keep the mouse anchor (or the top-left corner) in place.
        juce::Point<float> inView;
        if (anchor && area == &p.view)
            inView = anchor->toFloat() * old - p.port.getViewPosition().toFloat();
        const auto content = (p.port.getViewPosition().toFloat() + inView) / old;
        p.port.setViewPosition((content * zoom - inView).roundToInt());
    }
    zoom_ = zoom;
    zoomReset_.setButtonText(juce::String(juce::roundToInt(zoom * 100.0f)) + "%");
    zoomOut_.setEnabled(zoom > kMinZoom);
    zoomIn_.setEnabled(zoom < kMaxZoom);
    if (remember)
        userSettings().setValue("zoom", static_cast<double>(zoom));
    menuItemsChanged();
}

// ---- Toolbar and layout -------------------------------------------------------------

void MainView::changeListenerCallback(juce::ChangeBroadcaster* source)
{
    updateSynthStatus();
    if (source == synth_) {
        va_.liveLedsChanged();
        fx_.liveLedsChanged();
        settings_.synthChanged(); // the voices the synth plays
        updateLoad();
        menuItemsChanged(); // slot names, connection state
        return;
    }
    updateToolbar();
    menuItemsChanged(); // undo/redo state
}

int MainView::splitTotal() const
{
    return fxPane_.getBottom() - vaPane_.getY();
}

void MainView::splitMoved()
{
    resized();
    const auto pos = static_cast<std::uint16_t>(split_.position);
    if (doc_.patch().header.splitterPos != pos)
        doc_.performLive([pos](g2::Patch& p) { p.header.splitterPos = pos; });
}

void MainView::Divider::paint(juce::Graphics& g)
{
    const auto r = getLocalBounds();
    g.fillAll(juce::Colour(0xff25272b));
    g.setColour(juce::Colour(0xff3a3d44));
    g.drawHorizontalLine(0, 0.0f, static_cast<float>(r.getWidth()));
    g.drawHorizontalLine(r.getBottom() - 1, 0.0f, static_cast<float>(r.getWidth()));
    // The three buttons at the left: the bar up (only the FX Area), down (only the Voice Area), back.
    g.setColour(juce::Colour(0xffa8adb6));
    for (int b = 0; b < 3; ++b) {
        const auto box = juce::Rectangle<float>(static_cast<float>(b * SplitBar::kHeight), 0.0f, SplitBar::kHeight, SplitBar::kHeight).reduced(2.5f);
        juce::Path p;
        if (b == 0)
            p.addTriangle(box.getCentreX(), box.getY(), box.getRight(), box.getBottom(), box.getX(), box.getBottom());
        else if (b == 1)
            p.addTriangle(box.getX(), box.getY(), box.getRight(), box.getY(), box.getCentreX(), box.getBottom());
        else {
            p.addTriangle(box.getCentreX(), box.getY(), box.getRight(), box.getCentreY() - 0.5f, box.getX(), box.getCentreY() - 0.5f);
            p.addTriangle(box.getX(), box.getCentreY() + 0.5f, box.getRight(), box.getCentreY() + 0.5f, box.getCentreX(), box.getBottom());
        }
        g.fillPath(p);
    }
}

void MainView::Divider::mouseMove(const juce::MouseEvent& e)
{
    setMouseCursor(buttonAt(e.x) >= 0 ? juce::MouseCursor::NormalCursor : juce::MouseCursor::UpDownResizeCursor);
}

void MainView::Divider::mouseDown(const juce::MouseEvent& e)
{
    const int total = owner_.splitTotal();
    switch (buttonAt(e.x)) {
    case 0: owner_.split_.toFx(total); break;
    case 1: owner_.split_.toVoice(total); break;
    case 2: owner_.split_.restore(); break;
    default:
        dragging_ = true;
        grab_ = e.y;
        owner_.split_.beginDrag(total);
        return;
    }
    owner_.splitMoved();
}

void MainView::Divider::mouseDrag(const juce::MouseEvent& e)
{
    if (!dragging_)
        return;
    owner_.split_.dragTo(e.getEventRelativeTo(&owner_).y - grab_ - owner_.vaPane_.getY(), owner_.splitTotal());
    owner_.resized();
}

void MainView::Divider::mouseUp(const juce::MouseEvent&)
{
    if (std::exchange(dragging_, false))
        owner_.splitMoved();
}

bool MainView::Divider::abortDrag()
{
    if (!std::exchange(dragging_, false))
        return false;
    owner_.splitMoved();
    return true;
}

void MainView::updateToolbar()
{
    // The split bar where this patch has it (each slot's patch its own).
    if (const int pos = doc_.patch().header.splitterPos; pos != split_.position) {
        split_.position = pos;
        resized();
    }
    // While the Patch Mutator plays an individual in variation 9, no
    // variation button is lit (the original focuses variation 9).
    for (int i = 0; i < variations_.size(); ++i)
        variations_[i]->setToggleState(i == doc_.focusedVariation(), juce::dontSendNotification);
    const auto* perf = doc_.performance();
    for (int i = 0; i < slots_.size(); ++i) {
        auto* b = slots_[i];
        b->setVisible(perf != nullptr);
        if (perf) {
            const auto name = PatchDocument::fromG2Bytes(perf->header.slots[static_cast<std::size_t>(i)].patchName);
            b->setTooltip("Slot " + b->getButtonText() + (name.isNotEmpty() ? ": " + name : juce::String())
                          + ". Click: edit it; Shift-click: on or off; " + juce::String(shortcuts::morphKeyName()) + "-click: on the keyboard or not");
        }
        b->setToggleState(i == doc_.slot(), juce::dontSendNotification);
        // As the original's slot buttons (manual p58): active slots blue, a red line on top of those the keyboard plays.
        const auto& s = perf ? perf->header.slots[static_cast<std::size_t>(i)] : g2::file::SlotSettings{};
        b->setColour(juce::TextButton::buttonColourId, perf && s.enabled ? juce::Colour(0xff2a4466) : juce::Colour(0xff3a3d44));
        keyboardMarks_[i]->setVisible(perf != nullptr && s.keyboard != 0);
    }
    // In a performance: "<performance file>  A:" then the slot's patch name.
    if (perf) {
        const auto f = doc_.file();
        slotPrefix_.setText((f == juce::File() ? juce::String("New performance") : f.getFileNameWithoutExtension()) + "   "
                                + juce::String::charToString(static_cast<juce::juce_wchar>('A' + doc_.slot())) + ":",
                            juce::dontSendNotification);
    }
    slotPrefix_.setVisible(perf != nullptr);
    if (!name_.isBeingEdited())
        name_.setText(doc_.name(), juce::dontSendNotification);
    name_.setTooltip(perf ? "Slot patch name: double-click to rename (up to 16 characters)"
                          : "Patch name: double-click to rename (up to 16 characters). Save uses it as the file name.");
    edited_.setText(doc_.isDirty() ? "(edited)" : "", juce::dontSendNotification);
    // The morph groups, by number and name (the names can be changed on the morph dials).
    for (int g = 0; g < g2::kMorphGroups; ++g) {
        const auto text = "Morph " + juce::String(g + 1) + ": " + juce::String(g2::edit::morphLabel(doc_.patch(), static_cast<std::uint8_t>(g)));
        if (morphGroup_.getNumItems() <= g)
            morphGroup_.addItem(text, g + 1);
        else if (morphGroup_.getItemText(g) != text)
            morphGroup_.changeItemText(g + 1, text);
    }
    morphGroup_.setSelectedId(doc_.focusedMorphGroup() + 1, juce::dontSendNotification);
    if (cableBar_)
        cableBar_->repaint();
    clockBpm_.setVisible(perf != nullptr);
    clockRun_.setVisible(perf != nullptr);
    if (perf != nullptr) {
        clockBpm_.setValue(perf->header.masterClockBpm, juce::dontSendNotification);
        clockRun_.setToggleState(perf->header.masterClockRun != 0, juce::dontSendNotification);
    }
    updateLoad();
    const int voices = doc_.patch().header.voiceCount;
    vaPane_.setText("VOICE AREA",
                    "Polyphonic: the synth runs one copy per voice (" + juce::String(voices)
                        + (voices == 1 ? " voice" : " voices") + " in this patch). Oscillators, filters, envelopes...",
                    "Modules here are duplicated for every voice the patch can play. Send the sound out with an Out "
                    "module (2-Out, 4-Out), or to the FX area with its Fx/Bus setting.");
    resized();
}

void MainView::paint(juce::Graphics& g)
{
    g.fillAll(juce::Colour(0xff2e3035));
}

void MainView::paintOverChildren(juce::Graphics& g)
{
    if (!fileDragOver_)
        return;
    const auto b = getLocalBounds().toFloat();
    g.setColour(juce::Colour(0x283478d4));
    g.fillRect(b);
    g.setColour(juce::Colour(0xff5ea3ff));
    g.drawRect(b.reduced(2.0f), 3.0f);
    const auto pill = getLocalBounds().withSizeKeepingCentre(290, 42).toFloat();
    g.setColour(juce::Colour(0xe81b1e24));
    g.fillRoundedRectangle(pill, 8.0f);
    g.setColour(juce::Colour(0xff5ea3ff));
    g.drawRoundedRectangle(pill.reduced(0.5f), 8.0f, 1.5f);
    g.setColour(juce::Colours::white);
    g.setFont(theme::font(true));
    g.drawText("Drop .pch2 or .prf2 file to open", pill.toNearestInt(), juce::Justification::centred, false);
}

MainView::AreaPane::AreaPane(juce::Viewport& port, juce::Colour marker) : port_(port), marker_(marker)
{
    addAndMakeVisible(port_);
}

void MainView::AreaPane::setText(const juce::String& title, const juce::String& subtitle, const juce::String& tooltip)
{
    title_ = title;
    subtitle_ = subtitle;
    setHelpText(tooltip);
    repaint();
}

void MainView::AreaPane::resized()
{
    port_.setBounds(getLocalBounds().withTrimmedTop(26));
}

void MainView::AreaPane::paint(juce::Graphics& g)
{
    auto bar = getLocalBounds().removeFromTop(26);
    g.setColour(juce::Colour(0xff25272b));
    g.fillRect(bar);
    g.setColour(marker_);
    g.fillRoundedRectangle(bar.removeFromLeft(10).reduced(3, 5).toFloat(), 2.0f);
    g.setColour(juce::Colours::white);
    g.setFont(theme::font(true));
    const int titleWidth = juce::GlyphArrangement::getStringWidthInt(g.getCurrentFont(), title_) + 12;
    g.drawText(title_, bar.removeFromLeft(titleWidth), juce::Justification::centredLeft);
    g.setColour(juce::Colour(0xffa8adb6));
    g.setFont(theme::font());
    g.drawText(subtitle_, bar.reduced(4, 0), juce::Justification::centredLeft, true);
}

void MainView::resized()
{
    auto r = getLocalBounds();
    if (menuBar_)
        menuBar_->setBounds(r.removeFromTop(24));
    // The toolbar: the document's items on the left of the first row, the groups on the right (ToolbarLayout.h), on
    // as many rows as the width needs.
    constexpr int kBarRowHeight = 26, kRowStep = 30;
    const auto top = r.reduced(6, 4).withHeight(kBarRowHeight);
    auto bar = top;
    if (!standalone_) {
        menuButton_.setBounds(bar.removeFromLeft(64));
        bar.removeFromLeft(10);
    }
    auto textWidth = [](const juce::Label& l) {
        return juce::GlyphArrangement::getStringWidthInt(l.getFont(), l.getText()) + 12;
    };
    if (slotPrefix_.isVisible())
        slotPrefix_.setBounds(bar.removeFromLeft(textWidth(slotPrefix_)));
    name_.setBounds(bar.removeFromLeft(std::max(150, textWidth(name_))));
    edited_.setBounds(bar.removeFromLeft(70));
    editButton_.setBounds(bar.removeFromLeft(48));
    liveButton_.setBounds(bar.removeFromLeft(48));
    bar.removeFromLeft(10);
    init1_.setBounds(bar.removeFromLeft(48));
    init2_.setBounds(bar.removeFromLeft(48));

    // Each group's items from left to right: a component and its width, or a space (nullptr).
    using Items = std::vector<std::pair<juce::Component*, int>>;
    std::vector<Items> groups;
    std::vector<ToolbarGroup> sizes;
    auto add = [&](Items items, int gapBefore) {
        int width = 0;
        for (const auto& item : items)
            width += item.second;
        sizes.push_back({width, gapBefore});
        groups.push_back(std::move(items));
    };
    {
        Items v{{&variationLabel_, textWidth(variationLabel_)}};
        for (auto* b : variations_)
            v.push_back({nullptr, 2}), v.push_back({b, 28});
        v.push_back({nullptr, 4});
        v.push_back({&varInit_, 40});
        add(std::move(v), 0);
    }
    add({{&colourButton_, 28}, {nullptr, 2}, {&bucketButton_, 44}}, 16);
    if (cableBar_)
        add({{cableBar_.get(), CableToolbar::kWidth}}, 8);
    add({{&morphGroup_, 150}}, 8);
    add({{&randomizeButton_, 92}, {nullptr, 4}, {&mutatorButton_, 92}}, 4);
    if (doc_.isPerformance()) {
        Items s;
        for (auto* b : slots_)
            s.push_back({nullptr, 2}), s.push_back({b, 28});
        s.push_back({nullptr, 8});
        s.push_back({&clockBpm_, 94});
        s.push_back({nullptr, 3});
        s.push_back({&clockRun_, 42});
        add(std::move(s), 12);
    }
    add({{&zoomOut_, 28}, {&zoomReset_, 54}, {&zoomIn_, 28}}, 12);

    const auto layout = layoutToolbar(top.getWidth(), bar.getX() - top.getX(), sizes);
    for (std::size_t g = 0; g < groups.size(); ++g) {
        auto x = top.getX() + layout.groups[g].x;
        const auto y = top.getY() + layout.groups[g].row * kRowStep;
        for (const auto& [component, width] : groups[g]) {
            if (component != nullptr)
                component->setBounds(x, y, width, kBarRowHeight);
            x += width;
        }
    }
    if (doc_.isPerformance())
        for (int i = 0; i < slots_.size(); ++i)
            keyboardMarks_[i]->setBounds(slots_[i]->getBounds().withHeight(3).reduced(3, 0));
    r.removeFromTop(34 + (layout.rows - 1) * kRowStep);

    {
        auto bottom = r.removeFromBottom(24);
        const int totalW = bottom.getWidth();
        if (loadMeters_)
            loadMeters_->setBounds(bottom.removeFromRight(LoadMeters::kWidth));
        // Reserve at least 35% of the bar for status messages at narrow widths (X-31).
        const int loadW = juce::jmin(400, (totalW * 32) / 100);
        load_.setBounds(bottom.removeFromRight(loadW));
        if (synth_ != nullptr) {
            const int synthW = juce::jmin(340, (totalW * 30) / 100);
            synthStatus_.setBounds(bottom.removeFromRight(synthW));
        }
        status_.setBounds(bottom);
    }
    if (liveMode_) {
        live_.setBounds(r);
        return;
    }
    settings_.setBounds(r.removeFromTop(settings_.preferredHeight(r.getWidth())));
    browser_.setBounds(r.removeFromTop(62));
    vaPane_.setBounds(r.removeFromTop(SplitBar::shown(split_.position, r.getHeight())));
    divider_.setBounds(r.removeFromTop(SplitBar::kHeight));
    fxPane_.setBounds(r);
    for (auto [port, area] : {std::pair{&vaPort_, &va_}, std::pair{&fxPort_, &fx_}})
        area->setMinimumSize(juce::roundToInt(static_cast<float>(port->getWidth()) / zoom_),
                             juce::roundToInt(static_cast<float>(port->getHeight()) / zoom_));
}

// ---- Synth ----------------------------------------------------------------------

void MainView::showSynthSettings()
{
    if (synth_ == nullptr || synthSettings_ != nullptr)
        return;
    synthSettings_ = openSynthSettings(*synth_, this, [safe = juce::Component::SafePointer<MainView>(this)] {
        if (safe)
            safe->synthSettings_.reset();
    });
}

void MainView::showLibrary(PatchLibrary::Tab tab)
{
    // The original's Patch Browser (Tools > Patch Browser, Ctrl-B: CWindowTogglerEx<CBrowser>::Toggle 0x19efbc).
    if (library_ != nullptr && library_->isVisible() && library_->isActiveWindow() && tab == PatchLibrary::Tab::Disk) {
        library_->closeButtonPressed();
        return;
    }
    if (!library_)
        library_ = std::make_unique<PatchLibrary>(LibraryHost{
            doc_, synth_, [this](std::function<void()> then) { confirmDiscard(std::move(then)); },
            [this](const juce::File& f) {
                openFile(f);
                // Once a patch is opened from it, the library closes (it stays open while you audition), after the
                // open has finished.
                if (doc_.file() == f)
                    juce::MessageManager::callAsync([safe = juce::Component::SafePointer<PatchLibrary>(library_.get())] {
                        if (safe != nullptr && safe->isVisible())
                            safe->closeButtonPressed();
                    });
            }});
    library_->open(tab);
}

void MainView::showFlashProblem(const juce::String& text)
{
    // CFlashListView::Idle 0x6e44, CDialogSaveInSynth::Idle 0x3dc80: "[WARN][Flash Problem]%s[OK]", over the window
    // the store came from.
    juce::Component* over = this;
    if (library_ != nullptr && library_->isVisible())
        over = library_.get();
    juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, "Flash Problem", text, "OK", over);
}

void MainView::showFirstRunSetup()
{
    juce::String body = "To hear sound in G2-extended, connect a real Nord Modular G2/G2X over USB "
                        "(Synth > G2 or G2X (USB)), or run the built-in Emulated G2 using your own copy of "
                        "Nord Modular G2 OS v1.62 (Mac updater .dmg) or a .nmg2 firmware image.\n\n"
                        "G2-extended never distributes Clavia firmware: download the free OS v1.62 Mac updater "
                        "from nordkeyboards.com, then click \"Choose G2 OS...\".";
    if (emulator_ != nullptr && emulator_->lastEmulatorError().isNotEmpty())
        body = "Last emulator error:\n" + emulator_->lastEmulatorError() + "\n\n" + body;
    juce::AlertWindow::showYesNoCancelBox(
        juce::MessageBoxIconType::InfoIcon, "Set Up Sound in G2-extended", body,
        "Choose G2 OS...", "Download OS v1.62...", "Later", this,
        juce::ModalCallbackFunction::create([safe = juce::Component::SafePointer<MainView>(this)](int r) {
            if (!safe)
                return;
            if (r == 1)
                safe->startEmulator(true);
            else if (r == 2)
                juce::URL("https://www.nordkeyboards.com/downloads/legacy/nord-modular-g2/").launchInDefaultBrowser();
        }));
}

void MainView::showUserGuide()
{
    const juce::URL guide("https://github.com/sgtbilge/G2-extended/blob/main/docs/USER_GUIDE.md");
    if (guide.launchInDefaultBrowser())
        setStatus("Opened G2-extended User Guide in your browser");
    else
        showQuickReference();
}

void MainView::showAboutDialog()
{
#ifdef JucePlugin_VersionString
    const juce::String ver = JucePlugin_VersionString;
#else
    const juce::String ver = "2.0.2";
#endif
    const juce::String text =
        "G2-extended v" + ver + "\n\n"
        "Native editor, patch browser, and full-machine emulator for the Clavia Nord Modular G2 / G2X.\n\n"
        "Built as a spinoff of upstream G2fresh (r0main-f/G2fresh), with credit to Bruno Verhue's "
        "open-source editor and Gearmulator's ColdFire & DSP56300 cores.\n\n"
        "Not affiliated with Clavia DMI AB. Licensed under AGPL-3.0-or-later.";
    juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::InfoIcon, "About G2-extended", text, "OK", this);
}

} // namespace g2ui
