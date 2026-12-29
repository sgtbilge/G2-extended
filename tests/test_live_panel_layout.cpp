#include "LivePanelLayout.h"
#include "LiveMidiTelemetry.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>

using namespace g2ui;

namespace {

// Conservative bold sans-serif glyph bounding box in panel coordinates.
RectF approxLabelBox(const PanelLabelSpec& l)
{
    const float n = static_cast<float>(std::strlen(l.text));
    // Bold system font averages ~0.55em per char (wider caps, narrower i/l/.) and ~0.82em cap+descent height.
    const float w = l.size * 0.56f * n;
    const float h = l.size * 0.80f;
    float x = l.anchor.x - w * 0.5f;
    if (l.align == LabelAlign::Left)
        x = l.anchor.x;
    else if (l.align == LabelAlign::Right)
        x = l.anchor.x - w;
    return {x, l.anchor.y - h * 0.5f, w, h};
}

bool circleHitsRect(PointF c, float r, const RectF& box)
{
    const float nx = std::clamp(c.x, box.x, box.right());
    const float ny = std::clamp(c.y, box.y, box.bottom());
    const float dx = c.x - nx;
    const float dy = c.y - ny;
    return dx * dx + dy * dy < r * r;
}

const PanelButtonSpec& findButton(const PanelLayout& L, PanelButton id)
{
    for (const auto& b : L.buttons)
        if (b.id == id)
            return b;
    FAIL("button missing");
    return L.buttons.front();
}

const PanelLedSpec& findLed(const PanelLayout& L, PanelLed id)
{
    for (const auto& l : L.leds)
        if (l.id == id)
            return l;
    FAIL("led missing");
    return L.leds.front();
}

} // namespace

TEST_CASE("Live panel frame and silver plates are symmetric and aligned", "[live-panel-layout]")
{
    const auto L = makePanelLayout();

    // Navy frame has equal left and right margins inside panel width.
    const float leftMargin = L.navyFrame.x;
    const float rightMargin = L.width - L.navyFrame.right();
    CHECK(std::abs(leftMargin - rightMargin) < 1.0f);

    // Left (System) and right (Sound) silver plates align at exact same top & bottom Y, with a visible indigo seam.
    CHECK(std::abs(L.leftPlate.y - L.rightPlate.y) < 0.5f);
    CHECK(std::abs(L.leftPlate.bottom() - L.rightPlate.bottom()) < 0.5f);
    CHECK(L.rightPlate.x - L.leftPlate.right() >= 10.0f);

    // Equal outer margins of left/right plates inside the navy frame.
    const float leftInset = L.leftPlate.x - L.navyFrame.x;
    const float rightInset = L.navyFrame.right() - L.rightPlate.right();
    CHECK(std::abs(leftInset - rightInset) < 1.0f);
}

TEST_CASE("Live panel LEDs never overlap labels, buttons, or knob collars", "[live-panel-layout]")
{
    const auto L = makePanelLayout();

    // No LED overlaps any knob LED collar ring.
    for (const auto& led : L.leds) {
        for (int k = 0; k < kPanelKnobs; ++k) {
            const auto& knob = L.knobs[static_cast<std::size_t>(k)];
            const float dist = std::hypot(led.c.x - knob.center.x, led.c.y - knob.center.y);
            INFO("LED " << static_cast<int>(led.id) << " vs Knob " << (k + 1)
                        << " dist=" << dist << " min=" << (knob.ringRadius + led.radius + 4.0f));
            CHECK(dist >= knob.ringRadius + led.radius + 4.0f);
        }
    }

    // No LED overlaps any button.
    for (const auto& led : L.leds) {
        for (const auto& b : L.buttons) {
            INFO("LED " << static_cast<int>(led.id) << " vs Button " << static_cast<int>(b.id));
            CHECK_FALSE(circleHitsRect(led.c, led.radius + 2.0f, b.r));
        }
    }

    // No LED overlaps any text label (Sub Func., Perf.Mode, Page A..E, Morph, KB Hold, KB Split, etc.).
    for (const auto& led : L.leds) {
        for (const auto& lbl : L.labels) {
            const auto box = approxLabelBox(lbl);
            INFO("LED " << static_cast<int>(led.id) << " at (" << led.c.x << "," << led.c.y
                        << ") vs label '" << lbl.text << "' box [" << box.x << ".." << box.right()
                        << ", " << box.y << ".." << box.bottom() << "]");
            CHECK_FALSE(circleHitsRect(led.c, led.radius + 2.0f, box));
        }
    }
}

