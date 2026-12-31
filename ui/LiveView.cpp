#include "LiveView.h"
#include "LivePanelLayout.h"

#include <algorithm>
#include <cmath>
#include <set>

namespace g2ui {

const char* panelLabel(PanelButton b)
{
    static const char* const names[] = {
        "System (Shift: Dump One)", "Patch (Shift: Dump CC)", "Store (Shift: Store As...)", "Display Mode (Shift: Sub Func.)",
        "Navigator Up", "Navigator Left (Del)", "Navigator Right (Ins)", "Navigator Down (Sort Mode)",
        "Load Patch", "Perf. Mode (Shift: Perf. Transfer)",
        "Slot A", "Slot B", "Slot C", "Slot D",
        "KB Split (Shift: Split Point)",
        "Octave Shift Down", "Octave Shift Up", "KB Hold (Shift: Panic)", "Focus/Copy (Shift: Assign/Paste)", "Shift (Clear)",
        "Button 1", "Button 2", "Button 3", "Button 4", "Button 5", "Button 6", "Button 7", "Button 8",
        "Variation 1", "Variation 2", "Variation 3", "Variation 4", "Variation 5", "Variation 6", "Variation 7",
        "Variation 8", "Morph (Shift: Vari.Init)",
        "Patch Settings (Shift: Global Panel)",
        "Parameter Page A (Osc)", "Parameter Page B (LFO)", "Parameter Page C (Env)", "Parameter Page D (Filter)",
        "Parameter Page E (Effect)",
        "Parameter Column 1", "Parameter Column 2", "Parameter Column 3",
    };
    static_assert(std::size(names) == static_cast<std::size_t>(PanelButton::Count));
    return names[static_cast<std::size_t>(b)];
}

namespace {

// Authentic Nord Modular G2X hardware palette (sampled from production G2X photos):
// Nord Red chassis, deep matte slate-indigo surround & cheek, anodized warm silver-grey plates,
// chartreuse-green backlit 16x2 LCDs, crimson-red LED rings, birch wood Pitch Stick, and stone wheels.
const juce::Colour kBody{0xffc6192b},    // Nord Red chassis
    kBodyLight{0xffd92335},              // top studio highlight on Nord Red
    kBodyDark{0xff9f1120},               // bottom edge shadow on Nord Red
    kNavy{0xff2c2d42},                   // deep slate-indigo panel surround
    kCheek{0xff2e2f44},                  // left-hand controller cheek
    kPanel{0xffa4a8ad},                  // anodized warm silver-grey faceplate
    kInset{0xff8f949a},                  // slightly darker recessed section wells
    kLcdLit{0xffb7dc38}, kLcdOff{0xff697834}, kLcdInk{0xff182206}, kBezel{0xff1c1e22},
    kButton{0xff2b2d32}, kStore{0xffd9382e}, kLedOff{0xff4a2026}, kLedOn{0xffff2234},
    kText{0xff181a1f}, kSubText{0xff1c2d6e}, kKnobRing{0xff222429}, kSegment{0xff3d252a}, kKnobCap{0xff26282e},
    kWood{0xffc8863c}, kStone{0xffb6b4ac}, kGreen{0xff48f038},
    kAmber{0xffe6a94c}, kMint{0xff5ec28f}, kRose{0xffe57a8a}, kFelt{0xff7a0f14};

juce::Rectangle<float> toJuce(const RectF& r) { return {r.x, r.y, r.w, r.h}; }
juce::Point<float> toJuce(const PointF& p) { return {p.x, p.y}; }
juce::Colour toJuce(const RgbaF& c) { return juce::Colour::fromFloatRGBA(c.r, c.g, c.b, c.a); }

void drawButton(juce::Graphics& g, PanelButton id, juce::Rectangle<float> r, PanelButtonStyle style, bool down)
{
    const float corner = (std::min)(r.getWidth(), r.getHeight()) * 0.24f;
    auto face = style == PanelButtonStyle::Red ? kStore : style == PanelButtonStyle::Light ? juce::Colour(0xffc6cacf) : kButton;
    // Recessed bezel shadow
    g.setColour(juce::Colours::black.withAlpha(0.45f));
    g.fillRoundedRectangle(r.expanded(2.5f).translated(0.0f, 1.5f), corner + 1.5f);
    // Tactile top-to-bottom button shading
    const auto topCol = down ? face.darker(0.35f) : face.brighter(0.16f);
    const auto botCol = down ? face.darker(0.45f) : face.darker(0.18f);
    g.setGradientFill(juce::ColourGradient(topCol, r.getTopLeft(), botCol, r.getBottomLeft(), false));
    g.fillRoundedRectangle(r, corner);
    g.setColour(down ? kLedOn.withAlpha(0.8f) : juce::Colours::white.withAlpha(style == PanelButtonStyle::Light ? 0.35f : 0.14f));
    g.drawRoundedRectangle(r.reduced(1.5f), corner, down ? 3.0f : 1.5f);

    // Subtle engraved directional arrows on the four Navigator buttons (matching the real G2X caps)
    if (id == PanelButton::NavUp || id == PanelButton::NavDown || id == PanelButton::NavLeft || id == PanelButton::NavRight) {
        const auto c = r.getCentre();
        const float s = (std::min)(r.getWidth(), r.getHeight()) * 0.22f;
        juce::Path tri;
        if (id == PanelButton::NavUp) {
            tri.addTriangle(c.x, c.y - s, c.x - s * 1.15f, c.y + s * 0.75f, c.x + s * 1.15f, c.y + s * 0.75f);
        } else if (id == PanelButton::NavDown) {
            tri.addTriangle(c.x, c.y + s, c.x - s * 1.15f, c.y - s * 0.75f, c.x + s * 1.15f, c.y - s * 0.75f);
        } else if (id == PanelButton::NavLeft) {
            tri.addTriangle(c.x - s * 1.15f, c.y, c.x + s * 0.85f, c.y - s * 0.95f, c.x + s * 0.85f, c.y + s * 0.95f);
        } else {
            tri.addTriangle(c.x + s * 1.15f, c.y, c.x - s * 0.85f, c.y - s * 0.95f, c.x - s * 0.85f, c.y + s * 0.95f);
        }
        g.setColour(juce::Colours::white.withAlpha(down ? 0.85f : 0.48f));
        g.fillPath(tri);
    }
}

void drawLed(juce::Graphics& g, juce::Point<float> c, float level, float radius)
{
    const float lv = std::clamp(level, 0.0f, 1.0f);
    if (lv > 0.05f) {
        // Warm crimson hardware LED bloom
        g.setColour(kLedOn.withAlpha(0.22f * lv));
        g.fillEllipse(juce::Rectangle<float>(radius * 4.2f, radius * 4.2f).withCentre(c));
        g.setColour(kLedOn.withAlpha(0.45f * lv));
        g.fillEllipse(juce::Rectangle<float>(radius * 2.7f, radius * 2.7f).withCentre(c));
    }
    g.setColour(kLedOff.interpolatedWith(kLedOn, lv));
    g.fillEllipse(juce::Rectangle<float>(radius * 2, radius * 2).withCentre(c));
    if (lv > 0.2f) {
        g.setColour(juce::Colour(0xffffd8dc).withAlpha(0.75f * lv));
        g.fillEllipse(juce::Rectangle<float>(radius * 0.7f, radius * 0.7f).withCentre(c.translated(-radius * 0.25f, -radius * 0.25f)));
    }
    g.setColour(juce::Colours::black.withAlpha(0.55f));
    g.drawEllipse(juce::Rectangle<float>(radius * 2, radius * 2).withCentre(c), (std::max)(1.0f, radius * 0.14f));
}

// A hardware knurled pot or encoder cap with 3D bevel and crisp pointer.
void drawCap(juce::Graphics& g, juce::Point<float> c, float radius, std::optional<float> angle)
{
    auto r = juce::Rectangle<float>(radius * 2, radius * 2).withCentre(c);
    g.setColour(juce::Colours::black.withAlpha(0.48f));
    g.fillEllipse(r.translated(0, radius * 0.12f));
    g.setGradientFill(juce::ColourGradient(kKnobCap.brighter(0.22f), r.getTopLeft(), kKnobCap.darker(0.35f), r.getBottomRight(), false));
    g.fillEllipse(r);
    // Subtle top cap dish
    const auto inner = r.reduced(radius * 0.22f);
    g.setGradientFill(juce::ColourGradient(kKnobCap.darker(0.15f), inner.getTopLeft(), kKnobCap.brighter(0.12f), inner.getBottomRight(), false));
    g.fillEllipse(inner);
    g.setColour(juce::Colours::white.withAlpha(0.16f));
    g.drawEllipse(r.reduced(1.5f), 2.0f);
    if (angle) {
        g.setColour(juce::Colour(0xfff2f4f7));
        g.drawLine({c.getPointOnCircumference(radius * 0.25f, *angle), c.getPointOnCircumference(radius * 0.88f, *angle)}, radius * 0.11f);
    }
}

void drawDisplay(juce::Graphics& g, juce::Rectangle<float> bezel, juce::Rectangle<float> lcd, const PanelDisplay& d, bool lit)
{
    // Recessed dark plastic bezel
    g.setColour(kBezel);
    g.fillRoundedRectangle(bezel, 6.0f);
    g.setColour(juce::Colours::white.withAlpha(0.08f));
    g.drawRoundedRectangle(bezel.reduced(1.5f), 5.0f, 2.0f);
    // Chartreuse-green backlit LCD with warm centre glow
    if (lit) {
        g.setGradientFill(juce::ColourGradient(kLcdLit.brighter(0.14f), lcd.getCentre(),
                                               kLcdLit.darker(0.12f), lcd.getTopLeft(), true));
    } else {
        g.setColour(kLcdOff);
    }
    g.fillRoundedRectangle(lcd, 2.5f);
    // Subtle inner shadow at top of LCD glass
    g.setGradientFill(juce::ColourGradient(juce::Colours::black.withAlpha(0.24f), lcd.getTopLeft(),
                                           juce::Colours::transparentBlack, lcd.getTopLeft().translated(0, lcd.getHeight() * 0.22f), false));
    g.fillRect(lcd.withHeight(lcd.getHeight() * 0.22f));
    if (d.width > 0 && d.height > 0 && d.pixels.size() >= static_cast<std::size_t>(d.width * d.height)) {
        const float px = (std::min)(lcd.getWidth() / static_cast<float>(d.width), lcd.getHeight() / static_cast<float>(d.height));
        const auto origin = lcd.getCentre() - juce::Point<float>(px * static_cast<float>(d.width), px * static_cast<float>(d.height)) / 2;
        g.setColour(kLcdInk);
        for (int y = 0; y < d.height; ++y)
            for (int x = 0; x < d.width; ++x)
                if (d.pixels[static_cast<std::size_t>(y * d.width + x)] != 0)
                    g.fillRect(origin.x + static_cast<float>(x) * px, origin.y + static_cast<float>(y) * px, px * 0.88f, px * 0.88f);
    } else if (d.rows > 0 && d.columns > 0) {
        const float lineH = lcd.getHeight() / static_cast<float>(d.rows);
        juce::Font font(juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), lineH * 0.80f, juce::Font::bold));
        // fit the columns
        const float charW = juce::GlyphArrangement::getStringWidth(font, "M");
        if (charW * static_cast<float>(d.columns) > lcd.getWidth() * 0.94f)
            font = font.withHorizontalScale(lcd.getWidth() * 0.94f / (charW * static_cast<float>(d.columns)));
        g.setFont(font);
        g.setColour(kLcdInk);
        for (int row = 0; row < d.rows && row < static_cast<int>(d.text.size()); ++row)
            g.drawText(juce::String(d.text[static_cast<std::size_t>(row)]),
                       lcd.withY(lcd.getY() + lineH * static_cast<float>(row)).withHeight(lineH).reduced(lcd.getWidth() * 0.03f, 0),
                       juce::Justification::centredLeft, false);
    }
    // Subtle LCD glass sheen
    g.setColour(juce::Colours::white.withAlpha(0.08f));
    g.fillRect(lcd.withHeight(lcd.getHeight() * 0.35f));
}

} // namespace

