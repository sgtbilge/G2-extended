#include "PatchAdjusterWindow.h"

#include "Skin.h"
#include "Theme.h"

#include "g2/adjuster.hpp"

#include <algorithm>
#include <cmath>

namespace g2ui {
namespace {

namespace adj = g2::adjuster;

const juce::Colour kBg(0xff1e2025), kSurface(0xff272a32), kBorder(0xff3e434f);
const juce::Colour kInk(0xffe8ebf0), kDim(0xff9aa1ad), kCyan(0xff67c7e8), kAmber(0xffffb347);

} // namespace

class PatchAdjusterPanel : public juce::Component, private juce::ChangeListener {
public:
    explicit PatchAdjusterPanel(PatchDocument& doc) : doc_(doc)
    {
        for (int i = 0; i < adj::kKnobCount; ++i) {
            auto* k = knobs_.add(new MacroKnob(*this, static_cast<adj::Knob>(i)));
            addAndMakeVisible(k);
        }

        info_.setFont(theme::font());
        info_.setColour(juce::Label::textColourId, kDim);
        addAndMakeVisible(info_);

        resetBtn_.setTooltip("Return all 8 knobs to 0 and restore the original values");
        resetBtn_.onClick = [this] { resetAll(); };
        commitBtn_.setTooltip("Keep the current sound and recenter all knobs to 0");
        commitBtn_.onClick = [this] { recapture(); };
        addAndMakeVisible(resetBtn_);
        addAndMakeVisible(commitBtn_);

        doc_.addChangeListener(this);
        recapture();
        setSize(580, 290);
    }

    ~PatchAdjusterPanel() override { doc_.removeChangeListener(this); }

    void onShown()
    {
        if (offsets_.isZero())
            recapture();
        repaint();
    }

    void recapture()
    {
        offsets_ = {};
        base_ = adj::capture(doc_.patch(), static_cast<g2::u8>(doc_.focusedVariation()));
        lastGen_ = doc_.generation();
        lastSlot_ = doc_.slot();
        lastVar_ = doc_.focusedVariation();
        lastModCount_ = doc_.patch().va.modules.size() + doc_.patch().fx.modules.size();
        doc_.endCoalescing();
        updateUi();
    }

    void setOffset(adj::Knob k, int value)
    {
        const int clamped = juce::jlimit(adj::kMinOffset, adj::kMaxOffset, value);
        const auto idx = static_cast<std::size_t>(k);
        if (offsets_.values[idx] == clamped)
            return;
        offsets_.values[idx] = clamped;
        applying_ = true;
        doc_.performCoalesced("patchAdjuster", [this](g2::Patch& p) { adj::apply(p, base_, offsets_); });
        applying_ = false;
        updateUi();
    }

    void resetAll()
    {
        if (offsets_.isZero())
            return;
        offsets_ = {};
        applying_ = true;
        doc_.performCoalesced("patchAdjuster", [this](g2::Patch& p) { adj::apply(p, base_, offsets_); });
        applying_ = false;
        doc_.endCoalescing();
        updateUi();
    }

    void paint(juce::Graphics& g) override
    {
        g.fillAll(kBg);
        g.setColour(kBorder);
        g.drawHorizontalLine(getHeight() - 42, 0.0f, static_cast<float>(getWidth()));
    }

    void resized() override
    {
        auto r = getLocalBounds();
        auto bottom = r.removeFromBottom(42).reduced(12, 8);
        commitBtn_.setBounds(bottom.removeFromRight(84));
        bottom.removeFromRight(6);
        resetBtn_.setBounds(bottom.removeFromRight(88));
        bottom.removeFromRight(8);
        info_.setBounds(bottom);

        auto grid = r.reduced(12, 10);
        constexpr int cols = 4, rows = 2, gap = 8;
        const int cw = (grid.getWidth() - (cols - 1) * gap) / cols;
        const int ch = (grid.getHeight() - (rows - 1) * gap) / rows;
        for (int i = 0; i < adj::kKnobCount; ++i) {
            const int c = i % cols, row = i / cols;
            knobs_[i]->setBounds(grid.getX() + c * (cw + gap), grid.getY() + row * (ch + gap), cw, ch);
        }
    }