TEST_CASE("Live panel buttons, labels, and inset wells have clean spacing and containment", "[live-panel-layout]")
{
    const auto L = makePanelLayout();

    // No two buttons collide (including 3-unit bevel/shadow margin).
    for (std::size_t i = 0; i < L.buttons.size(); ++i) {
        for (std::size_t j = i + 1; j < L.buttons.size(); ++j) {
            INFO("Button " << static_cast<int>(L.buttons[i].id) << " vs Button " << static_cast<int>(L.buttons[j].id));
            CHECK_FALSE(L.buttons[i].r.expanded(3.0f, 3.0f).intersects(L.buttons[j].r.expanded(3.0f, 3.0f)));
        }
    }

    // No button is partially sliced by an inset well: every button that touches a well must lie wholly inside it.
    for (const auto& b : L.buttons) {
        for (std::size_t w = 0; w < L.insetWells.size(); ++w) {
            if (b.r.intersects(L.insetWells[w])) {
                INFO("Button " << static_cast<int>(b.id) << " sliced by insetWell[" << w << "]");
                CHECK(L.insetWells[w].contains(b.r));
            }
        }
    }

    // Every label lies wholly inside either the left or right silver plate.
    for (const auto& lbl : L.labels) {
        const auto box = approxLabelBox(lbl);
        INFO("Label '" << lbl.text << "' overflows silver plate");
        CHECK((L.leftPlate.contains(box) || L.rightPlate.contains(box)));
    }

    // No two labels overlap each other.
    for (std::size_t i = 0; i < L.labels.size(); ++i) {
        const auto bi = approxLabelBox(L.labels[i]);
        for (std::size_t j = i + 1; j < L.labels.size(); ++j) {
            const auto bj = approxLabelBox(L.labels[j]);
            INFO("Labels '" << L.labels[i].text << "' and '" << L.labels[j].text << "' overlap");
            CHECK_FALSE(bi.intersects(bj));
        }
    }

    // All 4 Focus LEDs are horizontally centered on their Slot A..D buttons.
    const PanelButton slots[4] = {PanelButton::SlotA, PanelButton::SlotB, PanelButton::SlotC, PanelButton::SlotD};
    const PanelLed focus[4] = {PanelLed::FocusA, PanelLed::FocusB, PanelLed::FocusC, PanelLed::FocusD};
    for (int i = 0; i < 4; ++i) {
        const auto& btn = findButton(L, slots[i]);
        const auto& led = findLed(L, focus[i]);
        CHECK(std::abs(led.c.x - btn.r.cx()) < 1.0f);
    }

    // All 4 assignable LCDs are horizontally centered over their knob pairs.
    for (int i = 0; i < 4; ++i) {
        const float pairCx = 0.5f * (L.knobs[static_cast<std::size_t>(2 * i)].center.x
                                     + L.knobs[static_cast<std::size_t>(2 * i + 1)].center.x);
        CHECK(std::abs(L.lcds[static_cast<std::size_t>(i + 1)].bezel.cx() - pairCx) < 1.0f);
    }
}

TEST_CASE("Live deck aligns Split1..4 LEDs to exact 61-key hardware split points and clears branding", "[live-panel-layout]")
{
    const auto L = makePanelLayout();
    const float aspect = L.width / L.height;

    for (const auto [w, h] : std::array<std::pair<float, float>, 3>{{{1440, 720}, {1100, 680}, {1440, 520}}}) {
        const auto d = layoutLiveDeck(w, h, aspect);

        // Red deck strip exists cleanly between panel and keyboard/controllers.
        CHECK(d.deckStrip.h >= 14.0f);
        CHECK(std::abs(d.keyboard.y - d.deckStrip.bottom()) < 1.0f);
        CHECK(std::abs(d.controllers.y - d.deckStrip.bottom()) < 1.0f);

        // Split1..4 LEDs sit on the deck strip directly over E3|F3, B3|C4, E4|F4, B4|C5 (OS table 0x300ECEA1).
        for (int i = 0; i < 4; ++i) {
            const float expectedX = d.keyboard.x + d.keyboard.w * kSplitWhiteKeyCracks[static_cast<std::size_t>(i)];
            INFO("Window " << w << "x" << h << " Split" << (i + 1)
                           << " x=" << d.splitLeds[static_cast<std::size_t>(i)].x << " expected=" << expectedX);
            CHECK(std::abs(d.splitLeds[static_cast<std::size_t>(i)].x - expectedX) < 1.0f);
            CHECK(d.splitLeds[static_cast<std::size_t>(i)].y >= d.deckStrip.y);
            CHECK(d.splitLeds[static_cast<std::size_t>(i)].y <= d.deckStrip.bottom());
        }

        // Deck branding and MIDI HUD both lie inside deckStrip, clear of all 4 Split LEDs and each other.
        CHECK(d.deckStrip.contains(d.deckBrand));
        CHECK(d.deckStrip.contains(d.deckMidiHud));
        CHECK(d.deckMidiHud.w >= 120.0f);
        CHECK_FALSE(d.deckMidiHud.intersects(d.deckBrand));
        for (int i = 0; i < 4; ++i) {
            CHECK_FALSE(circleHitsRect(d.splitLeds[static_cast<std::size_t>(i)], 8.0f, d.deckBrand));
            CHECK_FALSE(circleHitsRect(d.splitLeds[static_cast<std::size_t>(i)], 8.0f, d.deckMidiHud));
        }

        // Instrument is centered vertically when extra height is available.
        const float topGap = d.chassis.y;
        const float botGap = h - d.chassis.bottom();
        CHECK(std::abs(topGap - botGap) <= 2.0f);
    }
}