// ---- Panel ---------------------------------------------------------------------------------------------------

class LiveView::Panel : public juce::Component, public juce::SettableTooltipClient {
public:
    explicit Panel(LiveView& owner) : owner_(owner), layout_(makePanelLayout()) {}

    float masterLevel = 1.0f; // the knob where the host keeps it (EmulatorHost::masterLevel)
    float micLevel = 0.5f;    // the same for Mic Level (EmulatorHost::micLevel)
    bool draggingMaster() const { return dragMaster_; }
    bool draggingMic() const { return dragMic_; }

    void paint(juce::Graphics& g) override
    {
        const auto& s = owner_.snapshot_;
        g.addTransform(toScreen());

        // Transparent outside the indigo surround so LiveView's single continuous Nord Red chassis shines through.
        // Top-left Nord Modular G2X+ silkscreen on the upper red chassis lip (y=0..46):
        g.setColour(juce::Colours::white.withAlpha(0.95f));
        g.setFont(juce::FontOptions(32.0f, juce::Font::bold));
        g.drawText("nord", juce::Rectangle<float>(28.0f, 6.0f, 118.0f, 34.0f), juce::Justification::centredLeft, false);
        g.setColour(juce::Colour(0xff1b1d28));
        g.setFont(juce::FontOptions(26.0f, juce::Font::bold));
        g.drawText("MODULAR G2X+", juce::Rectangle<float>(120.0f, 8.0f, 320.0f, 32.0f), juce::Justification::centredLeft, false);

        // Deep matte slate-indigo control surround
        const auto navy = toJuce(layout_.navyFrame);
        g.setColour(kNavy);
        g.fillRoundedRectangle(navy, 24.0f);
        g.setColour(juce::Colours::black.withAlpha(0.35f));
        g.drawRoundedRectangle(navy, 24.0f, 4.0f);

        // Anodized warm silver-grey control plates (System & Sound, aligned top/bottom with crisp indigo seam)
        const auto lp = toJuce(layout_.leftPlate);
        const auto rp = toJuce(layout_.rightPlate);
        g.setGradientFill(juce::ColourGradient(kPanel.brighter(0.06f), 0.0f, lp.getY(), kPanel.darker(0.06f), 0.0f, lp.getBottom(), false));
        g.fillRoundedRectangle(lp, 20.0f);
        g.fillRoundedRectangle(rp, 20.0f);

        // Subtle recessed section wells
        g.setColour(kInset);
        for (std::size_t i = 0; i < layout_.insetWells.size(); ++i)
            g.fillRoundedRectangle(toJuce(layout_.insetWells[i]), i >= 8 ? 34.0f : 16.0f);

        // Arpeggiator flanking silkscreen lines
        g.setColour(kText);
        g.drawLine(layout_.arpRuleLines[0].x, layout_.arpRuleLines[0].y, layout_.arpRuleLines[1].x, layout_.arpRuleLines[1].y, 2.5f);
        g.drawLine(layout_.arpRuleLines[2].x, layout_.arpRuleLines[2].y, layout_.arpRuleLines[3].x, layout_.arpRuleLines[3].y, 2.5f);

        // Panel silkscreen labels (honoring Left / Centre / Right alignment)
        for (const auto& l : layout_.labels) {
            g.setColour(l.blue ? kSubText : kText);
            g.setFont(juce::FontOptions(l.size, juce::Font::bold));
            const float boxW = 420.0f;
            const float boxH = l.size * 1.35f;
            juce::Rectangle<float> r;
            juce::Justification just = juce::Justification::centred;
            if (l.align == LabelAlign::Left) {
                r = {l.anchor.x, l.anchor.y - boxH * 0.5f, boxW, boxH};
                just = juce::Justification::centredLeft;
            } else if (l.align == LabelAlign::Right) {
                r = {l.anchor.x - boxW, l.anchor.y - boxH * 0.5f, boxW, boxH};
                just = juce::Justification::centredRight;
            } else {
                r = juce::Rectangle<float>(boxW, boxH).withCentre(toJuce(l.anchor));
            }
            g.drawText(l.text, r, just, false);
        }

        // Five 16x2 backlit LCD displays
        for (std::size_t i = 0; i < layout_.lcds.size(); ++i)
            drawDisplay(g, toJuce(layout_.lcds[i].bezel), toJuce(layout_.lcds[i].lcd), s.displays[i], s.live);

        // Eight endless assignable knobs: dark collar + 15-LED ring + cap
        for (int k = 0; k < kPanelKnobs; ++k) {
            const auto& kb = layout_.knobs[static_cast<std::size_t>(k)];
            const auto c = toJuce(kb.center);
            const float ring = kb.ringRadius, cap = kb.capRadius;
            g.setColour(kKnobRing);
            g.fillEllipse(juce::Rectangle<float>(ring * 2, ring * 2).withCentre(c));
            const auto& segs = s.rings[static_cast<std::size_t>(k)];
            const int n = segs.empty() ? 15 : static_cast<int>(segs.size());
            const float barW = n <= 16 ? 11.0f : 8.5f;
            for (int i = 0; i < n; ++i) {
                const float a = juce::degreesToRadians(-150.0f + 300.0f * static_cast<float>(i) / static_cast<float>(n - 1));
                const float level = segs.empty() ? 0.0f : std::clamp(segs[static_cast<std::size_t>(i)], 0.0f, 1.0f);
                if (level > 0.1f) {
                    g.setColour(kLedOn.withAlpha(0.28f * level));
                    g.drawLine({c.getPointOnCircumference(cap * 1.32f, a), c.getPointOnCircumference(ring * 0.90f, a)}, barW * 1.8f);
                }
                g.setColour(kSegment.interpolatedWith(kLedOn, level));
                g.drawLine({c.getPointOnCircumference(cap * 1.34f, a), c.getPointOnCircumference(ring * 0.88f, a)}, barW);
            }
            drawCap(g, c, cap, std::nullopt); // endless: no pointer
        }

        // Master Level, Mic Level, and Rotary Dial
        drawCap(g, toJuce(layout_.masterKnob.center), layout_.masterKnob.capRadius,
                juce::degreesToRadians(-150.0f + 300.0f * masterLevel));
        drawCap(g, toJuce(layout_.micKnob.center), layout_.micKnob.capRadius,
                juce::degreesToRadians(-150.0f + 300.0f * micLevel));
        drawCap(g, toJuce(layout_.dialKnob.center), layout_.dialKnob.capRadius, std::nullopt);

        for (const auto& b : layout_.buttons)
            drawButton(g, b.id, toJuce(b.r), b.style, pressed_ == b.id || held_.count(b.id) > 0 || (keyShift_ && b.id == PanelButton::Shift));
        for (const auto& l : layout_.leds)
            drawLed(g, toJuce(l.c), s.leds[static_cast<std::size_t>(l.id)], l.radius);
    }

