// G2fresh's speed-ups to Gearmulator's ColdFire core: definitions (see cfFast.h), included at the end of cfCpu.cpp.
//
// The chain. The general handlers in cfCpu.cpp keep the machine's state in the Cpu object and return to step(), which
// looks after interrupts, tracing, faults and the bus's wait states around every instruction. Hardly any instruction
// needs that: those below only touch registers and the window of plain RAM, cannot fault, and leave SR's upper byte
// alone, so nothing step() looks for can come up between them. They run one after the other with the PC, the condition
// codes and the counts in registers. Everything else (another instruction, an address outside the window, a jump to an
// odd address, an index word that is a fault) is left to step(): a handler finds that out before it has changed
// anything. Whether the operands, the results and the timing are those of the general handlers:
// tests/test_g2emu.cpp steps both.

#include <algorithm>
#include <cstddef>
#include <utility>

namespace coldfire
{
	namespace
	{
		constexpr uint32_t g_eaIndices = 12;
		uint32_t eaIndex(const uint32_t _op)
		{
			const uint32_t mode = (_op >> 3) & 7;
			return mode < 7 ? mode : 7 + (_op & 7);  // >= g_eaIndices: none
		}
		// Cpu::eaClass by index: 0 register or immediate, 1 memory, 2 indexed memory
		constexpr uint32_t eaClassOf(const uint32_t _i) { return _i <= 1 || _i == 11 ? 0 : (_i == 6 || _i == 10 ? 2 : 1); }
		constexpr bool isMemory(const uint32_t _i) { return _i >= 2 && _i <= 10; }

		template<std::size_t N, typename F> void staticFor(F&& _f)
		{
			[&]<std::size_t... I>(std::index_sequence<I...>) { (_f(std::integral_constant<std::size_t, I>{}), ...); }(std::make_index_sequence<N>{});
		}

		// a result as the chain keeps it for N and Z
		template<uint32_t Bytes> constexpr uint32_t nzOf(const uint32_t _v) { return _v << (32 - 8 * Bytes); }

		constexpr uint32_t signExtend16(const uint32_t _v) { return static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(_v))); }
		constexpr uint32_t signExtend8(const uint32_t _v) { return static_cast<uint32_t>(static_cast<int32_t>(static_cast<int8_t>(_v))); }

		// the two-operand instructions of chAlu
		enum AluOp : uint32_t { AluOr, AluAnd, AluEor, AluAdd, AluSub, AluCmp };
	}

	// The end of a handler: the next instruction at offset _n of the window, _k cycles later. The window's last bytes are
	// left to step(), so that an instruction's further words need no check.
#ifdef G2_CF_TAIL
#define G2_CF_NEXT(_n, _k) \
	do \
	{ \
		_pc = (_n); \
		_acct += g_oneInstruction + (_k); \
		if((_acct & g_acctDone) || _pc >= _c.m_chainEnd) \
			return leaveChain(G2_CF_PASS); \
		_op = loadBe16(_c.m_fastMem + _pc); \
		G2_CF_TAIL return _c.m_chain[_op](G2_CF_PASS); \
	} while(0)
#define G2_CF_OTHER return leaveChain(G2_CF_PASS)
#else
#define G2_CF_NEXT(_n, _k) \
	do \
	{ \
		_pc = (_n); \
		_acct += g_oneInstruction + (_k); \
		return true; \
	} while(0)
#define G2_CF_OTHER return false
#endif
	// a word or long of the instruction, at offset _o of the window
