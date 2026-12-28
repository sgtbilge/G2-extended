// The direct path for the DMA's lines between an ESAI and memory (emu/g2emu/dsp56300/dmaEsaiLine.inl, put into the
// library by emu/CMakeLists.txt) does what the library's general path does. Two DSPs get the same registers, memory
// and serial frames; one has the direct path turned off. After every request both must be in the same state. Needs no
// firmware, and no DSP code runs.
#include "dsp56kEmu/dsp.h"
#include "dsp56kEmu/externalbusdevice.h"
#include "dsp56kEmu/memory.h"
#include "dsp56kEmu/peripherals.h"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <memory>
#include <random>
#include <string>
#include <vector>

using dsp56k::Audio;
using dsp56k::DefaultMemoryValidator;
using dsp56k::Dma;
using dsp56k::DmaChannel;
using dsp56k::DSP;
using dsp56k::Esai;
using dsp56k::IExternalBusDevice;
using dsp56k::IPeripherals;
using dsp56k::MemArea_P;
using dsp56k::MemArea_X;
using dsp56k::MemArea_Y;
using dsp56k::Memory;
using dsp56k::Peripherals56303;
using dsp56k::Peripherals56362;
using dsp56k::Peripherals56367;
using dsp56k::PeripheralsNop;
using dsp56k::SR_SC;
using dsp56k::TWord;

namespace {

using Source = DmaChannel::RequestSource;

// X and Y have memory of their own below Bridge, above it they are P memory (as on the G2's DSPs, at $800000)
constexpr TWord Bridge = 0x10000, Size = 0x18000;

constexpr int Line = 2, Word = 1, Block = 0;           // DTM: the transfers a request starts, DE cleared at the end
constexpr int Dor0 = 0, Dor1 = 1, Dor2 = 2, Dor3 = 3;  // DAM, counter mode B: two-dimensional, with the offset register
constexpr int Fixed = 4, Inc = 5;                      // DAM: no update, post-increment
constexpr int X = 0, Y = 1, P = 2;                     // DSS, DDS

constexpr TWord dcr(int s, int d, int agmS, int agmD, int mode, Source source, bool interrupt = true, bool threeD = false)
{
    return TWord(s) | TWord(d) << 2 | TWord(agmS) << 4 | TWord(agmD) << 7 | TWord(threeD) << 10 | TWord(source) << 11 |
           TWord(mode) << 19 | TWord(interrupt) << 22 | 1u << 23;
}
constexpr TWord lines(TWord count, TWord words) { return (count - 1) << 12 | (words - 1); }

struct Channel {
    TWord dcr, dsr, ddr, dco;
};

enum class Chip { Dsp56367, Dsp56362, Dsp56303 };

struct Bus : IExternalBusDevice {
    std::vector<TWord> writes;
    TWord read(TWord) override { return 0; }
    void write(TWord a, TWord v) override { writes.insert(writes.end(), {a, v}); }
};

struct Rig {
    DefaultMemoryValidator validator;
    Memory mem{validator, Size, Size, Bridge};
    PeripheralsNop nop;
    Peripherals56367 y;
    std::unique_ptr<Peripherals56362> x;
    std::unique_ptr<Peripherals56303> x303;
    std::unique_ptr<DSP> dsp;
    Dma* dma;
    Bus bus;
    std::vector<TWord> sent;       // every word of every frame both ESAIs sent
    std::uint32_t received = 0;    // numbers the words both receive