    void mouseMove(const juce::MouseEvent& e) override
    {
        const auto p = toPanel(e.position);
        juce::String tip;
        if (const auto* b = buttonAt(p))
            tip = juce::String(panelLabel(b->id))
                + (b->id == PanelButton::Shift ? " - a click holds it for the next button"
                                               : " - Shift key: with Shift; Option-click: hold it down");
        else if (const int k = encoderAt(p); k >= 0)
            tip = k == kPanelDial ? "Rotary dial (drag or scroll)" : "Knob " + juce::String(k + 1) + " (drag or scroll)";
        else if (masterAt(p))
            tip = "Master Level";
        else if (micAt(p))
            tip = owner_.host_ != nullptr && owner_.host_->micInput()
                      ? "Mic Level (drag or scroll): In 1 is the microphone input, through its preamp - right-click for the IN 1 jack"
                      : "Mic Level: In 1 is the IN 1 jack, which this knob does not change - right-click to make In 1 the microphone input";
        else if (hitTestLcd(layout_, {p.x, p.y}) == 0 && owner_.onOpenLibrary)
            tip = "Main display - double-click to open the Patch Library";
        setTooltip(tip);
    }

    void mouseDoubleClick(const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu())
            return;
        const auto p = toPanel(e.position);
        if (hitTestLcd(layout_, {p.x, p.y}) == 0 && owner_.onOpenLibrary)
            owner_.onOpenLibrary();
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        const auto p = toPanel(e.position);
        dragAccum_ = 0;
        lastDragY_ = e.position.y;
        if (const auto* b = buttonAt(p)) {
            auto* h = owner_.host_;
            if (e.mods.isAltDown() || b->id == PanelButton::Shift) {
                if (held_.erase(b->id) > 0) {
                    if (h != nullptr)
                        h->panelButton(b->id, false);
                    stickyShift_ = false;
                } else {
                    held_.insert(b->id);
                    if (h != nullptr)
                        h->panelButton(b->id, true);
                    stickyShift_ = b->id == PanelButton::Shift && !e.mods.isAltDown();
                }
                repaint();
                return;
            }
            if (e.mods.isShiftDown() && held_.count(PanelButton::Shift) == 0) {
                keyShift_ = true;
                if (h != nullptr)
                    h->panelButton(PanelButton::Shift, true);
            }
            pressed_ = b->id;
            if (h != nullptr)
                h->panelButton(b->id, true);
            repaint();
        } else if (micAt(p) && e.mods.isPopupMenu()) {
            auto* h = owner_.host_;
            const bool mic = h != nullptr && h->micInput();
            juce::PopupMenu menu;
            menu.addItem(1, "In 1 is the IN 1 jack (line level)", h != nullptr, !mic);
            menu.addItem(2, "In 1 is the microphone input (XLR), at the Mic Level knob's gain", h != nullptr, mic);
            menu.showMenuAsync(juce::PopupMenu::Options().withMousePosition(),
                               [safe = juce::Component::SafePointer<Panel>(this)](int choice) {
                                   if (safe == nullptr || choice == 0)
                                       return;
                                   if (auto* host = safe->owner_.host_)
                                       host->setMicInput(choice == 2);
                               });
        } else {
            dragEncoder_ = encoderAt(p);
            dragMaster_ = dragEncoder_ < 0 && masterAt(p);
            dragMic_ = dragEncoder_ < 0 && !dragMaster_ && micAt(p);
        }
    }

    void mouseDrag(const juce::MouseEvent& e) override
    {
        const float dy = lastDragY_ - e.position.y;
        lastDragY_ = e.position.y;
        if (dragEncoder_ >= 0) {
            dragAccum_ += dy;
            const int steps = static_cast<int>(dragAccum_ / 5.0f);
            if (steps != 0) {
                dragAccum_ -= static_cast<float>(steps) * 5.0f;
                turn(dragEncoder_, steps);
            }
        } else if (dragMaster_) {
            masterLevel = std::clamp(masterLevel + dy / 150.0f, 0.0f, 1.0f);
            if (auto* h = owner_.host_)
                h->panelAnalog(PanelAnalog::MasterLevel, masterLevel);
            repaint();
        } else if (dragMic_) {
            micLevel = std::clamp(micLevel + dy / 150.0f, 0.0f, 1.0f);
            if (auto* h = owner_.host_)
                h->panelAnalog(PanelAnalog::MicLevel, micLevel);
            repaint();
        }
    }

    void mouseUp(const juce::MouseEvent&) override
    {
        if (pressed_) {
            auto* h = owner_.host_;
            if (h != nullptr)
                h->panelButton(*pressed_, false);
            pressed_.reset();
            if (keyShift_ || stickyShift_) {
                if (h != nullptr)
                    h->panelButton(PanelButton::Shift, false);
                held_.erase(PanelButton::Shift);
                keyShift_ = stickyShift_ = false;
            }
            repaint();
        }
        dragEncoder_ = -1;
        dragMaster_ = dragMic_ = false;
    }

    void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override
    {
        const auto p = toPanel(e.position);
        wheelAccum_ += w.deltaY * (w.isReversed ? -1.0f : 1.0f) * 12.0f;
        const int steps = static_cast<int>(wheelAccum_);
        if (steps == 0)
            return;
        wheelAccum_ -= static_cast<float>(steps);
        if (const int k = encoderAt(p); k >= 0)
            turn(k, steps);
        else if (masterAt(p)) {
            masterLevel = std::clamp(masterLevel + static_cast<float>(steps) / 50.0f, 0.0f, 1.0f);
            if (auto* h = owner_.host_)
                h->panelAnalog(PanelAnalog::MasterLevel, masterLevel);
            repaint();
        } else if (micAt(p)) {
            micLevel = std::clamp(micLevel + static_cast<float>(steps) / 50.0f, 0.0f, 1.0f);
            if (auto* h = owner_.host_)
                h->panelAnalog(PanelAnalog::MicLevel, micLevel);
            repaint();
        }
    }

    float aspect() const { return layout_.width / layout_.height; }

private:
    juce::AffineTransform toScreen() const
    {
        return juce::AffineTransform::scale(static_cast<float>(getWidth()) / layout_.width,
                                            static_cast<float>(getHeight()) / layout_.height);
    }
    juce::Point<float> toPanel(juce::Point<float> p) const { return p.transformedBy(toScreen().inverted()); }

    const PanelButtonSpec* buttonAt(juce::Point<float> p) const
    {
        for (const auto& b : layout_.buttons)
            if (toJuce(b.r).expanded(6.0f).contains(p))
                return &b;
        return nullptr;
    }
    int encoderAt(juce::Point<float> p) const
    {
        for (int k = 0; k < kPanelKnobs; ++k) {
            const auto& kb = layout_.knobs[static_cast<std::size_t>(k)];
            if (p.getDistanceFrom(toJuce(kb.center)) < kb.ringRadius)
                return k;
        }
        if (p.getDistanceFrom(toJuce(layout_.dialKnob.center)) < layout_.dialKnob.ringRadius + 8.0f)
            return kPanelDial;
        return -1;
    }
    bool masterAt(juce::Point<float> p) const { return p.getDistanceFrom(toJuce(layout_.masterKnob.center)) < layout_.masterKnob.capRadius + 8.0f; }
    bool micAt(juce::Point<float> p) const { return p.getDistanceFrom(toJuce(layout_.micKnob.center)) < layout_.micKnob.capRadius + 8.0f; }

    void turn(int encoder, int steps)
    {
        if (auto* h = owner_.host_)
            h->panelEncoder(encoder, steps);
    }

    LiveView& owner_;
    const PanelLayout layout_;
    std::optional<PanelButton> pressed_;
    std::set<PanelButton> held_;
    bool stickyShift_ = false;
    bool keyShift_ = false;
    int dragEncoder_ = -1;
    bool dragMaster_ = false, dragMic_ = false;
    float dragAccum_ = 0, lastDragY_ = 0, wheelAccum_ = 0;
};