    int offsetOf(adj::Knob k) const { return offsets_.values[static_cast<std::size_t>(k)]; }
    int countOf(adj::Knob k) const { return base_.counts[static_cast<std::size_t>(k)]; }

private:
    class MacroKnob : public juce::Component {
    public:
        MacroKnob(PatchAdjusterPanel& owner, adj::Knob knob) : owner_(owner), knob_(knob) {}

        void paint(juce::Graphics& g) override
        {
            const int val = owner_.offsetOf(knob_);
            const int count = owner_.countOf(knob_);
            const bool active = count > 0;
            const auto r = getLocalBounds().toFloat();

            g.setColour(kSurface);
            g.fillRoundedRectangle(r, 6.0f);
            g.setColour(val != 0 ? kAmber.withAlpha(0.75f) : (hovered_ ? kCyan.withAlpha(0.6f) : kBorder));
            g.drawRoundedRectangle(r.reduced(0.5f), 6.0f, val != 0 ? 1.3f : 1.0f);

            auto inner = getLocalBounds().reduced(6, 5);
            g.setColour(active ? kInk : kDim.withAlpha(0.5f));
            g.setFont(theme::font(true));
            g.drawFittedText(adj::knobName(knob_), inner.removeFromTop(17), juce::Justification::centred, 1);

            // Centre reset marker triangle (manual p113: click centre marker to reset to 0).
            const auto bottom = inner.removeFromBottom(16);
            const auto dialArea = inner.toFloat();
            const auto c = dialArea.getCentre();
            const float radius = std::max(16.0f, std::min(dialArea.getWidth(), dialArea.getHeight()) * 0.40f);
            resetRect_ = juce::Rectangle<int>(static_cast<int>(c.x) - 8, static_cast<int>(c.y - radius) - 10, 16, 10);
            {
                juce::Path tri;
                const float ty = c.y - radius - 4.0f;
                tri.addTriangle(c.x - 4.0f, ty - 4.0f, c.x + 4.0f, ty - 4.0f, c.x, ty + 1.0f);
                g.setColour(val != 0 ? kAmber : kDim.withAlpha(0.55f));
                g.fillPath(tri);
            }

            // Track and bipolar arc from 12 o'clock.
            const float start = juce::degreesToRadians(-135.0f);
            const float end = juce::degreesToRadians(135.0f);
            const float norm = static_cast<float>(val) / static_cast<float>(adj::kMaxOffset);
            const float angle = juce::degreesToRadians(135.0f * norm);

            juce::Path track;
            track.addCentredArc(c.x, c.y, radius, radius, 0.0f, start, end, true);
            g.setColour(juce::Colour(0xff3e434e));
            g.strokePath(track, juce::PathStrokeType(3.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

            if (val != 0 && active) {
                juce::Path arc;
                arc.addCentredArc(c.x, c.y, radius, radius, 0.0f, std::min(0.0f, angle), std::max(0.0f, angle), true);
                g.setColour(val > 0 ? kAmber : kCyan);
                g.strokePath(arc, juce::PathStrokeType(3.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            }

            const float knobR = radius * 0.72f;
            g.setColour(active ? juce::Colour(0xff3d424e) : juce::Colour(0xff2c2f37));
            g.fillEllipse(c.x - knobR, c.y - knobR, knobR * 2.0f, knobR * 2.0f);
            g.setColour(hovered_ && active ? kAmber : kBorder);
            g.drawEllipse(c.x - knobR, c.y - knobR, knobR * 2.0f, knobR * 2.0f, 1.2f);
            g.setColour(active ? kInk : kDim.withAlpha(0.4f));
            g.drawLine(c.x + knobR * 0.2f * std::sin(angle), c.y - knobR * 0.2f * std::cos(angle),
                       c.x + knobR * 0.8f * std::sin(angle), c.y - knobR * 0.8f * std::cos(angle), 2.0f);

            g.setFont(theme::font());
            g.setColour(val != 0 ? (val > 0 ? kAmber : kCyan) : kDim.withAlpha(active ? 0.8f : 0.4f));
            const juce::String txt = val != 0
                ? (val > 0 ? "+" : "") + juce::String(val)
                : (count == 1 ? juce::String("1 param") : juce::String(count) + " params");
            g.drawFittedText(txt, bottom, juce::Justification::centred, 1);
        }

        void mouseEnter(const juce::MouseEvent&) override { hovered_ = true; repaint(); }
        void mouseExit(const juce::MouseEvent&) override { hovered_ = false; repaint(); }

        void mouseDown(const juce::MouseEvent& e) override
        {
            if (owner_.countOf(knob_) == 0)
                return;
            if (resetRect_.contains(e.getPosition())) {
                owner_.setOffset(knob_, 0);
                return;
            }
            dragStart_ = owner_.offsetOf(knob_);
            dragging_ = true;
        }

        void mouseDrag(const juce::MouseEvent& e) override
        {
            if (!dragging_)
                return;
            const int scale = e.mods.isShiftDown() ? 6 : 2;
            const int delta = knobControlMode() == KnobControlMode::Horizontal
                ? (e.x - e.getMouseDownX())
                : (e.getMouseDownY() - e.y);
            owner_.setOffset(knob_, dragStart_ + delta / scale);
        }

        void mouseUp(const juce::MouseEvent&) override { dragging_ = false; }
        void mouseDoubleClick(const juce::MouseEvent&) override { owner_.setOffset(knob_, 0); }

    private:
        PatchAdjusterPanel& owner_;
        adj::Knob knob_;
        juce::Rectangle<int> resetRect_;
        bool hovered_ = false;
        bool dragging_ = false;
        int dragStart_ = 0;
    };

    void changeListenerCallback(juce::ChangeBroadcaster*) override
    {
        if (applying_)
            return;
        // Manual p113: switching variation, loading a patch, or adding/removing modules commits and recenters.
        const auto modCount = doc_.patch().va.modules.size() + doc_.patch().fx.modules.size();
        if (doc_.generation() != lastGen_ || doc_.slot() != lastSlot_ || doc_.focusedVariation() != lastVar_
            || modCount != lastModCount_) {
            recapture();
        }
    }

    void updateUi()
    {
        const bool dirty = !offsets_.isZero();
        resetBtn_.setEnabled(dirty);
        commitBtn_.setEnabled(dirty);
        info_.setText(dirty ? "Relative macro offsets active (Variation " + juce::String(doc_.focusedVariation() + 1)
                                  + ") — click Commit to keep & recenter"
                            : "Drag knobs to sculpt " + juce::String(static_cast<int>(base_.entries.size()))
                                  + " parameters across Variation " + juce::String(doc_.focusedVariation() + 1),
                      juce::dontSendNotification);
        for (auto* k : knobs_)
            k->repaint();
    }

    PatchDocument& doc_;
    adj::Baseline base_;
    adj::Offsets offsets_;
    bool applying_ = false;
    int lastGen_ = -1, lastSlot_ = -1, lastVar_ = -1;
    std::size_t lastModCount_ = 0;
    juce::OwnedArray<MacroKnob> knobs_;
    juce::Label info_;
    juce::TextButton resetBtn_{"Reset All"}, commitBtn_{"Commit"};
};

PatchAdjusterWindow::PatchAdjusterWindow(PatchDocument& doc)
    : DocumentWindow("Patch Adjuster", kBg, DocumentWindow::closeButton | DocumentWindow::minimiseButton),
      panel_(std::make_unique<PatchAdjusterPanel>(doc))
{
    setUsingNativeTitleBar(true);
    setContentNonOwned(panel_.get(), true);
    setResizable(true, true);
    setResizeLimits(460, 250, 820, 440);
    centreWithSize(panel_->getWidth(), panel_->getHeight());
}

PatchAdjusterWindow::~PatchAdjusterWindow()
{
    clearContentComponent();
}

void PatchAdjusterWindow::open()
{
    panel_->onShown();
    setVisible(true);
    toFront(true);
}

void PatchAdjusterWindow::closeButtonPressed()
{
    setVisible(false);
}

} // namespace g2ui
