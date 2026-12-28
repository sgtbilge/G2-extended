// G2fresh's speed-up to dsp56300's DMA (emu/CMakeLists.txt puts it into dma.cpp, before DmaChannel::execTransfer).
//
// One line between the data registers of an ESAI (two-dimensional: the next register for each word, the offset
// register at the end of the line) and X or Y memory (post-increment), which is how the G2's OS moves all its serial
// audio. It does what execTransfer does for that shape word by word, with the questions that have the same answer for
// every word of the line asked once. Returns false, with nothing done, for every other transfer, and wherever the
// general path would do more than read a register and write a word (or the other way around). What it relies on there:
// * the peripherals' read and write of an ESAI data register are Esai::readRX and writeTX and nothing else; neither
//   starts a DMA transfer or raises an interrupt, so nothing can come between the words of a line;
// * below the bridged memory X and Y are plain arrays: no program memory to report to the JIT, no address translation
//   (DSP56K_AAR_TRANSLATE is off), no debugger that watches the accesses (DSP56300_DEBUGGER is 0).
bool DmaChannel::execEsaiLine(bool& _blockEnd)
{
	constexpr TWord shape = (1 << D3d) | (7 << Dtm0);
	if((m_dcr & shape) != (static_cast<TWord>(TransferMode::LineTriggerRequestClearDE) << Dtm0) || !m_dma.m_esaiLines.enabled)
		return false;

	const auto agmS = getSourceAddressGenMode();
	const auto agmD = getDestinationAddressGenMode();
	const auto receive = agmS <= AddressGenMode::DualCounterDOR3 && agmD == AddressGenMode::SingleCounterApostInc;

	// not DOR1 as the destination's: the general path has a loop of its own for it, which leaves other counters behind
	// at the end of a block
	if(!receive && !(agmS == AddressGenMode::SingleCounterApostInc && agmD <= AddressGenMode::DualCounterDOR3 && agmD != AddressGenMode::DualCounterDOR1))
		return false;

	// a 56303 has other registers at these addresses (its ESSI1's RX where RX0 is)
	if(g_useAARTranslate || DSP56300_DEBUGGER || m_peripherals.getType() != PeripheralType::Peripherals56362)
		return false;

	auto& dsp = m_peripherals.getDSP();

	// 16 bit compatibility mode moves the peripherals' addresses; a device on the external bus wants to see the writes
	if(dsp.sr_test(SR_SC) || dsp.getExternalBusDevice())
		return false;

	// X: the ESAI. Y: ESAI_1, if this chip is a 56367
	const auto areaS = getSourceSpace();
	const auto areaD = getDestinationSpace();
	const auto esaiArea = receive ? areaS : areaD;
	const auto memArea = receive ? areaD : areaS;

	if((esaiArea != MemArea_X && esaiArea != MemArea_Y) || (memArea != MemArea_X && memArea != MemArea_Y))
		return false;

	auto& periph = static_cast<Peripherals56362&>(m_peripherals);
	Esai* esai = &periph.getEsai();
	if(esaiArea == MemArea_Y)
	{
		auto* periphY = periph.getPeripherals56367();
		if(!periphY || dsp.getPeriph(MemArea_Y) != periphY)
			return false;
		esai = &periphY->getEsai();
	}

	// all of the line in data registers of the ESAI, and in memory that is X's or Y's own
	auto& mem = dsp.memory();
	const TWord count = m_dcol + 1;
	const TWord memEnd = (std::min)(static_cast<TWord>(XIO_Reserved_High_First), (std::min)(mem.sizeXY(), mem.getBridgedMemoryAddress()));
	auto& regAddr = receive ? m_dsr : m_ddr;
	auto& memAddr = receive ? m_ddr : m_dsr;
	const TWord rx0 = esaiArea == MemArea_X ? TWord(Esai::M_RX0) : TWord(Esai::M_RX0_1);
	const TWord tx0 = esaiArea == MemArea_X ? TWord(Esai::M_TX0) : TWord(Esai::M_TX0_1);
	const TWord regCount = receive ? Audio::RxRegisterCount : Audio::TxRegisterCount;
	const TWord reg = regAddr - (receive ? rx0 : tx0);

	if(reg >= regCount || count > regCount - reg || memAddr >= memEnd || count > memEnd - memAddr)
		return false;

	auto* data = mem.getMemAreaPtr(memArea) + memAddr;

	if(receive)
	{
		// memory keeps 24 bits of what the host gave the receiver, as Memory::dspWrite does
		for(TWord i = 0; i < count; ++i)
			data[i] = esai->readRX(reg + i) & 0xffffff;
	}
	else
	{
		for(TWord i = 0; i < count; ++i)
			esai->writeTX(reg + i, data[i]);
	}

	regAddr = (regAddr + count - 1 + m_dma.getDOR(static_cast<TWord>(receive ? agmS : agmD))) & 0xffffff;
	memAddr = (memAddr + count) & 0xffffff;

	m_dcol = m_dcolInit;
	_blockEnd = m_dcoh == 0;
	if(_blockEnd)
		m_dcoh = m_dcohInit;
	else
		--m_dcoh;

	++m_dma.m_esaiLines.moved;
	return true;
}