// ---- Controllers: the G2X's left cheek -------------------------------------------------------------------------
// As on the G2X: the "Global Modulation Wheel" box with wheels 1 and 2 lying across, the wooden pitch stick (sprung
// to the middle) and the mod wheel standing up; the wheels have green LEDs.

class LiveView::Controllers : public juce::Component, public juce::SettableTooltipClient {
public:
    explicit Controllers(LiveView& owner) : owner_(owner) {}

    void paint(juce::Graphics& g) override
    {
        const auto& s = owner_.snapshot_;
        const auto bounds = getLocalBounds().toFloat().reduced(1.0f);
        g.setColour(kCheek);
        g.fillRoundedRectangle(bounds, 7.0f);
        g.setColour(juce::Colours::black.withAlpha(0.35f));
        g.drawRoundedRectangle(bounds, 7.0f, 1.2f);

        // Global Modulation Wheel silver plate
        const auto box = globalBox();
        g.setGradientFill(juce::ColourGradient(kPanel.brighter(0.05f), box.getTopLeft(),
                                               kPanel.darker(0.08f), box.getBottomLeft(), false));
        g.fillRoundedRectangle(box, 5.0f);
        const float hdrSize = std::clamp(box.getHeight() * 0.145f, 8.0f, 12.5f);
        g.setColour(kText);
        g.setFont(juce::FontOptions(hdrSize, juce::Font::bold));
        g.drawText("Global Modulation Wheel", box.withHeight(box.getHeight() * 0.25f).reduced(4.0f, 0.0f),
                   juce::Justification::centred, false);

        for (int i = 1; i <= 2; ++i) {
            const auto slot = wheelArea(i);
            drawWheel(g, slot, wheels_[static_cast<std::size_t>(i)], false,
                      s.leds[static_cast<std::size_t>(i == 1 ? PanelLed::GlobalWheel1 : PanelLed::GlobalWheel2)]);
            g.setColour(kText);
            g.setFont(juce::FontOptions(std::clamp(slot.getHeight() * 0.85f, 7.5f, 11.0f), juce::Font::bold));
            g.drawText(juce::String(i), juce::Rectangle<float>(box.getX() + 2.0f, slot.getY() - 2.0f,
                                                               slot.getX() - box.getX() - 5.0f, slot.getHeight() + 4.0f),
                       juce::Justification::centredRight, false);
        }

        const float lblH = std::clamp(lower().getHeight() * 0.14f, 10.0f, 15.0f);
        const float lblFont = std::clamp(lblH * 0.82f, 8.0f, 11.5f);
        const float lblY = lower().getBottom() - lblH;

        // Wooden Pitch Stick in recessed dark slot
        const auto stick = stickArea();
        g.setColour(kBezel);
        g.fillRoundedRectangle(stick.expanded(3.0f), 3.0f);
        const float w = stick.getWidth() * 0.44f;
        const auto block = juce::Rectangle<float>(w, stick.getHeight())
                               .withCentre({stick.getCentreX() + pitch_ * (stick.getWidth() - w) * 0.5f, stick.getCentreY()});
        g.setGradientFill(juce::ColourGradient(kWood.brighter(0.35f), block.getTopLeft(), kWood.darker(0.22f), block.getBottomLeft(), false));
        g.fillRoundedRectangle(block, 3.0f);
        g.setColour(juce::Colours::white.withAlpha(0.22f));
        g.drawRoundedRectangle(block.reduced(0.5f), 2.5f, 0.8f);
        g.setColour(juce::Colours::white.withAlpha(0.85f));
        g.setFont(juce::FontOptions(lblFont, juce::Font::bold));
        g.drawText("Pitch Stick", juce::Rectangle<float>(lower().getX(), lblY, lower().getWidth() * 0.60f, lblH),
                   juce::Justification::centred, false);

        // Standing stone Mod Wheel + aligned label
        const auto mod = wheelArea(0);
        drawWheel(g, mod, wheels_[0], true, s.leds[static_cast<std::size_t>(PanelLed::ModWheel)]);
        g.setColour(juce::Colours::white.withAlpha(0.85f));
        g.setFont(juce::FontOptions(lblFont, juce::Font::bold));
        g.drawText("Mod Wheel", juce::Rectangle<float>(lower().getX() + lower().getWidth() * 0.58f, lblY,
                                                       lower().getWidth() * 0.42f, lblH),
                   juce::Justification::centred, false);
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        dragging_ = -2;
        if (stickArea().expanded(6).contains(e.position))
            dragging_ = -1;
        for (int i = 0; i < 3; ++i)
            if (wheelArea(i).expanded(4).contains(e.position))
                dragging_ = i;
        mouseDrag(e);
    }

    void mouseDrag(const juce::MouseEvent& e) override
    {
        if (dragging_ == -1) {
            const auto s = stickArea();
            setPitch(std::clamp((e.position.x - s.getCentreX()) / (s.getWidth() / 2), -1.0f, 1.0f));
        } else if (dragging_ == 0) {
            const auto s = wheelArea(0);
            setWheel(0, std::clamp((s.getBottom() - e.position.y) / s.getHeight(), 0.0f, 1.0f));
        } else if (dragging_ > 0) {
            const auto s = wheelArea(dragging_);
            setWheel(dragging_, std::clamp((e.position.x - s.getX()) / s.getWidth(), 0.0f, 1.0f));
        }
    }

    void mouseUp(const juce::MouseEvent&) override
    {
        if (dragging_ == -1)
            setPitch(0.0f);
        dragging_ = -2;
    }

    void mouseMove(const juce::MouseEvent& e) override
    {
        juce::String tip;
        if (stickArea().expanded(6).contains(e.position))
            tip = "Pitch Stick";
        else if (wheelArea(0).expanded(4).contains(e.position))
            tip = "Mod Wheel";
        else if (wheelArea(1).expanded(4).contains(e.position))
            tip = "Global Modulation Wheel 1 (Morph group 5)";
        else if (wheelArea(2).expanded(4).contains(e.position))
            tip = "Global Modulation Wheel 2 (Morph group 8)";
        setTooltip(tip);
    }

    void syncPanelControllers(float pitchStick01, float mod, float gw1, float gw2)
    {
        bool changed = false;
        const float p01 = std::clamp(pitchStick01, 0.0f, 1.0f);
        if (std::abs(p01 - lastHostPitch_) > 1e-4f) {
            lastHostPitch_ = p01;
            if (dragging_ != -1) {
                pitch_ = p01 * 2.0f - 1.0f;
                changed = true;
            }
        }
        const float vals[3] = {std::clamp(mod, 0.0f, 1.0f), std::clamp(gw1, 0.0f, 1.0f), std::clamp(gw2, 0.0f, 1.0f)};
        for (int i = 0; i < 3; ++i) {
            if (dragging_ != i && std::abs(wheels_[static_cast<std::size_t>(i)] - vals[i]) > 1e-4f) {
                wheels_[static_cast<std::size_t>(i)] = vals[i];
                changed = true;
            }
        }
        if (changed)
            repaint();
    }