    Rig(bool direct, Chip chip, unsigned seed)
    {
        if(chip == Chip::Dsp56303)
        {
            x303 = std::make_unique<Peripherals56303>();
            dsp = std::make_unique<DSP>(mem, x303.get(), &nop);
            dma = &x303->getDMA();
        }
        else
        {
            const bool two = chip == Chip::Dsp56367;
            x = std::make_unique<Peripherals56362>(two ? &y : nullptr);
            dsp = std::make_unique<DSP>(mem, x.get(), two ? static_cast<IPeripherals*>(&y) : &nop);
            dma = &x->getDMA();
            for(int i = 0; i < (two ? 2 : 1); ++i)
            {
                // words with more than 24 bits too: what a host puts into a frame is not masked, memory is
                esai(i).setReadRxCallback([this](std::uint64_t&, Audio::RxFrame& f) {
                    f.resize(4);
                    for(std::uint32_t s = 0; s < 4; ++s)
                        for(auto& w : f[s]) w = ++received * 0x9e3779b1u;
                });
                esai(i).setWriteTxCallback([this](std::uint64_t&, const Audio::TxFrame& f) {
                    for(std::uint32_t s = 0; s < f.size(); ++s) sent.insert(sent.end(), f[s].begin(), f[s].end());
                });
            }
        }
        dma->m_esaiLines.enabled = direct;
        std::mt19937 r(seed);
        for(TWord a = 0; a < Size; ++a)
            for(auto area : {MemArea_X, MemArea_Y, MemArea_P}) mem.set(area, a, r() & 0xffffff);
    }
    Esai& esai(int i) { return i ? y.getEsai() : x->getEsai(); }

    // four slots per frame, as many receivers and transmitters as the masks say
    void serial(TWord rx, TWord tx)
    {
        for(int i = 0; i < (x->getPeripherals56367() ? 2 : 1); ++i)
        {
            auto& e = esai(i);
            e.writeReceiveClockControlRegister(3 << Esai::M_RDC0);
            e.writeTransmitClockControlRegister(3 << Esai::M_TDC0);
            e.writeReceiveControlRegister(rx | 1 << Esai::M_RMOD0);
            e.writeTransmitControlRegister(tx | 1 << Esai::M_TMOD0);
        }
    }
    void set(int n, const Channel& c)
    {
        dma->setDSR(TWord(n), c.dsr);
        dma->setDDR(TWord(n), c.ddr);
        dma->setDCO(TWord(n), c.dco);
        dma->setDCR(TWord(n), c.dcr);
    }

    std::vector<TWord> state()
    {
        std::vector<TWord> v;
        for(TWord n = 0; n < 6; ++n) v.insert(v.end(), {dma->getDSR(n), dma->getDDR(n), dma->getDCO(n), dma->getDCR(n)});
        v.push_back(dma->getDSTR());
        if(x) v.push_back(x->getEsai().readStatusRegister());
        v.push_back(y.getEsai().readStatusRegister());
        for(TWord vba = 0; vba < 0x100; vba += 2) v.push_back(dsp->hasPendingInterrupt(vba));
        return v;
    }
    std::vector<TWord> memory() const
    {
        std::vector<TWord> v;
        for(auto area : {MemArea_X, MemArea_Y, MemArea_P})
            for(TWord a = 0; a < Size; ++a) v.push_back(mem.get(area, a));
        return v;
    }
};

struct Case {
    std::string name;
    std::vector<Channel> channels;
    std::vector<TWord> dor{0xffffff, 0xffffff, 0xffffff, 0xffffff};
    TWord rx = 0x3, tx = 0x3;
    Chip chip = Chip::Dsp56367;
    int requests = 48;
    void (*prepare)(Rig&) = nullptr;
    bool addressesAgain = false;
};

// Runs the case on both DSPs and returns the lines the direct path moved.
std::uint64_t compare(const Case& c, unsigned seed = 1)
{
    INFO(c.name << ", seed " << seed);
    Rig a(true, c.chip, seed), b(false, c.chip, seed);
    for(Rig* r : {&a, &b})
    {
        for(TWord i = 0; i < 4; ++i) r->dma->setDOR(i, c.dor[i]);
        if(r->x) r->serial(c.rx, c.tx);
        if(c.prepare) c.prepare(*r);
        for(std::size_t n = 0; n < c.channels.size(); ++n) r->set(int(n), c.channels[n]);
    }
    bool same = a.state() == b.state();
    REQUIRE(same);
    for(int k = 0; k < c.requests; ++k)
    {
        INFO("request " << k);
        for(Rig* r : {&a, &b})
        {
            if(r->x303)
            {
                r->x303->getEssi1().writeRX(TWord(k) * 0x10203);
                r->dma->trigger(Source::Essi1ReceiveData);
            }
            else
                for(int i = 0; i < (r->x->getPeripherals56367() ? 2 : 1); ++i)
                {
                    r->esai(i).execRX();
                    r->esai(i).execTX();
                }
            // a block that ended cleared DE: every third request the DSP arms the channel again, as its program
            // would, without the addresses (they go on from where they were) unless the case says so
            if(k % 3 == 2)
                for(std::size_t n = 0; n < c.channels.size(); ++n)
                    if(c.addressesAgain) r->set(int(n), c.channels[n]);
                    else r->dma->setDCR(TWord(n), c.channels[n].dcr);
        }
        same = a.state() == b.state();
        REQUIRE(same);
        REQUIRE(a.sent == b.sent);
    }
    same = a.memory() == b.memory();
    REQUIRE(same);
    REQUIRE(a.bus.writes == b.bus.writes);
    REQUIRE(b.dma->m_esaiLines.moved == 0);
    return a.dma->m_esaiLines.moved;
}

constexpr TWord Rx0 = Esai::M_RX0, Tx0 = Esai::M_TX0, Rx0Y = Esai::M_RX0_1, Tx0Y = Esai::M_TX0_1;

} // namespace

