#pragma once
// Layout geometry of the Live view (Nord Modular G2X front panel, left controller cheek, red deck strip with the
// four OS split-point LEDs, and 61-key keyboard). Plain C++ so layout invariants can be tested without JUCE.

#include "G2Panel.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <vector>

namespace g2ui {

struct PointF {
    float x = 0, y = 0;
};

struct RectF {
    float x = 0, y = 0, w = 0, h = 0;
    float right() const { return x + w; }
    float bottom() const { return y + h; }
    float cx() const { return x + w * 0.5f; }
    float cy() const { return y + h * 0.5f; }
    bool intersects(const RectF& o) const
    {
        return x < o.right() && right() > o.x && y < o.bottom() && bottom() > o.y;
    }
    bool contains(const RectF& o) const
    {
        return o.x >= x && o.right() <= right() && o.y >= y && o.bottom() <= bottom();
    }
    bool contains(PointF p) const { return p.x >= x && p.x <= right() && p.y >= y && p.y <= bottom(); }
    RectF expanded(float dx, float dy) const { return {x - dx, y - dy, w + 2.0f * dx, h + 2.0f * dy}; }
};

enum class PanelButtonStyle { Normal, Red, Light };
enum class LabelAlign { Centre, Left, Right };

struct PanelButtonSpec {
    PanelButton id;
    RectF r;
    PanelButtonStyle style = PanelButtonStyle::Normal;
};

struct PanelLedSpec {
    PanelLed id;
    PointF c;
    float radius = 12.0f;
};

struct PanelLabelSpec {
    const char* text;
    PointF anchor;
    bool blue = false;
    float size = 28.0f;
    LabelAlign align = LabelAlign::Centre;
};

struct PanelLcdSpec {
    RectF bezel;
    RectF lcd;
};

struct PanelKnobSpec {
    PointF center;
    float ringRadius = 0;
    float capRadius = 0;
};

struct PanelLayout {
    float width = 3890.0f;
    float height = 1000.0f;
    RectF navyFrame;
    RectF leftPlate;
    RectF rightPlate;
    std::vector<RectF> insetWells;
    std::array<PanelLcdSpec, 5> lcds{};
    std::array<PanelKnobSpec, kPanelKnobs> knobs{};
    PanelKnobSpec masterKnob{};
    PanelKnobSpec micKnob{};
    PanelKnobSpec dialKnob{};
    std::vector<PanelButtonSpec> buttons;
    std::vector<PanelLedSpec> leds;
    std::vector<PanelLabelSpec> labels;
    std::array<PointF, 4> arpRuleLines{}; // [0]->[1] left rule, [2]->[3] right rule
};

// Overall LiveView vertical/horizontal composition in logical pixels.
struct LiveDeckLayout {
    RectF chassis;       // full Nord Red instrument body
    RectF panel;         // top control panel (top red lip + navy surround + silver plates)
    RectF deckStrip;     // red strip between panel and keyboard holding Split1..4 LEDs and branding
    RectF controllers;   // left cheek (Global wheels, Pitch Stick, Mod Wheel)
    RectF keyboard;      // 61-key Fatar keybed (C1..C6, 36 white keys)
    std::array<PointF, 4> splitLeds{}; // directly above E3|F3, B3|C4, E4|F4, B4|C5 (OS table 0x300ECEA1)
    RectF deckMidiHud;   // live MIDI expression telemetry pill on the left of deckStrip, clear of all split LEDs
    RectF deckBrand;     // silkscreen branding on the right of deckStrip, clear of all split LEDs
};

// Exact white-key crack fractions on a 61-key C1-C6 keyboard (MIDI 36..96, 36 white keys) for the four hardware
// quick-split boundaries in Clavia OS v1.62 @0x300ECEA1: E3|F3 (52/53), B3|C4 (59/60), E4|F4 (64/65), B4|C5 (71/72).
constexpr std::array<float, 4> kSplitWhiteKeyCracks = {
    10.0f / 36.0f, 14.0f / 36.0f, 17.0f / 36.0f, 21.0f / 36.0f
};

// Authentic G2X left controller cheek ratio relative to chassis width (~16.8% on a 61-key Nord Modular G2X).
constexpr float kCheekWidthRatio = 0.168f;

inline RectF rectFromEdges(float x1, float y1, float x2, float y2) { return {x1, y1, x2 - x1, y2 - y1}; }

inline PanelLayout makePanelLayout()
{
    // Sound-functions coordinate transform (measured against the production Nord Modular G2X front panel):
    // Panel space is 3890 x 1000: top red lip y=0..46, symmetric indigo surround x=24..3866 y=46..986,
    // left System silver plate x=62..1278 y=74..962, 16-unit indigo seam, right Sound silver plate x=1294..3828 y=74..962.
    constexpr float kSnd = 1.3947f, kSndX = 1270.0f;
    auto sx = [](float x) { return kSndX + x * kSnd; };
    auto sy = [](float y) { return y * kSnd; };
    auto SR = [&](float x1, float y1, float x2, float y2) { return rectFromEdges(sx(x1), sy(y1), sx(x2), sy(y2)); };
    auto SP = [&](float x, float y) -> PointF { return {sx(x), sy(y)}; };

    // Four symmetric knob pairs (step 180 inside pair, pitch 404 across pairs); each LCD bezel centered on its pair.
    constexpr float kKnobX[kPanelKnobs] = {112, 292, 516, 696, 920, 1100, 1324, 1504};
    constexpr float kVarX[8] = {104, 212, 320, 428, 536, 644, 752, 860};
    constexpr float kPageY[5][2] = {{306, 346}, {382, 422}, {458, 498}, {534, 574}, {610, 650}};

    PanelLayout L;
    L.width = 3890.0f;
    L.height = 1000.0f;
    L.navyFrame = rectFromEdges(24, 46, 3866, 986);
    L.leftPlate = rectFromEdges(62, 74, 1278, 962);
    L.rightPlate = rectFromEdges(1294, 74, 3828, 962);

    L.insetWells = {
        rectFromEdges(358, 90, 526, 368),   // 0: Mic Level + In 1 Level LEDs & label
        rectFromEdges(540, 90, 1086, 474),  // 1: System / Patch / Store + Main LCD
        rectFromEdges(540, 488, 1086, 744), // 2: Keyboard Assign / Active Slots / Focus
        rectFromEdges(1100, 272, 1266, 518),// 3: Perf. Mode / Perf. Transfer
        SR(42, 536, 1066, 678),             // 4: Variations 1-8 + Morph
        SR(1254, 536, 1594, 678),           // 5: Parameter Columns 1-3
        SR(1608, 62, 1818, 218),            // 6: Patch Settings / Global Panel (encloses button & both LEDs!)
        SR(1608, 236, 1818, 678),           // 7: Parameter Pages A-E
    };
    for (int k = 0; k < kPanelKnobs; ++k)
        L.insetWells.push_back(SR(kKnobX[k] - 80, 236, kKnobX[k] + 80, 522));

    // Displays: [0] Main LCD centered in System well; [1..4] centered cleanly over each knob pair.
    L.lcds[0] = {rectFromEdges(572, 278, 1054, 448), rectFromEdges(592, 306, 1034, 420)};
    for (int i = 0; i < 4; ++i) {
        const float pairCx = 0.5f * (kKnobX[2 * i] + kKnobX[2 * i + 1]);
        L.lcds[static_cast<std::size_t>(i + 1)] = {
            SR(pairCx - 168.0f, 92.0f, pairCx + 168.0f, 208.0f),
            SR(pairCx - 152.0f, 112.0f, pairCx + 152.0f, 188.0f),
        };
    }

    // Knobs: collar bottom = 320 + 68 = 388, leaving clean gap above KnobUpper LEDs at y = 414 (top = 405.5).
    for (int k = 0; k < kPanelKnobs; ++k)
        L.knobs[static_cast<std::size_t>(k)] = {SP(kKnobX[k], 320.0f), 68.0f * kSnd, 32.0f * kSnd};
    L.masterKnob = {{206, 188}, 48, 48};
    L.micKnob = {{442, 188}, 48, 48};
    L.dialKnob = {{266, 782}, 96, 96};
    L.arpRuleLines = {SP(442, 72), SP(534, 72), SP(678, 72), SP(770, 72)};

    using B = PanelButton;
    L.buttons = {
        {B::System, rectFromEdges(574, 148, 700, 206)},
        {B::Patch, rectFromEdges(750, 148, 876, 206)},
        {B::Store, rectFromEdges(926, 148, 1052, 206), PanelButtonStyle::Red},
        {B::DisplayMode, rectFromEdges(1120, 148, 1246, 206)},
        {B::NavUp, rectFromEdges(204, 356, 328, 412)},
        {B::NavLeft, rectFromEdges(134, 444, 258, 500)},
        {B::NavRight, rectFromEdges(274, 444, 398, 500)},
        {B::NavDown, rectFromEdges(204, 532, 328, 588)},
        {B::LoadPatch, rectFromEdges(438, 554, 498, 678)},
        {B::PerformanceMode, rectFromEdges(1153, 328, 1213, 450)},
        {B::SlotA, rectFromEdges(556, 594, 676, 652)},
        {B::SlotB, rectFromEdges(688, 594, 808, 652)},
        {B::SlotC, rectFromEdges(820, 594, 940, 652)},
        {B::SlotD, rectFromEdges(952, 594, 1072, 652)},
        {B::KbSplit, rectFromEdges(1120, 594, 1246, 652)},
        {B::OctaveDown, rectFromEdges(450, 854, 572, 912)},
        {B::OctaveUp, rectFromEdges(586, 854, 708, 912)},
        {B::KbHold, rectFromEdges(768, 854, 892, 912)},
        {B::FocusCopy, rectFromEdges(950, 854, 1074, 912)},
        {B::Shift, rectFromEdges(1153, 792, 1213, 912), PanelButtonStyle::Light},
        {B::Morph, SR(956, 606, 1044, 646)},
        {B::PatchSettings, SR(1664, 118, 1756, 158)},
        {B::Column1, SR(1272, 606, 1360, 646)},
        {B::Column2, SR(1380, 606, 1468, 646)},
        {B::Column3, SR(1488, 606, 1576, 646)},
    };
    for (int k = 0; k < kPanelKnobs; ++k)
        L.buttons.push_back({static_cast<B>(static_cast<int>(B::Knob1) + k), SR(kKnobX[k] - 44, 470, kKnobX[k] + 44, 510)});
    for (int i = 0; i < 8; ++i)
        L.buttons.push_back({static_cast<B>(static_cast<int>(B::Var1) + i), SR(kVarX[i] - 44, 606, kVarX[i] + 44, 646)});
    for (int i = 0; i < 5; ++i)
        L.buttons.push_back({static_cast<B>(static_cast<int>(B::PageA) + i), SR(1668, kPageY[i][0], 1750, kPageY[i][1])});

    using P = PanelLed;
    const float rSys = 11.0f;
    const float rSnd = 8.5f * kSnd;
    L.leds = {
        {P::Midi, {164, 304}, rSys},
        {P::MicLow, {396, 302}, rSys}, {P::MicMid, {442, 302}, rSys}, {P::MicHigh, {488, 302}, rSys},
        {P::System, {576, 118}, rSys}, {P::Patch, {762, 118}, rSys}, {P::Store, {938, 118}, rSys},
        {P::SubFunc, {1242, 238}, rSys},
        {P::PerformanceMode, {1242, 302}, rSys},
        {P::LoadPatch, {468, 526}, rSys},
        // Keyboard Assign LEDs (symmetric over Slot A-D) + Active Slots/Focus LEDs centered directly on buttons
        {P::SlotA, {598, 562}, rSys}, {P::SlotB, {730, 562}, rSys}, {P::SlotC, {862, 562}, rSys}, {P::SlotD, {994, 562}, rSys},
        {P::FocusA, {616, 684}, rSys}, {P::FocusB, {748, 684}, rSys}, {P::FocusC, {880, 684}, rSys}, {P::FocusD, {1012, 684}, rSys},
        {P::KbSplit, {1124, 562}, rSys},
        {P::Octave1, {495, 790}, rSys}, {P::Octave2, {537, 790}, rSys}, {P::Octave3, {579, 790}, rSys},
        {P::Octave4, {621, 790}, rSys}, {P::Octave5, {663, 790}, rSys},
        {P::KbHold, {774, 826}, rSys},
        {P::Morph, SP(952, 584), rSnd},
        {P::PatchSettings, SP(1650, 92), rSnd},
        {P::GlobalPanel, SP(1650, 188), rSnd},
        {P::Column1, SP(1302, 584), rSnd}, {P::Column2, SP(1410, 584), rSnd}, {P::Column3, SP(1518, 584), rSnd},
    };
    for (int k = 0; k < kPanelKnobs; ++k) {
        L.leds.push_back({static_cast<P>(static_cast<int>(P::KnobUpper1) + k), SP(kKnobX[k], 414), rSnd});
        L.leds.push_back({static_cast<P>(static_cast<int>(P::KnobLower1) + k), SP(kKnobX[k], 446), rSnd});
    }
    for (int i = 0; i < 8; ++i)
        L.leds.push_back({static_cast<P>(static_cast<int>(P::Var1) + i), SP(kVarX[i] - 16.0f, 584), rSnd});
    for (int i = 0; i < 5; ++i)
        L.leds.push_back({static_cast<P>(static_cast<int>(P::PageA) + i), SP(1648, 0.5f * (kPageY[i][0] + kPageY[i][1])), rSnd});

    // Labels: crisp hierarchy (27-28 pt primary headings, 22-24 pt secondary/Shift blue labels), left/right aligned
    // beside LEDs so nothing collides regardless of font metrics.
    L.labels = {
        {"Master Level", {206, 114}, false, 28},
        {"Mic Level", {442, 114}, false, 28},
        {"-20", {396, 264}, false, 20},
        {"-12", {442, 264}, false, 20},
        {"0dB", {488, 264}, false, 20},
        {"In 1 Level", {442, 342}, true, 22},
        {"MIDI", {142, 304}, false, 27, LabelAlign::Right},
        {"Navigator", {266, 326}, false, 27},
        {"System", {598, 118}, false, 27, LabelAlign::Left},
        {"Patch", {784, 118}, false, 27, LabelAlign::Left},
        {"Store", {960, 118}, false, 27, LabelAlign::Left},
        {"Dump One", {637, 236}, true, 24},
        {"Dump CC", {813, 236}, true, 24},
        {"Store As...", {989, 236}, true, 24},
        {"Display Mode", {1183, 118}, false, 25},
        {"Sub Func.", {1220, 238}, true, 22, LabelAlign::Right},
        {"Perf.Mode", {1220, 302}, false, 20, LabelAlign::Right},
        {"Perf.", {1183, 474}, true, 23},
        {"Transfer", {1183, 498}, true, 23},
        {"Del", {166, 524}, true, 24},
        {"Ins", {366, 524}, true, 24},
        {"Sort Mode", {266, 616}, true, 24},
        {"Load", {468, 464}, false, 24},
        {"Patch", {468, 490}, false, 24},
        {"Keyboard Assign", {813, 514}, false, 27},
        {"A", {620, 562}, false, 27, LabelAlign::Left},
        {"B", {752, 562}, false, 27, LabelAlign::Left},
        {"C", {884, 562}, false, 27, LabelAlign::Left},
        {"D", {1016, 562}, false, 27, LabelAlign::Left},
        {"Active Slots/Focus", {813, 722}, true, 24},
        {"KB Split", {1146, 562}, false, 24, LabelAlign::Left},
        {"Split Point", {1183, 684}, true, 24},
        {"Octave Shift", {579, 826}, false, 26},
        {"Global", {511, 938}, true, 24},
        {"KB Hold", {796, 826}, false, 25, LabelAlign::Left},
        {"Panic", {830, 938}, true, 24},
        {"Focus/Copy", {1012, 826}, false, 25},
        {"Assign/Paste", {1012, 938}, true, 23},
        {"Shift", {1183, 764}, false, 26},
        {"Clear", {1183, 938}, true, 24},
        // Sound section top headings
        {"Master Clock", SP(112, 72), false, 28},
        {"Voice Mode", SP(292, 72), false, 28},
        {"Arpeggiator", SP(606, 72), false, 28},
        {"Vibrato", SP(920, 72), false, 28},
        {"Glide", SP(1100, 72), false, 28},
        {"Pitch Bend", SP(1324, 72), false, 28},
        {"Patch Level", SP(1504, 72), false, 28},
        // Variations / Morph
        {"VARIATIONS", SP(482, 554), false, 25},
        {"Morph", SP(970, 584), false, 24, LabelAlign::Left},
        {"Vari.Init", SP(1000, 665), true, 22},
        // Patch Settings / Global Panel
        {"Patch", SP(1670, 82), false, 23, LabelAlign::Left},
        {"Settings", SP(1670, 102), false, 23, LabelAlign::Left},
        {"Global", SP(1670, 178), true, 23, LabelAlign::Left},
        {"Panel", SP(1670, 198), true, 23, LabelAlign::Left},
        // Parameter Pages & Columns
        {"PARAMETER", SP(1713, 256), false, 23},
        {"PAGES", SP(1713, 276), false, 23},
        {"1", SP(1320, 584), false, 26, LabelAlign::Left},
        {"2", SP(1428, 584), false, 26, LabelAlign::Left},
        {"3", SP(1536, 584), false, 26, LabelAlign::Left},
        {"Osc", SP(1760, 0.5f * (kPageY[0][0] + kPageY[0][1])), false, 24, LabelAlign::Left},
        {"LFO", SP(1760, 0.5f * (kPageY[1][0] + kPageY[1][1])), false, 24, LabelAlign::Left},
        {"Env", SP(1760, 0.5f * (kPageY[2][0] + kPageY[2][1])), false, 24, LabelAlign::Left},
        {"Filter", SP(1760, 0.5f * (kPageY[3][0] + kPageY[3][1])), false, 24, LabelAlign::Left},
        {"Effect", SP(1760, 0.5f * (kPageY[4][0] + kPageY[4][1])), false, 24, LabelAlign::Left},
    };
    const char* const sources[8] = {"Wheel", "Velocity", "Keyboard", "Aft.Touch", "G.Wh1/Sus.P", "Ctrl.Pedal", "Pitch Stick", "G.Wheel 2"};
    for (int i = 0; i < 8; ++i) {
        static const char* const digits[8] = {"1", "2", "3", "4", "5", "6", "7", "8"};
        L.labels.push_back({digits[i], SP(kVarX[i] + 2.0f, 584), false, 26, LabelAlign::Left});
        L.labels.push_back({sources[i], SP(kVarX[i], 665), true, 20});
    }
    for (int i = 0; i < 5; ++i) {
        static const char* const letters[5] = {"A", "B", "C", "D", "E"};
        L.labels.push_back({letters[i], SP(1630, 0.5f * (kPageY[i][0] + kPageY[i][1])), false, 25, LabelAlign::Right});
    }
    return L;
}

// Returns the LCD index [0..4] whose bezel contains panel-space point p (0 = Main LCD above Keyboard Assign), or -1.
inline int hitTestLcd(const PanelLayout& layout, PointF p)
{
    for (std::size_t i = 0; i < layout.lcds.size(); ++i)
        if (layout.lcds[i].bezel.contains(p))
            return static_cast<int>(i);
    return -1;
}

inline LiveDeckLayout layoutLiveDeck(float viewW, float viewH, float panelAspect)
{
    constexpr float kOuterPad = 8.0f;
    constexpr float kChassisPadX = 8.0f;
    constexpr float kChassisPadY = 6.0f;
    constexpr float kDeckStripRatio = 0.020f; // red deck strip above keybed (~26-28 px at 1440 px wide)
    constexpr float kKeybedHeightRatio = 0.165f; // realistic 61-key Fatar keybed height vs panel width

    const float availW = (std::max)(240.0f, viewW - 2.0f * (kOuterPad + kChassisPadX));
    const float availH = (std::max)(200.0f, viewH - 2.0f * (kOuterPad + kChassisPadY));

    // Total instrument height per unit panel width: panel (1/aspect) + deck strip + keybed.
    const float totalRatio = (1.0f / panelAspect) + kDeckStripRatio + kKeybedHeightRatio;
    const float panelW = (std::min)(availW, availH / totalRatio);
    const float panelH = panelW / panelAspect;
    const float stripH = (std::max)(16.0f, std::round(panelW * kDeckStripRatio));
    const float keyH = (std::max)(110.0f, std::round((std::min)(panelW * kKeybedHeightRatio, availH - panelH - stripH)));
    const float totalH = panelH + stripH + keyH;

    // Center the full Nord Modular G2X chassis both horizontally and vertically inside the viewport.
    const float px = std::round((viewW - panelW) * 0.5f);
    const float py = std::round((viewH - totalH) * 0.5f);

    // Align the cheek + keybed inner edges with the navy surround (24 / 3890 inset on left and right).
    const float sideInset = std::round(panelW * (24.0f / 3890.0f));
    const float innerW = panelW - 2.0f * sideInset;
    const float cheekW = std::round(std::clamp(innerW * kCheekWidthRatio, 108.0f, innerW * 0.22f));
    const float gap = std::round((std::max)(4.0f, panelW * 0.004f));
    const float kbX = px + sideInset + cheekW + gap;
    const float kbW = innerW - cheekW - gap;
    const float stripY = py + panelH;
    const float kbY = stripY + stripH;

    LiveDeckLayout d;
    d.panel = {px, py, panelW, panelH};
    d.deckStrip = {px, stripY, panelW, stripH};
    d.controllers = {px + sideInset, kbY, cheekW, keyH};
    d.keyboard = {kbX, kbY, kbW, keyH};
    d.chassis = {px - kChassisPadX, py - kChassisPadY, panelW + 2.0f * kChassisPadX, totalH + 2.0f * kChassisPadY};

    const float splitY = stripY + stripH * 0.5f;
    for (int i = 0; i < 4; ++i)
        d.splitLeds[static_cast<std::size_t>(i)] = {kbX + kbW * kSplitWhiteKeyCracks[static_cast<std::size_t>(i)], splitY};

    // Live MIDI expression telemetry pill on the left of the red deck strip (strictly left of Split1!).
    const float hudLeft = px + sideInset;
    const float hudRight = d.splitLeds[0].x - (std::max)(20.0f, kbW * 0.03f);
    d.deckMidiHud = {hudLeft, stripY + 1.0f, (std::max)(0.0f, hudRight - hudLeft), (std::max)(0.0f, stripH - 2.0f)};

    // Silkscreen branding on the right of the red deck strip (strictly to the right of Split4 at 21/36 = 58.3%!).
    const float brandLeft = d.splitLeds[3].x + (std::max)(24.0f, kbW * 0.04f);
    const float brandRight = px + panelW - sideInset;
    d.deckBrand = {brandLeft, stripY + 1.0f, (std::max)(0.0f, brandRight - brandLeft), (std::max)(0.0f, stripH - 2.0f)};
    return d;
}

} // namespace g2ui