    void syncExternalMidi(const LiveMidiSnapshot& s)
    {
        bool changed = false;
        if (dragging_ != -1 && s.pitchBendGen != lastPitchGen_) {
            lastPitchGen_ = s.pitchBendGen;
            pitch_ = std::clamp(s.pitchBend, -1.0f, 1.0f);
            changed = true;
        }
        if (dragging_ != 0 && s.modWheelGen != lastModGen_) {
            lastModGen_ = s.modWheelGen;
            wheels_[0] = std::clamp(s.modWheel, 0.0f, 1.0f);
            changed = true;
        }
        if (changed)
            repaint();
    }

private:
    juce::Rectangle<float> globalBox() const
    {
        auto r = getLocalBounds().toFloat().reduced(7.0f);
        return r.removeFromTop(r.getHeight() * 0.43f);
    }
    juce::Rectangle<float> lower() const
    {
        auto r = getLocalBounds().toFloat().reduced(7.0f);
        r.removeFromTop(r.getHeight() * 0.43f + 6.0f);
        return r;
    }
    juce::Rectangle<float> stickArea() const
    {
        auto l = lower();
        const float lblH = std::clamp(l.getHeight() * 0.14f, 10.0f, 15.0f);
        l.removeFromBottom(lblH + 3.0f);
        auto left = l.removeFromLeft(l.getWidth() * 0.60f);
        return left.withSizeKeepingCentre(left.getWidth() * 0.80f, std::clamp(left.getHeight() * 0.22f, 10.0f, 20.0f));
    }
    // 0 the mod wheel (standing), 1-2 the global wheels (lying across)
    juce::Rectangle<float> wheelArea(int i) const
    {
        if (i == 0) {
            auto l = lower();
            const float lblH = std::clamp(l.getHeight() * 0.14f, 10.0f, 15.0f);
            l.removeFromBottom(lblH + 4.0f);
            auto right = l.removeFromRight(l.getWidth() * 0.40f);
            return right.withSizeKeepingCentre(std::clamp(right.getWidth() * 0.34f, 10.0f, 20.0f), right.getHeight() * 0.88f);
        }
        auto b = globalBox();
        b.removeFromTop(b.getHeight() * 0.27f);
        b.removeFromLeft(18.0f);
        b.removeFromRight(8.0f);
        const float rowH = b.getHeight() * 0.5f;
        auto row = b.withY(b.getY() + rowH * static_cast<float>(i - 1)).withHeight(rowH);
        return row.withSizeKeepingCentre(row.getWidth() * 0.94f, std::clamp(rowH * 0.48f, 8.0f, 16.0f));
    }

    static void drawWheel(juce::Graphics& g, juce::Rectangle<float> slot, float value, bool standing, float led)
    {
        g.setColour(kBezel);
        g.fillRoundedRectangle(slot.expanded(2.5f), 4.0f);

        // Molded stone / cement cylindrical roller with curved end-to-end shading & rolling mineral grain
        const float rad = (std::min)(slot.getWidth(), slot.getHeight()) * 0.5f;
        juce::Path clip;
        clip.addRoundedRectangle(slot, rad);
        {
            juce::Graphics::ScopedSaveState ss(g);
            g.reduceClipRegion(clip);

            juce::ColourGradient cyl(kStone.darker(0.32f),
                                     standing ? slot.getTopLeft() : slot.getTopLeft(),
                                     kStone.darker(0.35f),
                                     standing ? slot.getBottomLeft() : slot.getTopRight(),
                                     false);
            cyl.addColour(0.22, kStone.brighter(0.08f));
            cyl.addColour(0.50, kStone.brighter(0.22f));
            cyl.addColour(0.78, kStone.brighter(0.04f));
            g.setGradientFill(cyl);
            g.fillRect(slot);

            // Subtle deterministic mineral speckles that roll slightly with wheel rotation
            for (int s = 0; s < 28; ++s) {
                const float sf = static_cast<float>(s);
                const float u = std::fabs(std::fmod(std::sin(sf * 12.9898f) * 43758.5453f, 1.0f));
                const float v = std::fabs(std::fmod(std::sin(sf * 78.233f + 1.7f) * 24634.6345f, 1.0f));
                const float travel = standing ? std::fmod(v + (1.0f - value) * 0.45f, 1.0f)
                                              : std::fmod(u + value * 0.45f, 1.0f);
                const float sx = standing ? (slot.getX() + u * slot.getWidth())
                                          : (slot.getX() + travel * slot.getWidth());
                const float sy = standing ? (slot.getY() + travel * slot.getHeight())
                                          : (slot.getY() + v * slot.getHeight());
                g.setColour(s % 3 == 0 ? juce::Colours::white.withAlpha(0.18f) : juce::Colours::black.withAlpha(0.20f));
                g.fillEllipse(sx, sy, 1.5f, 1.5f);
            }
            g.setColour(juce::Colours::white.withAlpha(0.16f));
            g.drawRoundedRectangle(slot.reduced(0.5f), rad, 0.9f);
        }

        // Embedded green LED travels WITH the wheel's rotation position (inset cleanly from slot ends)
        const float margin = (std::min)(slot.getWidth(), slot.getHeight()) * 0.62f;
        const juce::Point<float> ledPos = standing
            ? juce::Point<float>(slot.getCentreX(), slot.getBottom() - margin - value * (std::max)(1.0f, slot.getHeight() - 2.0f * margin))
            : juce::Point<float>(slot.getX() + margin + value * (std::max)(1.0f, slot.getWidth() - 2.0f * margin), slot.getCentreY());

        // Subtle thumb groove passing through the embedded LED
        g.setColour(juce::Colours::black.withAlpha(0.26f));
        if (standing)
            g.drawLine(slot.getX() + 2.0f, ledPos.y, slot.getRight() - 2.0f, ledPos.y, 1.5f);
        else
            g.drawLine(ledPos.x, slot.getY() + 2.0f, ledPos.x, slot.getBottom() - 2.0f, 1.5f);

        const float lv = std::clamp(led, 0.0f, 1.0f);
        const float d = (std::min)(slot.getWidth(), slot.getHeight()) * 0.42f;
        // Dark socket ring embedded in the stone
        g.setColour(juce::Colours::black.withAlpha(0.65f));
        g.fillEllipse(juce::Rectangle<float>(d * 1.24f, d * 1.24f).withCentre(ledPos));
        if (lv > 0.05f) {
            g.setColour(kGreen.withAlpha(0.32f * lv));
            g.fillEllipse(juce::Rectangle<float>(d * 2.4f, d * 2.4f).withCentre(ledPos));
        }
        g.setColour(juce::Colour(0xff285c24).interpolatedWith(kGreen, lv));
        g.fillEllipse(juce::Rectangle<float>(d, d).withCentre(ledPos));
        if (lv > 0.15f) {
            g.setColour(juce::Colours::white.withAlpha(0.6f * lv));
            g.fillEllipse(juce::Rectangle<float>(d * 0.34f, d * 0.34f).withCentre(ledPos.translated(-d * 0.14f, -d * 0.14f)));
        }
    }

    void setPitch(float v)
    {
        pitch_ = v;
        if (owner_.snapshot_.live && owner_.host_ != nullptr) {
            owner_.host_->panelAnalog(PanelAnalog::PitchStick, (v + 1) / 2);
        } else {
            const int bend = std::clamp(static_cast<int>(8192 + v * 8191), 0, 16383);
            owner_.midi({0xE0, static_cast<std::uint8_t>(bend & 0x7f), static_cast<std::uint8_t>(bend >> 7)});
        }
        repaint();
    }

    void setWheel(int i, float v)
    {
        wheels_[static_cast<std::size_t>(i)] = v;
        if (owner_.snapshot_.live && owner_.host_ != nullptr)
            owner_.host_->panelAnalog(i == 0 ? PanelAnalog::ModWheel : i == 1 ? PanelAnalog::GlobalWheel1 : PanelAnalog::GlobalWheel2, v);
        else if (i == 0)
            owner_.midi({0xB0, 1, static_cast<std::uint8_t>(std::lround(v * 127))});
        repaint();
    }

    LiveView& owner_;
    float pitch_ = 0.0f;
    float lastHostPitch_ = 0.5f;
    std::array<float, 3> wheels_{0.5f, 0.5f, 0.5f}; // default center position, non-sprung
    int dragging_ = -2;
    std::uint64_t lastPitchGen_ = 0;
    std::uint64_t lastModGen_ = 0;
};

// ---- Keyboard: 61 keys, C1-C6 ----------------------------------------------------------------------------------

class LiveView::Keyboard : public juce::MidiKeyboardComponent {
public:
    explicit Keyboard(juce::MidiKeyboardState& state) : MidiKeyboardComponent(state, horizontalKeyboard)
    {
        setAvailableRange(36, 96);
        setScrollButtonsVisible(false);
        setMidiChannel(1);
        setVelocity(0.8f, true); // velocity from where the key is hit
        setKeyPressBaseOctave(octave_);
        setOctaveForMiddleC(4);
        setBlackNoteLengthProportion(0.62f);
        setWantsKeyboardFocus(true);
    }

    void setMidiState(const LiveMidiSnapshot& s)
    {
        midi_ = s;
        repaint();
    }

    bool keyPressed(const juce::KeyPress& key) override
    {
        if (!key.getModifiers().isAnyModifierKeyDown() && (key.getTextCharacter() == 'z' || key.getTextCharacter() == 'x')) {
            octave_ = std::clamp(octave_ + (key.getTextCharacter() == 'x' ? 1 : -1), 3, 7);
            setKeyPressBaseOctave(octave_);
            return true;
        }
        return MidiKeyboardComponent::keyPressed(key);
    }