TEST_CASE("the DMA's direct path moves an ESAI's lines as the general path does", "[g2emu][dma]")
{
    // both ESAIs, X and Y memory, every offset register the general path's two-dimensional loop serves, one to all
    // registers a line, blocks that end and are armed again
    const Case cases[] = {
        {"the G2's: RX0-1 to X", {{dcr(X, X, Dor0, Inc, Line, Source::EsaiReceiveData), Rx0, 0x100, lines(8, 2)}}},
        {"the G2's: X to TX0-1", {{dcr(X, X, Inc, Dor0, Line, Source::EsaiTransmitData), 0x200, Tx0, lines(8, 2)}}},
        {"ESAI_1 to Y", {{dcr(Y, Y, Dor1, Inc, Line, Source::Esai1ReceiveData), Rx0Y, 0x100, lines(5, 2)}}, {0, 0xffffff, 0, 0}},
        {"Y to ESAI_1", {{dcr(Y, Y, Inc, Dor2, Line, Source::Esai1TransmitData), 0x200, Tx0Y, lines(4, 2)}}, {0, 0, 0xffffff, 0}},
        {"four channels at once",
         {{dcr(X, X, Dor0, Inc, Line, Source::EsaiReceiveData), Rx0, 0x100, lines(8, 2)},
          {dcr(X, X, Inc, Dor0, Line, Source::EsaiTransmitData), 0x100, Tx0, lines(8, 2)},
          {dcr(Y, X, Dor0, Inc, Line, Source::Esai1ReceiveData), Rx0Y, 0x180, lines(8, 2)},
          {dcr(X, Y, Inc, Dor0, Line, Source::Esai1TransmitData), 0x180, Tx0Y, lines(8, 2)}},
         {0xffffff, 0, 0, 0}},
        {"all four receivers", {{dcr(X, Y, Dor3, Inc, Line, Source::EsaiReceiveData), Rx0, 0x100, lines(3, 4)}}, {0, 0, 0, 0xfffffd}, 0xf},
        {"all six transmitters", {{dcr(Y, X, Inc, Dor3, Line, Source::EsaiTransmitData), 0x100, Tx0, lines(3, 6)}}, {0, 0, 0, 0xfffffb}, 0x3, 0x3f},
        {"registers that are off, one word a line", {{dcr(X, X, Dor0, Inc, Line, Source::EsaiReceiveData), Rx0 + 1, 0x100, lines(3, 2)},
                                                     {dcr(X, X, Inc, Dor2, Line, Source::EsaiTransmitData), 0x140, Tx0 + 3, lines(3, 1)}},
         {0xffffff, 0, 0, 0}, 0x2, 0x1},
        {"fewer words than transmitters: underrun", {{dcr(X, X, Inc, Dor0, Line, Source::EsaiTransmitData), 0x100, Tx0, lines(6, 2)}}, {0xffffff, 0, 0, 0}, 3, 7},
        {"up to the last word below the bridge", {{dcr(X, X, Dor0, Inc, Line, Source::EsaiReceiveData), Rx0, Bridge - 2, lines(1, 2)}}, {0xffffff, 0, 0, 0}, 3, 3, Chip::Dsp56367, 1},
        {"a 56362", {{dcr(X, X, Dor0, Inc, Line, Source::EsaiReceiveData), Rx0, 0x100, lines(8, 2)}}, {0xffffff, 0, 0, 0}, 3, 3, Chip::Dsp56362},
        {"the end of a block starts the next channel",
         {{dcr(X, X, Dor0, Inc, Line, Source::EsaiReceiveData), Rx0, 0x100, lines(2, 2)},
          {dcr(X, Y, Inc, Dor0, Line, Source::DMAChannel0), 0x100, Tx0Y, lines(2, 2)}},
         {0xffffff, 0, 0, 0}},
    };
    for(const auto& c : cases)
    {
        INFO(c.name);
        CHECK(2 * compare(c) >= std::uint64_t(c.requests));
    }
}