TEST_CASE("Main LCD above Keyboard Assign hit-tests cleanly without colliding with buttons or knobs", "[live-panel-layout]")
{
    const auto L = makePanelLayout();
    const auto& mainLcd = L.lcds[0];

    // Main LCD sits directly above the Keyboard Assign well (insetWells[2]) with matching center X.
    CHECK(mainLcd.bezel.bottom() < L.insetWells[2].y);
    CHECK(std::abs(mainLcd.bezel.cx() - L.insetWells[2].cx()) < 1.0f);

    // Points inside LCD glass and bezel hit LCD 0; points just outside miss.
    CHECK(hitTestLcd(L, {mainLcd.lcd.cx(), mainLcd.lcd.cy()}) == 0);
    CHECK(hitTestLcd(L, {mainLcd.bezel.x + 2.0f, mainLcd.bezel.y + 2.0f}) == 0);
    CHECK(hitTestLcd(L, {mainLcd.bezel.x - 2.0f, mainLcd.bezel.cy()}) == -1);
    CHECK(hitTestLcd(L, {mainLcd.bezel.cx(), mainLcd.bezel.bottom() + 2.0f}) == -1);

    // Assignable knob LCDs 1..4 report their respective indices.
    for (int i = 1; i < 5; ++i)
        CHECK(hitTestLcd(L, {L.lcds[static_cast<std::size_t>(i)].lcd.cx(), L.lcds[static_cast<std::size_t>(i)].lcd.cy()}) == i);

    // Main LCD bezel never overlaps any button's expanded hit box or any knob.
    for (const auto& b : L.buttons)
        CHECK_FALSE(b.r.expanded(6.0f, 6.0f).intersects(mainLcd.bezel));
    for (const auto& k : L.knobs)
        CHECK_FALSE(circleHitsRect(k.center, k.ringRadius, mainLcd.bezel));
    CHECK_FALSE(circleHitsRect(L.masterKnob.center, L.masterKnob.capRadius + 8.0f, mainLcd.bezel));
    CHECK_FALSE(circleHitsRect(L.micKnob.center, L.micKnob.capRadius + 8.0f, mainLcd.bezel));
    CHECK_FALSE(circleHitsRect(L.dialKnob.center, L.dialKnob.ringRadius + 8.0f, mainLcd.bezel));
}