    void paint(juce::Graphics& g) override
    {
        MidiKeyboardComponent::paint(g);

        // Red Fatar felt strip along the top edge of the keybed (matching both G2X hardware and EigenGoom)
        g.setColour(kFelt);
        g.fillRect(0.0f, 0.0f, static_cast<float>(getWidth()), 2.5f);

        // Out-of-range active note edge chevrons when an external controller plays below C1 (36) or above C6 (96)
        const float badgeH = std::clamp(static_cast<float>(getHeight()) * 0.22f, 16.0f, 24.0f);
        const float badgeY = (static_cast<float>(getHeight()) - badgeH) * 0.5f;
        auto drawEdgeBadge = [&](bool rightSide) {
            const float bw = 18.0f;
            const float bx = rightSide ? static_cast<float>(getWidth()) - bw - 3.0f : 3.0f;
            const juce::Rectangle<float> r(bx, badgeY, bw, badgeH);
            g.setColour(juce::Colour(0xd80c0d11));
            g.fillRoundedRectangle(r, 4.0f);
            g.setColour(kAmber.withAlpha(0.9f));
            g.drawRoundedRectangle(r, 4.0f, 1.0f);
            const auto c = r.getCentre();
            juce::Path arrow;
            const float s = 4.0f;
            if (rightSide)
                arrow.addTriangle(c.x + s, c.y, c.x - s * 0.8f, c.y - s, c.x - s * 0.8f, c.y + s);
            else
                arrow.addTriangle(c.x - s, c.y, c.x + s * 0.8f, c.y - s, c.x + s * 0.8f, c.y + s);
            g.fillPath(arrow);
        };
        if (midi_.activeBelow(36))
            drawEdgeBadge(false);
        if (midi_.activeAbove(96))
            drawEdgeBadge(true);
    }

    void drawWhiteNote(int midiNoteNumber, juce::Graphics& g, juce::Rectangle<float> area, bool isDown, bool isOver,
                       juce::Colour, juce::Colour) override
    {
        const LiveKeyState ks = (midiNoteNumber >= 0 && midiNoteNumber < 128)
                                    ? midi_.keys[static_cast<std::size_t>(midiNoteNumber)]
                                    : LiveKeyState{};
        const bool held = ks.held || isDown;
        const bool sustained = !held && ks.sustained;
        const bool active = held || sustained;
        const float vel = (ks.held || ks.sustained) ? ks.velocity : (isDown ? 0.8f : 0.0f);
        const float pressure = active ? midi_.effectivePressure(midiNoteNumber) : 0.0f;
        const bool isPoly = active && midi_.isPolyPressureOn(midiNoteNumber);

        auto key = area.reduced(0.6f, 0.0f);
        const auto topC = held ? juce::Colour(0xffefeae2) : juce::Colour(0xfffaf8f3);
        const auto botC = held ? juce::Colour(0xffe6dfd4) : juce::Colour(0xffe9e5dc);
        g.setGradientFill(juce::ColourGradient(topC, key.getTopLeft(), botC, key.getBottomLeft(), false));
        g.fillRoundedRectangle(key.withTrimmedTop(-6.0f), 3.0f);

        // Shadow cast by the red chassis overhang at top of keybed
        g.setGradientFill(juce::ColourGradient(juce::Colours::black.withAlpha(held ? 0.28f : 0.18f), key.getTopLeft(),
                                               juce::Colours::transparentBlack, key.getTopLeft().translated(0, 11.0f), false));
        g.fillRect(key.withHeight(11.0f));

        const bool isCKey = (midiNoteNumber % 12 == 0);
        const float labelH = std::clamp(key.getWidth() * 0.42f, 7.0f, 10.0f);

        // Warm amber velocity fill + dedicated unoccluded front-face PolyAT / Channel-AT pressure meter
        if (active) {
            const auto fill = computeKeyFill(false, held, sustained, vel, pressure);
            const float fillH = (std::max)(4.0f, key.getHeight() * fill.heightFraction);
            const juce::Rectangle<float> fillRect(key.getX(), key.getBottom() - fillH, key.getWidth(), fillH);
            g.setGradientFill(juce::ColourGradient(toJuce(fill.top), fillRect.getTopLeft(),
                                                   toJuce(fill.bottom), fillRect.getBottomLeft(), false));
            g.fillRoundedRectangle(fillRect, 2.5f);

            const auto ps = computeKeyPressure(false, held, sustained, pressure, isPoly);
            if (ps.visible) {
                // Full-key pressure tint + luminous border halo so held keys glow vividly under finger pressure
                const float stemH = key.getHeight() * ps.fillFraction;
                const juce::Rectangle<float> stemRect(key.getX(), key.getBottom() - stemH, key.getWidth(), stemH);
                g.setColour(toJuce(ps.rimGlow).withAlpha(ps.rimGlow.a * 0.36f));
                g.fillRoundedRectangle(stemRect, 2.2f);
                g.setColour(toJuce(ps.rimGlow));
                g.drawRoundedRectangle(key.reduced(0.8f, 1.0f), 2.5f, 1.6f);

                // Dedicated 0..100% pressure bar in the unoccluded lower 38% white-key front (below the black keys!)
                const float frontTop = key.getY() + key.getHeight() * 0.635f;
                const float frontBot = key.getBottom() - (isCKey ? (labelH + 5.5f) : 4.5f);
                const float troughH = frontBot - frontTop;
                const float padX = std::clamp(key.getWidth() * 0.14f, 2.0f, 4.0f);
                if (troughH >= 8.0f && key.getWidth() > 2.0f * padX + 3.0f) {
                    const juce::Rectangle<float> trough(key.getX() + padX, frontTop, key.getWidth() - 2.0f * padX, troughH);
                    g.setColour(juce::Colour(0xc810161e));
                    g.fillRoundedRectangle(trough, 2.5f);
                    g.setColour(juce::Colours::white.withAlpha(0.22f));
                    g.drawRoundedRectangle(trough.reduced(0.4f), 2.5f, 0.8f);

                    const auto inner = trough.reduced(1.2f, 1.2f);
                    const float barH = (std::max)(2.5f, inner.getHeight() * ps.fillFraction);
                    const juce::Rectangle<float> barRect(inner.getX(), inner.getBottom() - barH, inner.getWidth(), barH);
                    g.setGradientFill(juce::ColourGradient(toJuce(ps.barTop), barRect.getTopLeft(),
                                                           toJuce(ps.barBottom), barRect.getBottomLeft(), false));
                    g.fillRoundedRectangle(barRect, 1.8f);
                    // White-hot meniscus cap at the exact live pressure level
                    g.setColour(toJuce(ps.crest));
                    g.fillRect(barRect.getX(), barRect.getY(), barRect.getWidth(), (std::min)(2.0f, barH));
                }
            }
            if (sustained) {
                const float dot = (std::min)(5.0f, key.getWidth() * 0.28f);
                const float dotY = key.getY() + key.getHeight() * 0.56f;
                g.setColour(kMint.withAlpha(0.95f));
                g.fillEllipse(juce::Rectangle<float>(dot, dot).withCentre({key.getCentreX(), dotY}));
            }
        } else if (isOver) {
            g.setColour(kBody.withAlpha(0.06f));
            g.fillRect(key);
        }

        // Crisp key divider & bottom ivory bevel
        g.setColour(juce::Colours::black.withAlpha(0.32f));
        g.drawLine(area.getRight() - 0.5f, area.getY(), area.getRight() - 0.5f, area.getBottom(), 1.0f);
        g.setColour(juce::Colours::black.withAlpha(0.18f));
        g.fillRect(key.withTop(key.getBottom() - 2.5f));

        // Subtle octave C labels (C1-C6) at bottom of white C keys
        if (isCKey) {
            g.setColour(kText.withAlpha(active ? 0.90f : 0.55f));
            g.setFont(juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), labelH, juce::Font::bold));
            g.drawText("C" + juce::String(midiNoteNumber / 12 - 1),
                       juce::Rectangle<float>(key.getX(), key.getBottom() - labelH - 3.5f, key.getWidth(), labelH + 1.0f),
                       juce::Justification::centred, false);
        }
    }

    void drawBlackNote(int midiNoteNumber, juce::Graphics& g, juce::Rectangle<float> area, bool isDown, bool isOver,
                       juce::Colour) override
    {
        const LiveKeyState ks = (midiNoteNumber >= 0 && midiNoteNumber < 128)
                                    ? midi_.keys[static_cast<std::size_t>(midiNoteNumber)]
                                    : LiveKeyState{};
        const bool held = ks.held || isDown;
        const bool sustained = !held && ks.sustained;
        const bool active = held || sustained;
        const float vel = (ks.held || ks.sustained) ? ks.velocity : (isDown ? 0.8f : 0.0f);
        const float pressure = active ? midi_.effectivePressure(midiNoteNumber) : 0.0f;
        const bool isPoly = active && midi_.isPolyPressureOn(midiNoteNumber);

        g.setColour(juce::Colours::black.withAlpha(0.42f));
        g.fillRoundedRectangle(area.translated(1.5f, 2.5f), 2.5f);
        g.setGradientFill(juce::ColourGradient(held ? juce::Colour(0xff232428) : juce::Colour(0xff2a2b30), area.getTopLeft(),
                                               juce::Colour(0xff0b0c0e), area.getBottomLeft(), false));
        g.fillRoundedRectangle(area, 2.5f);
        const auto ps = active ? computeKeyPressure(true, held, sustained, pressure, isPoly) : KeyPressureStyle{};
        if (!active) {
            // Glossy Fatar black-key top facet
            const auto facet = area.reduced(area.getWidth() * 0.16f, 0.0f)
                                   .withTrimmedBottom(area.getHeight() * 0.11f)
                                   .withHeight(area.getHeight() * 0.84f);
            g.setGradientFill(juce::ColourGradient(juce::Colours::white.withAlpha(isOver ? 0.26f : 0.18f), facet.getTopLeft(),
                                                   juce::Colours::white.withAlpha(0.03f), facet.getBottomLeft(), false));
            g.fillRoundedRectangle(facet, 1.5f);
        } else {
            const auto fill = computeKeyFill(true, held, sustained, vel, pressure);
            const float fillH = (std::max)(4.0f, area.getHeight() * fill.heightFraction);
            const juce::Rectangle<float> fillRect(area.getX(), area.getBottom() - fillH, area.getWidth(), fillH);
            g.setGradientFill(juce::ColourGradient(toJuce(fill.top), fillRect.getTopLeft(),
                                                   toJuce(fill.bottom), fillRect.getBottomLeft(), false));
            g.fillRoundedRectangle(fillRect, 2.2f);
            if (ps.visible) {
                // Full-height unoccluded LED pressure meter inset inside the black key face
                const auto trough = area.reduced(std::clamp(area.getWidth() * 0.16f, 1.8f, 3.0f), 3.5f);
                g.setColour(juce::Colour(0xd4080c12));
                g.fillRoundedRectangle(trough, 2.0f);
                const auto inner = trough.reduced(1.0f, 1.0f);
                const float barH = (std::max)(2.5f, inner.getHeight() * ps.fillFraction);
                const juce::Rectangle<float> barRect(inner.getX(), inner.getBottom() - barH, inner.getWidth(), barH);
                g.setGradientFill(juce::ColourGradient(toJuce(ps.barTop), barRect.getTopLeft(),
                                                       toJuce(ps.barBottom), barRect.getBottomLeft(), false));
                g.fillRoundedRectangle(barRect, 1.5f);
                g.setColour(toJuce(ps.crest));
                g.fillRect(barRect.getX(), barRect.getY(), barRect.getWidth(), (std::min)(2.0f, barH));
            }
            if (sustained) {
                const float dot = (std::min)(4.5f, area.getWidth() * 0.34f);
                g.setColour(kMint.withAlpha(0.95f));
                g.fillEllipse(juce::Rectangle<float>(dot, dot).withCentre({area.getCentreX(), area.getY() + 6.0f}));
            }
        }
        g.setColour(ps.visible ? toJuce(ps.rimGlow) : juce::Colours::white.withAlpha(active ? 0.45f : 0.14f));
        g.drawRoundedRectangle(area.reduced(0.4f), 2.5f, ps.visible ? 1.4f : 0.8f);
    }