TEST_CASE("the DMA's direct path leaves everything else to the general path", "[g2emu][dma]")
{
    const Channel in{dcr(X, X, Dor0, Inc, Line, Source::EsaiReceiveData), Rx0, 0x100, lines(4, 2)};
    const std::vector<TWord> back{0xffffff, 0, 0, 0};
    const Case cases[] = {
        {"words", {{dcr(X, X, Dor0, Inc, Word, Source::EsaiReceiveData), Rx0, 0x100, lines(4, 2)}}, back},
        {"blocks", {{dcr(X, X, Inc, Dor0, Block, Source::EsaiTransmitData), 0x100, Tx0, lines(2, 2)}}, back},
        {"memory to DOR1, whose counters differ", {{dcr(X, X, Inc, Dor1, Line, Source::EsaiTransmitData), 0x100, Tx0, lines(4, 2)}}, {0, 0xffffff, 0, 0}},
        {"into one word", {{dcr(X, X, Dor0, Fixed, Line, Source::EsaiReceiveData), Rx0, 0x100, lines(4, 2)}}, back},
        {"two-dimensional on both sides", {{dcr(X, X, Dor0, Dor3, Line, Source::EsaiReceiveData), Rx0, 0x100, lines(4, 2)}}, {0xffffff, 0, 0, 7}},
        {"three-dimensional", {{dcr(X, X, Dor0, Fixed, Line, Source::EsaiReceiveData, true, true), Rx0, 0x100, 0x1041}}, back},
        {"P memory", {{dcr(X, P, Dor0, Inc, Line, Source::EsaiReceiveData), Rx0, 0x100, lines(4, 2)}}, back},
        {"memory to memory", {{dcr(X, Y, Dor0, Inc, Line, Source::EsaiReceiveData), 0x300, 0x100, lines(4, 2)}}, {3, 0, 0, 0}},
        {"past the receivers", {{dcr(X, X, Dor0, Inc, Line, Source::EsaiReceiveData), Rx0 + 2, 0x100, lines(4, 4)}}, {0xfffffd, 0, 0, 0}, 0xf},
        {"into TSR, after the transmitters", {{dcr(X, X, Inc, Dor0, Line, Source::EsaiTransmitData), 0x100, Tx0 + 5, lines(4, 2)}}, back, 3, 0x3f},
        {"the other ESAI's addresses, in the wrong space", {{dcr(Y, X, Dor0, Inc, Line, Source::EsaiReceiveData), Rx0, 0x100, lines(4, 2)}}, back},
        {"across the bridge", {{dcr(X, X, Dor0, Inc, Line, Source::EsaiReceiveData), Rx0, Bridge - 1, lines(4, 2)}}, back, 3, 3, Chip::Dsp56367, 1},
        {"above the bridge", {{dcr(X, X, Dor0, Inc, Line, Source::EsaiReceiveData), Rx0, Bridge + 0x100, lines(4, 2)},
                              {dcr(X, X, Inc, Dor0, Line, Source::EsaiTransmitData), Bridge + 0x100, Tx0, lines(4, 2)}}, back},
        {"from an ESAI into the other", {{dcr(X, Y, Dor0, Inc, Line, Source::EsaiReceiveData), Rx0, Tx0Y, lines(1, 2)}}, back, 3, 3, Chip::Dsp56367, 1},
        {"16-bit compatibility mode", {in}, back, 3, 3, Chip::Dsp56367, 12, [](Rig& r) { r.dsp->regs().sr.var |= SR_SC; }},
        {"a device on the external bus", {in}, back, 3, 3, Chip::Dsp56367, 12,
         [](Rig& r) {
             auto config = r.dsp->getJit().getConfig();
             config.externalBusBegin = 0x103;
             config.externalBusEnd = 0x105;
             r.dsp->getJit().setConfig(config);
             r.dsp->setExternalBusDevice(&r.bus);
         }},
        // a 56362 has nothing at ESAI_1's addresses in Y, and a 56303 has its ESSI1's receive register where the
        // ESAI's RX0 is
        {"ESAI_1 on a 56362", {{dcr(Y, X, Dor0, Inc, Line, Source::EsaiReceiveData), Rx0Y, 0x100, lines(4, 2)}}, back, 3, 3, Chip::Dsp56362},
        {"a 56303's ESSI1", {{dcr(X, X, Dor0, Inc, Line, Source::Essi1ReceiveData), Rx0, 0x100, lines(4, 1)}}, {0, 0, 0, 0}, 3, 3, Chip::Dsp56303},
    };
    for(const auto& c : cases)
    {
        INFO(c.name);
        CHECK(compare(c) == 0);
    }
}