TEST_CASE("LiveMidiTracker tracks velocity, PolyAT/Channel AT, release velocity, sustain, bend, and mod wheel", "[live-panel-layout]")
{
    LiveMidiTracker tracker;
    auto send3 = [&](std::uint8_t a, std::uint8_t b, std::uint8_t c) {
        const std::uint8_t msg[3] = {a, b, c};
        tracker.processRaw(msg, 3);
    };
    auto send2 = [&](std::uint8_t a, std::uint8_t b) {
        const std::uint8_t msg[2] = {a, b};
        tracker.processRaw(msg, 2);
    };

    // Note On C4 (vel 100) and G4 (vel 40), then PolyAT on C4 only
    send3(0x90, 60, 100);
    send3(0x90, 67, 40);
    send3(0xA0, 60, 110);
    auto s = tracker.snapshot();
    CHECK(s.heldCount() == 2);
    CHECK(s.keys[60].held);
    CHECK(std::abs(s.keys[60].velocity - 100.0f / 127.0f) < 1e-4f);
    CHECK(std::abs(s.keys[67].velocity - 40.0f / 127.0f) < 1e-4f);
    CHECK(std::abs(s.effectivePressure(60) - 110.0f / 127.0f) < 1e-4f);
    CHECK(s.effectivePressure(67) == 0.0f);
    CHECK(s.polyPressureActive());
    CHECK(std::abs(s.peakVelocity() - 100.0f / 127.0f) < 1e-4f);

    // Channel AT combines via max(channelAT, polyAT)
    send2(0xD0, 64);
    s = tracker.snapshot();
    CHECK(std::abs(s.effectivePressure(60) - 110.0f / 127.0f) < 1e-4f);
    CHECK(std::abs(s.effectivePressure(67) - 64.0f / 127.0f) < 1e-4f);
    send2(0xD0, 0);

    // Sustain pedal holds released keys until pedal lifts; 0x80 records release velocity while 0x90 vel=0 does not
    send3(0xB0, 64, 127);
    send3(0x80, 60, 92); // true Note Off with release velocity 92
    s = tracker.snapshot();
    CHECK(s.sustain);
    CHECK_FALSE(s.keys[60].held);
    CHECK(s.keys[60].sustained);
    CHECK(s.sustainedCount() == 1);
    CHECK(s.lastReleaseNote == 60);
    CHECK(std::abs(s.lastReleaseVelocity - 92.0f / 127.0f) < 1e-4f);
    const auto relGenAfter80 = s.releaseGen;

    send3(0x90, 67, 0); // running-status Note Off (vel 0): no fake release velocity
    s = tracker.snapshot();
    CHECK(s.releaseGen == relGenAfter80);
    CHECK(s.sustainedCount() == 2);

    // Lifting sustain releases both sustained keys and clears PolyAT
    send3(0xB0, 64, 0);
    s = tracker.snapshot();
    CHECK_FALSE(s.sustain);
    CHECK_FALSE(s.anyActive());
    CHECK(s.keys[60].polyPressure == 0.0f);

    // Pitch Bend, Mod Wheel, and out-of-range detection (< C1 / > C6)
    send3(0xE0, 0x7F, 0x7F); // full up
    send3(0xB0, 1, 80);      // mod wheel
    send3(0x90, 24, 90);     // C0 (< 36)
    send3(0x90, 108, 90);    // C7 (> 96)
    s = tracker.snapshot();
    CHECK(std::abs(s.pitchBend - 1.0f) < 1e-4f);
    CHECK(std::abs(s.modWheel - 80.0f / 127.0f) < 1e-4f);
    CHECK(s.activeBelow(36));
    CHECK(s.activeAbove(96));

    // All Notes Off clears held/sustained notes
    send3(0xB0, 123, 0);
    s = tracker.snapshot();
    CHECK_FALSE(s.anyActive());
    CHECK_FALSE(s.activeBelow(36));
    CHECK_FALSE(s.activeAbove(96));
}

TEST_CASE("EigenGoom key fill grows from lower third with velocity to full height with aftertouch", "[live-panel-layout]")
{
    const auto soft = computeKeyFill(false, true, false, 0.2f, 0.0f);
    const auto hard = computeKeyFill(false, true, false, 1.0f, 0.0f);
    const auto pressed = computeKeyFill(false, true, false, 0.8f, 1.0f);
    const auto sustained = computeKeyFill(false, false, true, 0.8f, 0.5f);
    const auto heldSame = computeKeyFill(false, true, false, 0.8f, 0.5f);

    // Velocity alone fills the lower third; higher velocity increases opacity
    CHECK(std::abs(soft.heightFraction - (1.0f / 3.0f)) < 1e-4f);
    CHECK(std::abs(hard.heightFraction - (1.0f / 3.0f)) < 1e-4f);
    CHECK(hard.top.a > soft.top.a);

    // Full aftertouch grows fill to 100% of key height and shifts amber deeper/more vivid
    CHECK(std::abs(pressed.heightFraction - 1.0f) < 1e-4f);
    CHECK(pressed.top.b < soft.top.b);

    // Sustained-only keys stay dimmer than actively held fingers at the same velocity & pressure
    CHECK(sustained.top.a < heldSame.top.a);
    CHECK(std::abs(sustained.heightFraction - heldSame.heightFraction) < 1e-4f);

    // Dedicated unoccluded front-face pressure meter distinguishes PolyAT (cyan) vs Channel AT (coral)
    const auto none = computeKeyPressure(false, true, false, 0.0f, true);
    const auto polyMid = computeKeyPressure(false, true, false, 0.5f, true);
    const auto polyMax = computeKeyPressure(false, true, false, 1.0f, true);
    const auto chanMid = computeKeyPressure(false, true, false, 0.5f, false);
    const auto polySus = computeKeyPressure(false, false, true, 0.5f, true);

    CHECK_FALSE(none.visible);
    CHECK(polyMid.visible);
    CHECK(polyMid.isPoly);
    CHECK(std::abs(polyMid.fillFraction - 0.5f) < 1e-4f);
    CHECK(std::abs(polyMax.fillFraction - 1.0f) < 1e-4f);
    // PolyAT uses electric cyan (blue-dominant) while Channel AT uses warm coral (red-dominant)
    CHECK(polyMid.barTop.b > polyMid.barTop.r);
    CHECK(chanMid.barTop.r > chanMid.barTop.b);
    CHECK(polySus.barTop.a < polyMid.barTop.a);
}