private:
    int octave_ = 5; // A on the computer keyboard plays C4 (middle C)
    LiveMidiSnapshot midi_;
};

// ---- LiveView ----------------------------------------------------------------------------------------------------

LiveView::LiveView(EmulatorHost* host) : host_(host)
{
    panel_ = std::make_unique<Panel>(*this);
    controllers_ = std::make_unique<Controllers>(*this);
    keyboard_ = std::make_unique<Keyboard>(keyState_);
    addAndMakeVisible(*panel_);
    addAndMakeVisible(*controllers_);
    addAndMakeVisible(*keyboard_);
    setTitle("G2X Live Front Panel");
    setDescription("Playable Nord Modular G2X front panel, wheels, pitch stick, and 61-key keyboard");
    setAccessible(true);
    keyState_.addListener(this);
    if (host_ != nullptr)
        timerCallback();
    startTimerHz(60);
}

LiveView::~LiveView()
{
    keyState_.removeListener(this);
}

void LiveView::setHost(EmulatorHost* host)
{
    host_ = host;
    timerCallback();
}

void LiveView::focusKeyboard()
{
    if (isShowing())
        keyboard_->grabKeyboardFocus();
}

void LiveView::visibilityChanged()
{
    if (isVisible())
        startTimerHz(60);
    else
        stopTimer();
}