TEST_CASE("the DMA's two paths agree on random lines", "[g2emu][dma]")
{
    std::mt19937 r(20261228);
    auto upTo = [&](std::uint32_t n) { return r() % n; };
    std::uint64_t moved = 0;
    for(unsigned n = 0; n < 150; ++n)
    {
        Case c;
        c.name = "random";
        c.rx = upTo(16);
        c.tx = upTo(64);
        c.requests = 24;
        // a line goes back to where it started, or one register off. The addresses are written again when the channel
        // is armed, so they stay near the data registers: further on are the slot masks, and the library sends
        // uninitialised words in a slot that is masked
        c.addressesAgain = true;
        const std::uint32_t turn = upTo(4);
        const Source rxSource[] = {Source::EsaiReceiveData, Source::Esai1ReceiveData};
        const Source txSource[] = {Source::EsaiTransmitData, Source::Esai1TransmitData};
        for(int k = 0; k < 4; ++k)
        {
            const int io = int(upTo(2)), space = int(upTo(2)), dor = int((std::uint32_t(k) + turn) % 4);
            const int mode = upTo(4) ? Line : Word;
            const int other = upTo(8) ? Inc : int(upTo(5));
            const TWord memory = upTo(6) ? 0x100 + upTo(0x400) : Bridge - upTo(24);
            const TWord words = 1 + upTo(upTo(5) ? 3 : 8), count = lines(1 + upTo(6), words);
            c.dor[std::size_t(dor)] = (upTo(3) + 0xffffff - (words - 1)) & 0xffffff;
            if(k < 2)
                c.channels.push_back({dcr(io, space, dor, other, mode, rxSource[k]), (io ? Rx0Y : Rx0) + upTo(3), memory, count});
            else
                c.channels.push_back({dcr(space, io, other, dor, mode, txSource[k - 2]), memory, (io ? Tx0Y : Tx0) + upTo(4), count});
        }
        moved += compare(c, n);
    }
    CHECK(moved > 1000);
}