#define G2_CF_WORD(_o) loadBe16(_c.m_fastMem + (_o))
#define G2_CF_LONG(_o) loadBe32(_c.m_fastMem + (_o))

	bool Cpu::leaveChain(G2_CF_ARGS)
	{
		_c.m_pc = _pc + _c.m_fastBase;
		_c.m_sr = static_cast<uint16_t>((_c.m_sr & 0xff00) | _xvc | (_nz >> 31 ? SrN : 0) | (_nz ? 0 : SrZ));
		_c.m_chainAcct = _acct;
		return false;
	}

	bool Cpu::chOther(G2_CF_ARGS)
	{
		G2_CF_OTHER;
	}

	void Cpu::runChain(const uint64_t _cycleLimit)
	{
		uint32_t pc = m_pc - m_fastBase;
		if(pc >= m_chainEnd)
			return;
		const auto budget = static_cast<uint32_t>(std::min<uint64_t>(_cycleLimit - m_totalCycles, 0x40000000));
		const uint32_t from = g_acctDone - budget;
		uint64_t acct = from;
		uint32_t nz = (m_sr & SrZ) ? 0 : (m_sr & SrN) ? 0x80000000u : 1;
		uint32_t xvc = m_sr & (SrX | SrV | SrC);
		uint32_t op = loadBe16(m_fastMem + pc);
#ifdef G2_CF_TAIL
		m_chain[op](*this, op, pc, acct, nz, xvc);
#else
		while(m_chain[op](*this, op, pc, acct, nz, xvc) && !(acct & g_acctDone) && pc < m_chainEnd)
			op = loadBe16(m_fastMem + pc);
		leaveChain(*this, op, pc, acct, nz, xvc);
#endif
		m_totalCycles += static_cast<uint32_t>(m_chainAcct) - from;
		m_instructionCount += m_chainAcct >> 32;
		m_chained += m_chainAcct >> 32;
	}

	// ---- operands ----

	// The address of a memory operand; _next moves past its words. The register of (An)+ and -(An) moves in chStep, once
	// the instruction is certain to run.
	template<uint32_t I, uint32_t Bytes>
	bool Cpu::chAddress(const Cpu& _c, const uint32_t _reg, uint32_t& _next, uint32_t& _addr)
	{
		if constexpr(I == 2 || I == 3)
		{
			_addr = _c.m_a[_reg];
		}
		else if constexpr(I == 4)
		{
			_addr = _c.m_a[_reg] - Bytes;
		}
		else if constexpr(I == 5)
		{
			_addr = _c.m_a[_reg] + signExtend16(G2_CF_WORD(_next));
			_next += 2;
		}
		else if constexpr(I == 7)
		{
			_addr = signExtend16(G2_CF_WORD(_next));
			_next += 2;
		}
		else if constexpr(I == 8)
		{
			_addr = G2_CF_LONG(_next);
			_next += 4;
		}
		else if constexpr(I == 9)
		{
			_addr = _c.m_fastBase + _next + signExtend16(G2_CF_WORD(_next));
			_next += 2;
		}
		else
		{
			static_assert(I == 6 || I == 10);
			// as indexedAddress(): a long index with a scale of 1, 2 or 4, else an address error
			const uint32_t ext = G2_CF_WORD(_next);
			if((ext & 0x0900) != 0x0800 || (ext & 0x0600) == 0x0600)
				return false;
			const uint32_t index = (ext & 0x8000) ? _c.m_a[(ext >> 12) & 7] : _c.m_d[(ext >> 12) & 7];
			_addr = (I == 6 ? _c.m_a[_reg] : _c.m_fastBase + _next) + signExtend8(ext) + (index << ((ext >> 9) & 3));
			_next += 2;
		}
		return true;
	}

	template<uint32_t I, uint32_t Bytes>
	void Cpu::chStep(Cpu& _c, const uint32_t _reg)
	{
		if constexpr(I == 3) _c.m_a[_reg] += Bytes;
		if constexpr(I == 4) _c.m_a[_reg] -= Bytes;
	}

	template<uint32_t I, uint32_t Bytes>
	void Cpu::chUnstep(Cpu& _c, const uint32_t _reg)
	{
		if constexpr(I == 3) _c.m_a[_reg] -= Bytes;
		if constexpr(I == 4) _c.m_a[_reg] += Bytes;
	}

	// As read() and write(), with the cycles of a misaligned operand, but only in the window
	template<uint32_t Bytes>
	bool Cpu::chLoad(const Cpu& _c, const uint32_t _addr, uint32_t& _value, uint32_t& _cycles)
	{
		const uint32_t o = _addr - _c.m_fastBase;
		if(o >= _c.m_fastEnd4)
			return false;
		const uint8_t* const p = _c.m_fastMem + o;
		if constexpr(Bytes == 1)
		{
			_value = *p;
		}
		else if constexpr(Bytes == 2)
		{
			_value = loadBe16(p);
			_cycles += (_addr & 1) * 2;
		}
		else
		{
			_value = loadBe32(p);
			if(_addr & 3)
				_cycles += (_addr & 1) ? 3 : 2;
		}
		return true;
	}

	template<uint32_t Bytes>
	bool Cpu::chStore(Cpu& _c, const uint32_t _addr, const uint32_t _value, uint32_t& _cycles)
	{
		const uint32_t o = _addr - _c.m_fastBase;
		if(o >= _c.m_fastEnd4)
			return false;
		uint8_t* const p = _c.m_fastMem + o;
		if constexpr(Bytes == 1)
		{
			*p = static_cast<uint8_t>(_value);
		}
		else if constexpr(Bytes == 2)
		{
			storeBe16(p, static_cast<uint16_t>(_value));
			_cycles += _addr & 1;
		}
		else
		{
			storeBe32(p, _value);
			if(_addr & 3)
				_cycles += (_addr & 1) ? 2 : 1;
		}
		return true;
	}

	// A source operand, with (An)+ or -(An) done. The upper bits of a byte or word from a register are not cleared.
	template<uint32_t I, uint32_t Bytes>
	bool Cpu::chRead(Cpu& _c, const uint32_t _reg, uint32_t& _next, uint32_t& _value, uint32_t& _cycles)
	{
		if constexpr(I == 0)
		{
			_value = _c.m_d[_reg];
		}
		else if constexpr(I == 1)
		{
			_value = _c.m_a[_reg];
		}
		else if constexpr(I == 11)
		{
			_value = Bytes == 4 ? G2_CF_LONG(_next) : G2_CF_WORD(_next);
			_next += Bytes == 4 ? 4 : 2;
		}
		else
		{
			uint32_t addr;
			if(!chAddress<I, Bytes>(_c, _reg, _next, addr))
				return false;
			if(!chLoad<Bytes>(_c, addr, _value, _cycles))
				return false;
			chStep<I, Bytes>(_c, _reg);
		}
		return true;
	}

	// The address of LEA, PEA, JSR, JMP and MOVEM
	template<uint32_t I>
	bool Cpu::chTarget(const Cpu& _c, const uint32_t _reg, uint32_t& _next, uint32_t& _addr)
	{
		return chAddress<I, 4>(_c, _reg, _next, _addr);
	}

	// ---- condition codes ----

	template<uint32_t Cc>
	bool Cpu::chCondition(const uint32_t _nz, const uint32_t _xvc)
	{
		const bool c = (_xvc & SrC) != 0;
		const bool v = (_xvc & SrV) != 0;
		const bool z = _nz == 0;
		const bool n = (_nz >> 31) != 0;
		if constexpr(Cc == 0x0) return true;
		else if constexpr(Cc == 0x1) return false;
		else if constexpr(Cc == 0x2) return !c && !z;
		else if constexpr(Cc == 0x3) return c || z;
		else if constexpr(Cc == 0x4) return !c;
		else if constexpr(Cc == 0x5) return c;
		else if constexpr(Cc == 0x6) return !z;
		else if constexpr(Cc == 0x7) return z;
		else if constexpr(Cc == 0x8) return !v;
		else if constexpr(Cc == 0x9) return v;
		else if constexpr(Cc == 0xa) return !n;
		else if constexpr(Cc == 0xb) return n;
		else if constexpr(Cc == 0xc) return n == v;
		else if constexpr(Cc == 0xd) return n != v;
		else if constexpr(Cc == 0xe) return !z && n == v;
		else return z || n != v;
	}

	uint32_t Cpu::chAdd(const uint32_t _src, const uint32_t _dst, uint32_t& _nz, uint32_t& _xvc)
	{
		const uint32_t r = _src + _dst;
		_xvc = (r < _src ? SrC | SrX : 0) | ((~(_src ^ _dst) & (_src ^ r)) >> 31) * SrV;
		return _nz = r;
	}

	uint32_t Cpu::chSub(const uint32_t _src, const uint32_t _dst, uint32_t& _nz, uint32_t& _xvc)
	{
		const uint32_t r = _dst - _src;
		_xvc = (_dst < _src ? SrC | SrX : 0) | (((_src ^ _dst) & (_dst ^ r)) >> 31) * SrV;
		return _nz = r;
	}

	void Cpu::chCompare(const uint32_t _src, const uint32_t _dst, uint32_t& _nz, uint32_t& _xvc)
	{
		const uint32_t r = _dst - _src;
		_xvc = (_xvc & SrX) | (_dst < _src ? SrC : 0) | (((_src ^ _dst) & (_dst ^ r)) >> 31) * SrV;
		_nz = r;
	}

	template<uint32_t Op>
	uint32_t Cpu::chAlu(const uint32_t _src, const uint32_t _dst, uint32_t& _nz, uint32_t& _xvc)
	{
		if constexpr(Op == AluAdd)
			return chAdd(_src, _dst, _nz, _xvc);
		else if constexpr(Op == AluSub)
			return chSub(_src, _dst, _nz, _xvc);
		else
		{
			_xvc &= SrX;
			return _nz = Op == AluOr ? _src | _dst : Op == AluAnd ? _src & _dst : _src ^ _dst;
		}
	}

	// ---- the handlers ----

	template<uint32_t Bytes, uint32_t Src, uint32_t Dst>
	bool Cpu::chMove(G2_CF_ARGS)
	{
		constexpr uint32_t srcClass = eaClassOf(Src), dstClass = eaClassOf(Dst);
		uint32_t cycles = Src == 11 ? (dstClass == 0 ? 1 : (Bytes == 4 ? 2 : 3))
			: srcClass == 0 ? (dstClass == 2 ? 2 : 1)
			: (Bytes == 4 ? 2 : 3) + (srcClass == 2 || dstClass == 2 ? 1 : 0);

		uint32_t next = _pc + 2, v;
		const uint32_t src = _op & 7, dst = (_op >> 9) & 7;
		if(!chRead<Src, Bytes>(_c, src, next, v, cycles))
			G2_CF_OTHER;
		if constexpr(Dst == 0)
		{
			constexpr uint32_t mask = sizeMask(Bytes);
			_c.m_d[dst] = (_c.m_d[dst] & ~mask) | (v & mask);
		}
		else
		{
			uint32_t addr;
			if(!chAddress<Dst, Bytes>(_c, dst, next, addr) || !chStore<Bytes>(_c, addr, v, cycles))
			{
				chUnstep<Src, Bytes>(_c, src);
				G2_CF_OTHER;
			}
			chStep<Dst, Bytes>(_c, dst);
		}
		_nz = nzOf<Bytes>(v);
		_xvc &= SrX;
		G2_CF_NEXT(next, cycles);
	}

	template<uint32_t Bytes, uint32_t Src>
	bool Cpu::chMovea(G2_CF_ARGS)
	{
		uint32_t next = _pc + 2, v, cycles = eaClassOf(Src) == 0 ? 1 : (Bytes == 2 ? 3 : 2) + (eaClassOf(Src) == 2 ? 1 : 0);
		if(!chRead<Src, Bytes>(_c, _op & 7, next, v, cycles))
			G2_CF_OTHER;
		_c.m_a[(_op >> 9) & 7] = Bytes == 2 ? signExtend16(v) : v;
		G2_CF_NEXT(next, cycles);
	}

	template<uint32_t Bytes, uint32_t I>
	bool Cpu::chClr(G2_CF_ARGS)
	{
		uint32_t next = _pc + 2, cycles = eaClassOf(I) == 2 ? 2 : 1;
		const uint32_t reg = _op & 7;
		if constexpr(I == 0)
		{
			_c.m_d[reg] &= ~sizeMask(Bytes);
		}
		else
		{
			uint32_t addr;
			if(!chAddress<I, Bytes>(_c, reg, next, addr) || !chStore<Bytes>(_c, addr, 0, cycles))
				G2_CF_OTHER;
			chStep<I, Bytes>(_c, reg);
		}
		_nz = 0;
		_xvc &= SrX;
		G2_CF_NEXT(next, cycles);
	}

	template<uint32_t Bytes, uint32_t I>
	bool Cpu::chTst(G2_CF_ARGS)
	{
		uint32_t next = _pc + 2, v, cycles = eaClassOf(I) == 0 ? 1 : (Bytes == 4 ? 2 : 3) + (eaClassOf(I) == 2 ? 1 : 0);
		if(!chRead<I, Bytes>(_c, _op & 7, next, v, cycles))
			G2_CF_OTHER;
		_nz = nzOf<Bytes>(v);
		_xvc &= SrX;
		G2_CF_NEXT(next, cycles);
	}

	// <ea>,Dn: OR, AND, ADD, SUB, CMP
	template<uint32_t Op, uint32_t I>
	bool Cpu::chAluToReg(G2_CF_ARGS)
	{
		uint32_t next = _pc + 2, v, cycles = aluCycles(eaClassOf(I), false);
		if(!chRead<I, 4>(_c, _op & 7, next, v, cycles))
			G2_CF_OTHER;
		uint32_t& d = _c.m_d[(_op >> 9) & 7];
		uint32_t nz = _nz, xvc = _xvc;
		if constexpr(Op == AluCmp)
			chCompare(v, d, nz, xvc);
		else
			d = chAlu<Op>(v, d, nz, xvc);
		_nz = nz;
		_xvc = xvc;
		G2_CF_NEXT(next, cycles);
	}

	// Dn,<ea>: OR, AND, EOR, ADD, SUB (to a data register: EOR only)
	template<uint32_t Op, uint32_t I>
	bool Cpu::chAluToMem(G2_CF_ARGS)
	{
		const uint32_t d = _c.m_d[(_op >> 9) & 7], reg = _op & 7;
		uint32_t next = _pc + 2, nz = _nz, xvc = _xvc, cycles = I == 0 ? 1 : aluCycles(eaClassOf(I), true);
		if constexpr(I == 0)
		{
			_c.m_d[reg] = chAlu<Op>(d, _c.m_d[reg], nz, xvc);
		}
		else
		{
			uint32_t addr, v;
			if(!chAddress<I, 4>(_c, reg, next, addr) || !chLoad<4>(_c, addr, v, cycles))
				G2_CF_OTHER;
			chStore<4>(_c, addr, chAlu<Op>(d, v, nz, xvc), cycles);
			chStep<I, 4>(_c, reg);
		}
		_nz = nz;
		_xvc = xvc;
		G2_CF_NEXT(next, cycles);
	}

	// #<data>,Dn
	template<uint32_t Op>
	bool Cpu::chAluImm(G2_CF_ARGS)
	{
		const uint32_t v = G2_CF_LONG(_pc + 2);
		uint32_t& d = _c.m_d[_op & 7];
		uint32_t nz = _nz, xvc = _xvc;
		if constexpr(Op == AluCmp)
			chCompare(v, d, nz, xvc);
		else
			d = chAlu<Op>(v, d, nz, xvc);
		_nz = nz;
		_xvc = xvc;
		G2_CF_NEXT(_pc + 6, 1);
	}

	template<bool Sub, uint32_t I>
	bool Cpu::chAddaSuba(G2_CF_ARGS)
	{
		uint32_t next = _pc + 2, v, cycles = aluCycles(eaClassOf(I), false);
		if(!chRead<I, 4>(_c, _op & 7, next, v, cycles))
			G2_CF_OTHER;
		uint32_t& a = _c.m_a[(_op >> 9) & 7];
		a = Sub ? a - v : a + v;
		G2_CF_NEXT(next, cycles);
	}

	template<uint32_t I>
	bool Cpu::chCmpa(G2_CF_ARGS)
	{
		uint32_t next = _pc + 2, v, cycles = aluCycles(eaClassOf(I), false);
		if(!chRead<I, 4>(_c, _op & 7, next, v, cycles))
			G2_CF_OTHER;
		uint32_t nz = _nz, xvc = _xvc;
		chCompare(v, _c.m_a[(_op >> 9) & 7], nz, xvc);
		_nz = nz;
		_xvc = xvc;
		G2_CF_NEXT(next, cycles);
	}

	template<bool Sub, uint32_t I>
	bool Cpu::chAddqSubq(G2_CF_ARGS)
	{
		const uint32_t q = (((_op >> 9) - 1) & 7) + 1, reg = _op & 7;  // 0 stands for 8
		uint32_t next = _pc + 2, cycles = eaClassOf(I) == 0 ? 1 : (eaClassOf(I) == 2 ? 4 : 3);
		if constexpr(I == 1)
		{
			_c.m_a[reg] = Sub ? _c.m_a[reg] - q : _c.m_a[reg] + q;  // no condition codes
		}
		else
		{
			uint32_t nz = _nz, xvc = _xvc;
			if constexpr(I == 0)
			{
				_c.m_d[reg] = chAlu<Sub ? AluSub : AluAdd>(q, _c.m_d[reg], nz, xvc);
			}
			else
			{
				uint32_t addr, v;
				if(!chAddress<I, 4>(_c, reg, next, addr) || !chLoad<4>(_c, addr, v, cycles))
					G2_CF_OTHER;
				chStore<4>(_c, addr, chAlu<Sub ? AluSub : AluAdd>(q, v, nz, xvc), cycles);
				chStep<I, 4>(_c, reg);
			}
			_nz = nz;
			_xvc = xvc;
		}
		G2_CF_NEXT(next, cycles);
	}

	template<uint32_t I>
	bool Cpu::chLea(G2_CF_ARGS)
	{
		uint32_t next = _pc + 2, addr;
		if(!chTarget<I>(_c, _op & 7, next, addr))
			G2_CF_OTHER;
		_c.m_a[(_op >> 9) & 7] = addr;
		G2_CF_NEXT(next, eaClassOf(I) == 2 ? 2 : 1);
	}

	template<uint32_t I>
	bool Cpu::chPea(G2_CF_ARGS)
	{
		uint32_t next = _pc + 2, addr, cycles = eaClassOf(I) == 2 ? 3 : 2;
		if(!chTarget<I>(_c, _op & 7, next, addr) || !chStore<4>(_c, _c.m_a[7] - 4, addr, cycles))
			G2_CF_OTHER;
		_c.m_a[7] -= 4;
		G2_CF_NEXT(next, cycles);
	}

	template<uint32_t I>
	bool Cpu::chJsr(G2_CF_ARGS)
	{
		uint32_t next = _pc + 2, addr, cycles = eaClassOf(I) == 2 ? 4 : 3;
		if(!chTarget<I>(_c, _op & 7, next, addr) || (addr & 1) || !chStore<4>(_c, _c.m_a[7] - 4, next + _c.m_fastBase, cycles))
			G2_CF_OTHER;
		_c.m_a[7] -= 4;
		G2_CF_NEXT(addr - _c.m_fastBase, cycles);
	}

	template<uint32_t I>
	bool Cpu::chJmp(G2_CF_ARGS)
	{
		uint32_t next = _pc + 2, addr;
		if(!chTarget<I>(_c, _op & 7, next, addr) || (addr & 1))
			G2_CF_OTHER;
		G2_CF_NEXT(addr - _c.m_fastBase, eaClassOf(I) == 2 ? 4 : 3);
	}

	bool Cpu::chRts(G2_CF_ARGS)
	{
		uint32_t pc, cycles = 5;
		if(!chLoad<4>(_c, _c.m_a[7], pc, cycles) || (pc & 1))
			G2_CF_OTHER;
		_c.m_a[7] += 4;
		G2_CF_NEXT(pc - _c.m_fastBase, cycles);
	}

	// Disp: 0 an 8-bit displacement in the opcode, 1 a 16-bit one (opcode byte $00), 2 a 32-bit one (opcode byte $FF)
	template<uint32_t Cc, uint32_t Disp>
	bool Cpu::chBcc(G2_CF_ARGS)
	{
		const uint32_t next = _pc + (Disp == 0 ? 2 : Disp == 1 ? 4 : 6);
		const uint32_t disp = Disp == 0 ? signExtend8(_op) : Disp == 1 ? signExtend16(G2_CF_WORD(_pc + 2)) : G2_CF_LONG(_pc + 2);
		const uint32_t target = _pc + 2 + disp;

		if constexpr(Cc == 1)
		{
			// BSR
			uint32_t cycles = 3;
			if(((target + _c.m_fastBase) & 1) || !chStore<4>(_c, _c.m_a[7] - 4, next + _c.m_fastBase, cycles))
				G2_CF_OTHER;
			_c.m_a[7] -= 4;
			G2_CF_NEXT(target, cycles);
		}
		else
		{
			const uint32_t backward = disp >> 31;
			if(chCondition<Cc>(_nz, _xvc))
			{
				if((target + _c.m_fastBase) & 1)
					G2_CF_OTHER;
				G2_CF_NEXT(target, Cc == 0 ? 2 : 3 - backward);
			}
			G2_CF_NEXT(next, 1 + 2 * backward);
		}
	}

	template<uint32_t Cc>
	bool Cpu::chScc(G2_CF_ARGS)
	{
		uint32_t& d = _c.m_d[_op & 7];
		d = (d & 0xffffff00) | (chCondition<Cc>(_nz, _xvc) ? 0xff : 0x00);
		G2_CF_NEXT(_pc + 2, 1);
	}

	bool Cpu::chMoveq(G2_CF_ARGS)
	{
		_nz = signExtend8(_op);
		_c.m_d[(_op >> 9) & 7] = _nz;
		_xvc &= SrX;
		G2_CF_NEXT(_pc + 2, 1);
	}

	bool Cpu::chSwap(G2_CF_ARGS)
	{
		uint32_t& d = _c.m_d[_op & 7];
		_nz = d = (d << 16) | (d >> 16);
		_xvc &= SrX;
		G2_CF_NEXT(_pc + 2, 1);
	}

	bool Cpu::chNotL(G2_CF_ARGS)
	{
		uint32_t& d = _c.m_d[_op & 7];
		_nz = d = ~d;
		_xvc &= SrX;
		G2_CF_NEXT(_pc + 2, 1);
	}

	bool Cpu::chNegL(G2_CF_ARGS)
	{
		uint32_t& d = _c.m_d[_op & 7];
		uint32_t nz = 0, xvc = 0;
		d = chSub(d, 0, nz, xvc);
		_nz = nz;
		_xvc = xvc;
		G2_CF_NEXT(_pc + 2, 1);
	}

	// Kind: 0 EXT.W, 1 EXT.L, 2 EXTB.L
	template<uint32_t Kind>
	bool Cpu::chExt(G2_CF_ARGS)
	{
		uint32_t& d = _c.m_d[_op & 7];
		if constexpr(Kind == 0)
		{
			const uint32_t w = signExtend8(d) & 0xffff;
			d = (d & 0xffff0000) | w;
			_nz = nzOf<2>(w);
		}
		else
		{
			_nz = d = Kind == 1 ? signExtend16(d) : signExtend8(d);
		}
		_xvc &= SrX;
		G2_CF_NEXT(_pc + 2, 1);
	}

	template<bool Left, bool Logical, bool InReg>
	bool Cpu::chShift(G2_CF_ARGS)
	{
		uint32_t& d = _c.m_d[_op & 7];
		const uint32_t count = InReg ? _c.m_d[(_op >> 9) & 7] & 63 : (((_op >> 9) - 1) & 7) + 1;
		if(InReg && count == 0)
		{
			// the condition codes of the value, but X stays
			_nz = d;
			_xvc &= SrX;
			G2_CF_NEXT(_pc + 2, 1);
		}
		// the operand in 64 bits with room for the last bit shifted out; a count over 33 is like 33
		const uint32_t n = InReg && count > 33 ? 33 : count;
		uint32_t r, carry;
		if constexpr(Left)
		{
			const uint64_t w = static_cast<uint64_t>(d) << n;
			r = static_cast<uint32_t>(w);
			carry = static_cast<uint32_t>(w >> 32) & 1;
		}
		else
		{
			const uint64_t w = Logical ? static_cast<uint64_t>(d) << 1 : static_cast<uint64_t>(static_cast<int64_t>(static_cast<int32_t>(d)) * 2);
			const uint64_t s = Logical ? w >> n : static_cast<uint64_t>(static_cast<int64_t>(w) >> n);
			r = static_cast<uint32_t>(s >> 1);
			carry = static_cast<uint32_t>(s) & 1;
		}
		_nz = d = r;
		_xvc = carry * (SrX | SrC);
		G2_CF_NEXT(_pc + 2, 1);
	}

	// BTST, BCHG, BCLR, BSET (Type 0-3) with the bit number in the next word or a register. They change Z alone; the
	// chain cannot say N and Z at once.
	template<uint32_t Type, bool InReg, uint32_t I>
	bool Cpu::chBit(G2_CF_ARGS)
	{
		const uint32_t reg = _op & 7;
		uint32_t next = _pc + (InReg ? 2 : 4);
		const uint32_t bit = InReg ? _c.m_d[(_op >> 9) & 7] : G2_CF_WORD(_pc + 2);
		uint32_t v, addr = 0, cycles;
		if constexpr(I == 0)
		{
			v = _c.m_d[reg];
			cycles = InReg || Type != 0 ? 2 : 1;
		}
		else
		{
			cycles = (Type == 0 ? 3 : 4) + (eaClassOf(I) == 2 ? 1 : 0);
			if constexpr(I == 11)
			{
				v = G2_CF_WORD(next) & 0xff;
				next += 2;
			}
			else
			{
				if(!chAddress<I, 1>(_c, reg, next, addr) || !chLoad<1>(_c, addr, v, cycles))
					G2_CF_OTHER;
			}
		}
		const uint32_t mask = 1u << (bit & (I == 0 ? 31 : 7));
		const bool z = !(v & mask);
		if(z && (_nz >> 31))
			G2_CF_OTHER;
		if constexpr(Type != 0)
		{
			v = Type == 1 ? v ^ mask : Type == 2 ? v & ~mask : v | mask;
			if constexpr(I == 0)
				_c.m_d[reg] = v;
			else
				chStore<1>(_c, addr, v, cycles);
		}
		chStep<I, 1>(_c, reg);
		_nz = z ? 0 : _nz ? _nz : 1;
		G2_CF_NEXT(next, cycles);
	}

	template<bool Signed, uint32_t I>
	bool Cpu::chMulW(G2_CF_ARGS)
	{
		uint32_t next = _pc + 2, v, cycles = eaClassOf(I) == 0 ? 9 : (eaClassOf(I) == 2 ? 12 : 11);
		if(!chRead<I, 2>(_c, _op & 7, next, v, cycles))
			G2_CF_OTHER;
		uint32_t& d = _c.m_d[(_op >> 9) & 7];
		_nz = d = Signed ? signExtend16(v) * signExtend16(d) : (v & 0xffff) * (d & 0xffff);
		_xvc &= SrX;
		G2_CF_NEXT(next, cycles);
	}

	template<uint32_t I>
	bool Cpu::chMulL(G2_CF_ARGS)
	{
		uint32_t next = _pc + 4, v, cycles = eaClassOf(I) == 0 ? 18 : 20;
		const uint32_t ext = G2_CF_WORD(_pc + 2);
		if(!chRead<I, 4>(_c, _op & 7, next, v, cycles))
			G2_CF_OTHER;
		uint32_t& d = _c.m_d[(ext >> 12) & 7];
		_nz = d = v * d;
		_xvc &= SrX;
		G2_CF_NEXT(next, cycles);
	}

	template<bool ToMem, uint32_t I>
	bool Cpu::chMovem(G2_CF_ARGS)
	{
		uint32_t next = _pc + 4, addr;
		uint32_t mask = G2_CF_WORD(_pc + 2);
		if(!chTarget<I>(_c, _op & 7, next, addr))
			G2_CF_OTHER;
		// all of it in the window, the last of 16 longs included
		const uint32_t o = addr - _c.m_fastBase;
		if(o >= _c.m_fastEnd4 || _c.m_fastEnd4 - o <= 60)
			G2_CF_OTHER;
		uint8_t* p = _c.m_fastMem + o;
		const auto count = static_cast<uint32_t>(std::popcount(mask));
		const uint32_t misaligned = (addr & 1) ? (ToMem ? 2 : 3) : (addr & 2) ? (ToMem ? 1 : 2) : 0;
		for(; mask; mask &= mask - 1, p += 4)
		{
			const auto i = static_cast<uint32_t>(std::countr_zero(mask));
			uint32_t& r = i < 8 ? _c.m_d[i] : _c.m_a[i - 8];
			if constexpr(ToMem)
				storeBe32(p, r);
			else
				r = loadBe32(p);
		}
		G2_CF_NEXT(next, 1 + count * (1 + misaligned));
	}

	bool Cpu::chLink(G2_CF_ARGS)
	{
		const uint32_t reg = _op & 7, sp = _c.m_a[7] - 4;
		uint32_t cycles = 2;
		if(!chStore<4>(_c, sp, reg == 7 ? sp : _c.m_a[reg], cycles))
			G2_CF_OTHER;
		_c.m_a[reg] = sp;
		_c.m_a[7] = sp + signExtend16(G2_CF_WORD(_pc + 2));
		G2_CF_NEXT(_pc + 4, cycles);
	}

	bool Cpu::chUnlk(G2_CF_ARGS)
	{
		const uint32_t reg = _op & 7, sp = _c.m_a[reg];
		uint32_t v, cycles = 2;
		if(!chLoad<4>(_c, sp, v, cycles))
			G2_CF_OTHER;
		_c.m_a[7] = sp + 4;
		_c.m_a[reg] = v;
		G2_CF_NEXT(_pc + 2, cycles);
	}

	bool Cpu::chNop(G2_CF_ARGS)
	{
		G2_CF_NEXT(_pc + 2, 3);
	}

	// ---- the dispatch table ----

	// A handler of the chain only where buildTable() has the general handler of the same instruction (so an opcode with
	// an effective address the instruction does not take is illegal here too).
	void Cpu::buildChainTable()
	{
		using ByEa = std::array<ChainHandler, g_eaIndices>;
		// _f(index) for every effective address; null where the instruction has no such operand
		const auto perEa = [](auto&& _f)
		{
			ByEa t{};
			staticFor<g_eaIndices>([&](auto i) { t[decltype(i)::value] = _f(i); });
			return t;
		};
		// The constants are taken from the parameters' types in the innermost lambda: MSVC does not see a constexpr
		// local of an enclosing lambda there.
#define G2_CF_I static_cast<uint32_t>(decltype(i)::value)
		// every effective address, those in memory or a data register, and the control modes
#define G2_CF_ANY(...) perEa([](auto i) -> ChainHandler { return &Cpu::__VA_ARGS__; })
#define G2_CF_DATA(...) perEa([](auto i) -> ChainHandler { if constexpr(G2_CF_I == 0 || isMemory(G2_CF_I)) return &Cpu::__VA_ARGS__; else return nullptr; })
#define G2_CF_ALTERABLE(...) perEa([](auto i) -> ChainHandler { if constexpr(G2_CF_I <= 8) return &Cpu::__VA_ARGS__; else return nullptr; })
#define G2_CF_CONTROL(...) perEa([](auto i) -> ChainHandler { if constexpr(isMemory(G2_CF_I) && G2_CF_I != 3 && G2_CF_I != 4) return &Cpu::__VA_ARGS__; else return nullptr; })

		static const auto moves = []
		{
			std::array<std::array<std::array<ChainHandler, 9>, g_eaIndices>, 4> t{};  // [line][source][destination]
			staticFor<3>([&](auto l)
			{
				staticFor<g_eaIndices>([&](auto s)
				{
					staticFor<9>([&](auto d)
					{
						constexpr uint32_t line = static_cast<uint32_t>(decltype(l)::value) + 1;
						constexpr uint32_t src = static_cast<uint32_t>(decltype(s)::value);
						constexpr uint32_t dst = static_cast<uint32_t>(decltype(d)::value);
						if constexpr(dst != 1)
							t[line][src][dst] = &Cpu::chMove<line == 1 ? 1 : line == 3 ? 2 : 4, src, dst>;
					});
				});
			});
			return t;
		}();
		static const std::array<ByEa, 2> moveas = {G2_CF_ANY(chMovea<4, G2_CF_I>), G2_CF_ANY(chMovea<2, G2_CF_I>)};
		static const std::array<ByEa, 3> clrs = {G2_CF_DATA(chClr<1, G2_CF_I>), G2_CF_DATA(chClr<2, G2_CF_I>), G2_CF_DATA(chClr<4, G2_CF_I>)};
		static const std::array<ByEa, 3> tsts = {G2_CF_ANY(chTst<1, G2_CF_I>), G2_CF_ANY(chTst<2, G2_CF_I>), G2_CF_ANY(chTst<4, G2_CF_I>)};
		static const std::array<ByEa, 6> toReg = {G2_CF_ANY(chAluToReg<AluOr, G2_CF_I>), G2_CF_ANY(chAluToReg<AluAnd, G2_CF_I>), ByEa{},
			G2_CF_ANY(chAluToReg<AluAdd, G2_CF_I>), G2_CF_ANY(chAluToReg<AluSub, G2_CF_I>), G2_CF_ANY(chAluToReg<AluCmp, G2_CF_I>)};
		static const std::array<ByEa, 5> toMem = {G2_CF_DATA(chAluToMem<AluOr, G2_CF_I>), G2_CF_DATA(chAluToMem<AluAnd, G2_CF_I>),
			G2_CF_DATA(chAluToMem<AluEor, G2_CF_I>), G2_CF_DATA(chAluToMem<AluAdd, G2_CF_I>), G2_CF_DATA(chAluToMem<AluSub, G2_CF_I>)};
		static const std::array<ByEa, 2> addaSuba = {G2_CF_ANY(chAddaSuba<false, G2_CF_I>), G2_CF_ANY(chAddaSuba<true, G2_CF_I>)};
		static const ByEa cmpa = G2_CF_ANY(chCmpa<G2_CF_I>);
		static const std::array<ByEa, 2> addqSubq = {G2_CF_ALTERABLE(chAddqSubq<false, G2_CF_I>), G2_CF_ALTERABLE(chAddqSubq<true, G2_CF_I>)};
		static const ByEa lea = G2_CF_CONTROL(chLea<G2_CF_I>), pea = G2_CF_CONTROL(chPea<G2_CF_I>), jsr = G2_CF_CONTROL(chJsr<G2_CF_I>), jmp = G2_CF_CONTROL(chJmp<G2_CF_I>);
		static const std::array<ByEa, 4> bitImm = {G2_CF_DATA(chBit<0, false, G2_CF_I>), G2_CF_DATA(chBit<1, false, G2_CF_I>), G2_CF_DATA(chBit<2, false, G2_CF_I>), G2_CF_DATA(chBit<3, false, G2_CF_I>)};
		static const std::array<ByEa, 4> bitReg = {perEa([](auto i) -> ChainHandler { if constexpr(G2_CF_I != 1) return &Cpu::chBit<0, true, G2_CF_I>; else return nullptr; }),
			G2_CF_DATA(chBit<1, true, G2_CF_I>), G2_CF_DATA(chBit<2, true, G2_CF_I>), G2_CF_DATA(chBit<3, true, G2_CF_I>)};
		static const std::array<ByEa, 2> mulW = {G2_CF_ANY(chMulW<false, G2_CF_I>), G2_CF_ANY(chMulW<true, G2_CF_I>)};
		static const ByEa mulL = G2_CF_ANY(chMulL<G2_CF_I>);
		static const std::array<ByEa, 2> movem = {G2_CF_CONTROL(chMovem<true, G2_CF_I>), G2_CF_CONTROL(chMovem<false, G2_CF_I>)};
#undef G2_CF_ANY
#undef G2_CF_DATA
#undef G2_CF_ALTERABLE
#undef G2_CF_CONTROL
#undef G2_CF_I
		static const auto branches = []
		{
			std::array<std::array<ChainHandler, 3>, 16> t{};  // [condition][displacement size]
			staticFor<16>([&](auto c)
			{
				constexpr uint32_t cc = static_cast<uint32_t>(decltype(c)::value);
				t[cc] = {&Cpu::chBcc<cc, 0>, &Cpu::chBcc<cc, 1>, &Cpu::chBcc<cc, 2>};
			});
			return t;
		}();
		static const auto sccs = []
		{
			std::array<ChainHandler, 16> t{};
			staticFor<16>([&](auto c) { t[decltype(c)::value] = &Cpu::chScc<static_cast<uint32_t>(decltype(c)::value)>; });
			return t;
		}();
		static constexpr ChainHandler shifts[2][2][2] =  // [left][logical][count in a register]
		{
			{{&Cpu::chShift<false, false, false>, &Cpu::chShift<false, false, true>}, {&Cpu::chShift<false, true, false>, &Cpu::chShift<false, true, true>}},
			{{&Cpu::chShift<true, false, false>, &Cpu::chShift<true, false, true>}, {&Cpu::chShift<true, true, false>, &Cpu::chShift<true, true, true>}}
		};

		for(uint32_t op = 0; op < 0x10000; ++op)
		{
			const Handler h = m_table[op];
			const uint32_t sz = (op >> 6) & 3;
			const bool bit8 = (op & 0x100) != 0;
			ChainHandler f = nullptr;

			// those without an effective address field, or with registers only
			if(h == &Cpu::opBcc) f = branches[(op >> 8) & 0xf][(op & 0xff) == 0 ? 1 : (op & 0xff) == 0xff ? 2 : 0];
			else if(h == &Cpu::opMoveq) f = &Cpu::chMoveq;
			else if(h == &Cpu::opRts) f = &Cpu::chRts;
			else if(h == &Cpu::opNop) f = &Cpu::chNop;
			else if(h == &Cpu::opSwap) f = &Cpu::chSwap;
			else if(h == &Cpu::opNotL) f = &Cpu::chNotL;
			else if(h == &Cpu::opNegL) f = &Cpu::chNegL;
			else if(h == &Cpu::opLink) f = &Cpu::chLink;
			else if(h == &Cpu::opUnlk) f = &Cpu::chUnlk;
			else if(h == &Cpu::opExt) f = (op & 0xfff8) == 0x4880 ? &Cpu::chExt<0> : (op & 0xfff8) == 0x48c0 ? &Cpu::chExt<1> : &Cpu::chExt<2>;
			else if(h == &Cpu::opScc) f = sccs[(op >> 8) & 0xf];
			else if(h == &Cpu::opShift) f = shifts[bit8][(op >> 3) & 1][(op >> 5) & 1];
			else if(h == &Cpu::opOriL) f = &Cpu::chAluImm<AluOr>;
			else if(h == &Cpu::opAndiL) f = &Cpu::chAluImm<AluAnd>;
			else if(h == &Cpu::opEoriL) f = &Cpu::chAluImm<AluEor>;
			else if(h == &Cpu::opAddiL) f = &Cpu::chAluImm<AluAdd>;
			else if(h == &Cpu::opSubiL) f = &Cpu::chAluImm<AluSub>;
			else if(h == &Cpu::opCmpiL) f = &Cpu::chAluImm<AluCmp>;
			else if(const uint32_t ea = eaIndex(op); ea < g_eaIndices)
			{
				if(h == &Cpu::opMove)
				{
					const uint32_t mode = (op >> 6) & 7;
					f = moves[op >> 12][ea][mode < 7 ? mode : 7 + ((op >> 9) & 7)];
				}
				else if(h == &Cpu::opMovea) f = moveas[(op >> 12) == 3][ea];
				else if(h == &Cpu::opClr) f = clrs[sz][ea];
				else if(h == &Cpu::opTst) f = tsts[sz][ea];
				else if(h == &Cpu::opOr) f = bit8 ? toMem[AluOr][ea] : toReg[AluOr][ea];
				else if(h == &Cpu::opLea) f = lea[ea];
				else if(h == &Cpu::opPea) f = pea[ea];
				else if(h == &Cpu::opJsr) f = jsr[ea];
				else if(h == &Cpu::opJmp) f = jmp[ea];
				else if(h == &Cpu::opAnd) f = bit8 ? toMem[AluAnd][ea] : toReg[AluAnd][ea];
				else if(h == &Cpu::opEor) f = toMem[AluEor][ea];
				else if(h == &Cpu::opAdd) f = bit8 ? toMem[AluAdd][ea] : toReg[AluAdd][ea];
				else if(h == &Cpu::opSub) f = bit8 ? toMem[AluSub][ea] : toReg[AluSub][ea];
				else if(h == &Cpu::opCmp) f = toReg[AluCmp][ea];
				else if(h == &Cpu::opCmpa) f = cmpa[ea];
				else if(h == &Cpu::opAdda) f = addaSuba[0][ea];
				else if(h == &Cpu::opSuba) f = addaSuba[1][ea];
				else if(h == &Cpu::opAddqSubq) f = addqSubq[bit8][ea];
				else if(h == &Cpu::opBitImm) f = bitImm[sz][ea];
				else if(h == &Cpu::opBitReg) f = bitReg[sz][ea];
				else if(h == &Cpu::opMulW) f = mulW[bit8][ea];
				else if(h == &Cpu::opMulL) f = mulL[ea];
				else if(h == &Cpu::opMovemToMem) f = movem[0][ea];
				else if(h == &Cpu::opMovemFromMem) f = movem[1][ea];
			}
			m_chain[op] = f ? f : &Cpu::chOther;
		}
	}

	// ---- running ----

	// As `while(m_totalCycles < _cycleLimit && !_stop && !m_stopped && !m_halted) step();`, with the chain for the
	// instructions it can do. Only what step() does can set _stop (an access to the bus), stop or halt the core, or
	// change what step() looks at before an instruction: the interrupt level and mask, the trace bit, the first
	// instruction of an exception handler. So that is looked at once before each chain.
	void Cpu::run(const uint64_t _cycleLimit, const bool& _stop)
	{
		while(m_totalCycles < _cycleLimit && !_stop && !m_stopped && !m_halted)
		{
			const bool interrupt = m_interruptLevel == 7 ? m_nmiEdge : m_interruptLevel > ((m_sr & SrIpl) >> 8);
			const bool nAndZ = (m_sr & (SrN | SrZ)) == (SrN | SrZ);	// the chain cannot say both
			if(!m_inhibitInterrupts && !interrupt && !(m_sr & SrT) && !nAndZ && !m_instructionHook)
			{
				runChain(_cycleLimit);
				if(m_totalCycles >= _cycleLimit)
					return;
			}
			stepInline();
		}
	}
}