void LiveView::paint(juce::Graphics& g)
{
    g.fillAll(juce::Colour(0xff16181c));

    const auto deck = layoutLiveDeck(static_cast<float>(getWidth()), static_cast<float>(getHeight()), panel_->aspect());
    const auto full = toJuce(deck.chassis);

    // One seamless Nord Red chassis wrapping the panel, red deck strip, left cheek, and 61-key Fatar keybed
    g.setColour(juce::Colours::black.withAlpha(0.48f));
    g.fillRoundedRectangle(full.translated(0.0f, 3.0f), 10.0f);
    g.setGradientFill(juce::ColourGradient(kBodyLight, full.getTopLeft(), kBodyDark, full.getBottomLeft(), false));
    g.fillRoundedRectangle(full, 9.0f);
    g.setColour(juce::Colours::white.withAlpha(0.15f));
    g.drawRoundedRectangle(full.reduced(0.5f), 9.0f, 1.0f);

    // Recessed dark keybed well framing the 61-key keyboard cleanly inside the red chassis
    g.setColour(juce::Colour(0xff14151a));
    g.fillRoundedRectangle(toJuce(deck.keyboard).expanded(2.0f, 1.5f), 2.5f);

    // Four hardware quick-split LEDs (E3|F3, B3|C4, E4|F4, B4|C5) on the red deck strip directly over their key cracks
    const float ledR = std::clamp(deck.deckStrip.h * 0.21f, 3.0f, 5.5f);
    constexpr PanelLed splitIds[4] = {PanelLed::Split1, PanelLed::Split2, PanelLed::Split3, PanelLed::Split4};
    for (int i = 0; i < 4; ++i) {
        const auto c = toJuce(deck.splitLeds[static_cast<std::size_t>(i)]);
        drawLed(g, c, snapshot_.leds[static_cast<std::size_t>(splitIds[i])], ledR);
        // Tiny downward tick pointing cleanly to the exact E|F or B|C key crack
        g.setColour(juce::Colours::white.withAlpha(0.55f));
        g.drawLine(c.x, c.y + ledR + 1.5f, c.x, deck.keyboard.y - 1.5f, 1.0f);
    }

    // Crisp Clavia silkscreen on the right of the red deck strip, strictly clear of all four Split LEDs
    const auto brand = toJuce(deck.deckBrand);
    if (brand.getWidth() >= 120.0f && brand.getHeight() >= 10.0f) {
        const float fontH = std::clamp(brand.getHeight() * 0.56f, 8.0f, 12.5f);
        g.setColour(juce::Colours::white.withAlpha(0.84f));
        g.setFont(juce::FontOptions(fontH, juce::Font::bold));
        g.drawText("MODULAR SYNTHESIZER   MADE IN SWEDEN BY CLAVIA", brand, juce::Justification::centredRight, false);
    }

    // Live key-related MIDI expression telemetry pill on the left of the red deck strip (EigenGoom style)
    const auto hud = toJuce(deck.deckMidiHud);
    const bool anyKeys = midi_.anyActive();
    const float peakVel = midi_.peakVelocity();
    const float peakAT = midi_.peakPressure();
    const bool polyAT = midi_.polyPressureActive();
    const bool showRel = releaseFlash_ > 0.02f && midi_.lastReleaseNote >= 0;
    const bool showSus = midi_.sustain;
    const bool showPb = std::abs(midi_.pitchBend) > 0.01f;
    const bool showMw = midi_.modWheel > 0.01f;
    if ((anyKeys || peakAT > 0.01f || showRel || showSus || showPb || showMw) && hud.getWidth() >= 76.0f && hud.getHeight() >= 12.0f) {
        const float pillH = std::clamp(hud.getHeight() * 0.88f, 13.0f, 20.0f);
        const float fontH = std::clamp(pillH * 0.60f, 8.5f, 11.5f);
        const juce::Font font(juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), fontH, juce::Font::bold));

        struct HudItem {
            juce::String text;
            juce::Colour textColour;
            juce::Colour glyphColour;
            float glyphW = 0.0f; // >0: dot or fixed-width track bar
            bool isBar = false;
            float barFraction = 0.0f;
        };
        const juce::Colour kPolyCyan(0xff38e8ff);
        const juce::Colour kChanCoral(0xffff7838);
        std::vector<HudItem> items;
        if (anyKeys || peakAT > 0.01f) {
            items.push_back({
                "VEL " + juce::String(static_cast<int>(std::lround(peakVel * 127.0f))),
                kAmber.withAlpha(0.60f + 0.40f * peakVel),
                kAmber.withAlpha(0.35f + 0.65f * peakVel),
                5.0f, false, 0.0f
            });
        }
        if (peakAT > 0.01f) {
            const auto atCol = polyAT ? kPolyCyan : kChanCoral;
            items.push_back({
                juce::String(polyAT ? "PAT " : "AT ") + juce::String(static_cast<int>(std::lround(peakAT * 100.0f))) + "%",
                atCol,
                atCol,
                22.0f, true, peakAT
            });
        }
        if (showRel) {
            const float a = std::clamp(releaseFlash_, 0.0f, 1.0f);
            items.push_back({
                "REL " + juce::String(static_cast<int>(std::lround(midi_.lastReleaseVelocity * 127.0f))),
                kRose.withAlpha(0.35f + 0.65f * a),
                kRose.withAlpha(0.35f + 0.65f * a),
                4.5f, false, 0.0f
            });
        }
        if (showSus)
            items.push_back({"SUS", kMint, kMint, 4.5f, false, 0.0f});
        if (showPb) {
            const int pct = static_cast<int>(std::lround(midi_.pitchBend * 100.0f));
            items.push_back({
                "PB " + juce::String(pct > 0 ? "+" : "") + juce::String(pct) + "%",
                juce::Colour(0xffe4e6eb), kAmber.withAlpha(0.85f), 0.0f, false, 0.0f
            });
        }
        if (showMw) {
            items.push_back({
                "MW " + juce::String(static_cast<int>(std::lround(midi_.modWheel * 100.0f))) + "%",
                juce::Colour(0xffe4e6eb), kGreen.withAlpha(0.85f), 0.0f, false, 0.0f
            });
        }

        const float padX = 8.0f, itemGap = 9.0f, glyphGap = 4.0f;
        float contentW = 0.0f;
        std::vector<float> textWs;
        textWs.reserve(items.size());
        for (const auto& it : items) {
            const float tw = std::ceil(juce::GlyphArrangement::getStringWidth(font, it.text));
            textWs.push_back(tw);
            const float w = (it.glyphW > 0.0f ? it.glyphW + glyphGap : 0.0f) + tw;
            if (contentW > 0.0f)
                contentW += itemGap;
            contentW += w;
        }
        const float pillW = (std::min)(hud.getWidth(), contentW + 2.0f * padX);
        const juce::Rectangle<float> pill(hud.getX(), hud.getCentreY() - pillH * 0.5f, pillW, pillH);

        g.setColour(juce::Colour(0xd40b0c10));
        g.fillRoundedRectangle(pill, pillH * 0.5f);
        const auto pillBorder = (peakAT > 0.01f && polyAT)
            ? kPolyCyan.withAlpha(0.55f + 0.45f * peakAT)
            : kAmber.withAlpha(0.45f + 0.45f * (std::max)(peakVel, peakAT));
        g.setColour(pillBorder);
        g.drawRoundedRectangle(pill.reduced(0.5f), pillH * 0.5f, 1.0f);

        g.saveState();
        g.reduceClipRegion(pill.reduced(3.0f, 0.0f).toNearestInt());
        g.setFont(font);
        float x = pill.getX() + padX;
        const float cy = pill.getCentreY();
        for (std::size_t i = 0; i < items.size(); ++i) {
            const auto& it = items[i];
            if (it.glyphW > 0.0f) {
                if (it.isBar) {
                    const juce::Rectangle<float> track(x, cy - 3.0f, it.glyphW, 6.0f);
                    g.setColour(juce::Colour(0x90222a34));
                    g.fillRoundedRectangle(track, 3.0f);
                    g.setColour(it.glyphColour);
                    const float fw = (std::max)(3.0f, track.getWidth() * std::clamp(it.barFraction, 0.0f, 1.0f));
                    g.fillRoundedRectangle(track.withWidth(fw), 3.0f);
                } else {
                    g.setColour(it.glyphColour);
                    g.fillEllipse(juce::Rectangle<float>(it.glyphW, it.glyphW).withCentre({x + it.glyphW * 0.5f, cy}));
                }
                x += it.glyphW + glyphGap;
            }
            g.setColour(it.textColour);
            g.drawText(it.text, juce::Rectangle<float>(x, pill.getY(), textWs[i] + 2.0f, pillH),
                       juce::Justification::centredLeft, false);
            x += textWs[i] + itemGap;
        }
        g.restoreState();
    }
}

void LiveView::resized()
{
    const auto deck = layoutLiveDeck(static_cast<float>(getWidth()), static_cast<float>(getHeight()), panel_->aspect());
    panel_->setBounds(toJuce(deck.panel).toNearestInt());
    controllers_->setBounds(toJuce(deck.controllers).toNearestInt());
    const auto kbBounds = toJuce(deck.keyboard).toNearestInt();
    keyboard_->setBounds(kbBounds);
    keyboard_->setKeyWidth(static_cast<float>(kbBounds.getWidth()) / 36.0f); // 36 white keys (C1-C6)
}

void LiveView::timerCallback()
{
    const auto s = host_ != nullptr ? host_->panel() : PanelSnapshot{};
    if (host_ != nullptr && !panel_->draggingMaster() && std::abs(panel_->masterLevel - host_->masterLevel()) > 1e-4f) {
        panel_->masterLevel = host_->masterLevel();
        panel_->repaint();
    }
    if (host_ != nullptr && !panel_->draggingMic() && std::abs(panel_->micLevel - host_->micLevel()) > 1e-4f) {
        panel_->micLevel = host_->micLevel();
        panel_->repaint();
    }
    if (host_ != nullptr)
        controllers_->syncPanelControllers(host_->pitchStick(), host_->modWheel(), host_->globalWheel1(), host_->globalWheel2());
    const bool panelChanged = s.live != snapshot_.live || s.generation != snapshot_.generation;
    snapshot_ = s;
    if (panelChanged) {
        panel_->repaint();
        controllers_->repaint(); // updates the three green wheel LEDs
        repaint();               // updates the four Split LEDs on the red deck strip
    }

    const auto m = host_ != nullptr ? host_->liveMidi() : LiveMidiSnapshot{};
    const bool midiChanged = m.generation != midi_.generation;
    bool hudChanged = midiChanged;
    if (m.releaseGen != lastReleaseGen_) {
        lastReleaseGen_ = m.releaseGen;
        releaseFlash_ = 1.0f;
        hudChanged = true;
    } else if (releaseFlash_ > 0.0f) {
        releaseFlash_ = (std::max)(0.0f, releaseFlash_ - 1.0f / 72.0f); // ~1.2 s fade at 60 Hz
        hudChanged = true;
    }
    if (midiChanged) {
        midi_ = m;
        keyboard_->setMidiState(midi_);
        controllers_->syncExternalMidi(midi_);
    }
    if (hudChanged && !panelChanged)
        repaint();
}

void LiveView::midi(std::initializer_list<std::uint8_t> bytes)
{
    if (host_ != nullptr) {
        const std::vector<std::uint8_t> v(bytes);
        host_->emulatorMidi(v);
    }
}

void LiveView::handleNoteOn(juce::MidiKeyboardState*, int channel, int note, float velocity)
{
    if (host_ != nullptr && snapshot_.live && host_->panelKey(note, true, velocity))
        return;
    midi({static_cast<std::uint8_t>(0x90 | ((channel - 1) & 15)), static_cast<std::uint8_t>(note),
          static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(velocity * 127)), 1, 127))});
}

void LiveView::handleNoteOff(juce::MidiKeyboardState*, int channel, int note, float)
{
    if (host_ != nullptr && snapshot_.live && host_->panelKey(note, false, 0.0f))
        return;
    midi({static_cast<std::uint8_t>(0x80 | ((channel - 1) & 15)), static_cast<std::uint8_t>(note), 64});
}

} // namespace g2ui
