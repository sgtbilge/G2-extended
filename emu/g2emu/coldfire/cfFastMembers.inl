// Members of coldfire::Cpu added by G2fresh (cfFast.h), declared inside the class. Defined in cfFast.inl.

		// step() with its body inlined into run()
		G2_CF_INLINE uint32_t stepInline();

		// ---- the chain: the frequent instructions, each a function that ends in the next one (cfFast.inl) ----
		//
		// What changes with every instruction is passed along, in registers: the opcode; the PC of the instruction, as
		// an offset into the RAM window; the account (below); and the condition codes, as the last result (N is its top
		// bit, Z whether it is 0: a byte or word result shifted up) and the X, V and C bits as SR has them.
		// Returns false where the instruction is not one for the chain (nothing of it has been done then).
#define G2_CF_ARGS Cpu& _c, uint32_t G2_CF_REF _op, uint32_t G2_CF_REF _pc, uint64_t G2_CF_REF _acct, uint32_t G2_CF_REF _nz, uint32_t G2_CF_REF _xvc
#define G2_CF_PASS _c, _op, _pc, _acct, _nz, _xvc
		using ChainHandler = bool (*)(G2_CF_ARGS);

		// The account: instructions in the upper half; in the lower one cycles, from a start that sets bit 31 when the
		// chain has used up what it was given
		static constexpr uint64_t g_oneInstruction = uint64_t(1) << 32;
		static constexpr uint32_t g_acctDone = 0x80000000u;

		void runChain(uint64_t _cycleLimit);
		static bool leaveChain(G2_CF_ARGS);
		static bool chOther(G2_CF_ARGS);

		// _i, an effective address as an index 0-11: modes 0-6, then mode 7 with register 0-4 (absolute word, absolute
		// long, PC + d16, PC + index, immediate)
		template<uint32_t I, uint32_t Bytes> G2_CF_INLINE static bool chAddress(const Cpu& _c, uint32_t _reg, uint32_t& _next, uint32_t& _addr);
		template<uint32_t I, uint32_t Bytes> G2_CF_INLINE static void chStep(Cpu& _c, uint32_t _reg);
		template<uint32_t I, uint32_t Bytes> G2_CF_INLINE static void chUnstep(Cpu& _c, uint32_t _reg);
		template<uint32_t Bytes> G2_CF_INLINE static bool chLoad(const Cpu& _c, uint32_t _addr, uint32_t& _value, uint32_t& _cycles);
		template<uint32_t Bytes> G2_CF_INLINE static bool chStore(Cpu& _c, uint32_t _addr, uint32_t _value, uint32_t& _cycles);
		template<uint32_t I, uint32_t Bytes> G2_CF_INLINE static bool chRead(Cpu& _c, uint32_t _reg, uint32_t& _next, uint32_t& _value, uint32_t& _cycles);
		template<uint32_t I> G2_CF_INLINE static bool chTarget(const Cpu& _c, uint32_t _reg, uint32_t& _next, uint32_t& _addr);
		template<uint32_t Cc> G2_CF_INLINE static bool chCondition(uint32_t _nz, uint32_t _xvc);
		G2_CF_INLINE static uint32_t chAdd(uint32_t _src, uint32_t _dst, uint32_t& _nz, uint32_t& _xvc);
		G2_CF_INLINE static uint32_t chSub(uint32_t _src, uint32_t _dst, uint32_t& _nz, uint32_t& _xvc);
		G2_CF_INLINE static void chCompare(uint32_t _src, uint32_t _dst, uint32_t& _nz, uint32_t& _xvc);
		template<uint32_t Op> G2_CF_INLINE static uint32_t chAlu(uint32_t _src, uint32_t _dst, uint32_t& _nz, uint32_t& _xvc);

		// (named as the general handlers of cfCpu.cpp)
		template<uint32_t Bytes, uint32_t Src, uint32_t Dst> static bool chMove(G2_CF_ARGS);
		template<uint32_t Bytes, uint32_t Src> static bool chMovea(G2_CF_ARGS);
		template<uint32_t Bytes, uint32_t I> static bool chClr(G2_CF_ARGS);
		template<uint32_t Bytes, uint32_t I> static bool chTst(G2_CF_ARGS);
		template<uint32_t Op, uint32_t I> static bool chAluToReg(G2_CF_ARGS);
		template<uint32_t Op, uint32_t I> static bool chAluToMem(G2_CF_ARGS);
		template<uint32_t Op> static bool chAluImm(G2_CF_ARGS);
		template<bool Sub, uint32_t I> static bool chAddaSuba(G2_CF_ARGS);
		template<uint32_t I> static bool chCmpa(G2_CF_ARGS);
		template<bool Sub, uint32_t I> static bool chAddqSubq(G2_CF_ARGS);
		template<uint32_t I> static bool chLea(G2_CF_ARGS);
		template<uint32_t I> static bool chPea(G2_CF_ARGS);
		template<uint32_t I> static bool chJsr(G2_CF_ARGS);
		template<uint32_t I> static bool chJmp(G2_CF_ARGS);
		template<uint32_t Cc, uint32_t Disp> static bool chBcc(G2_CF_ARGS);
		template<uint32_t Cc> static bool chScc(G2_CF_ARGS);
		template<bool Left, bool Logical, bool InReg> static bool chShift(G2_CF_ARGS);
		template<uint32_t Type, bool InReg, uint32_t I> static bool chBit(G2_CF_ARGS);
		template<bool Signed, uint32_t I> static bool chMulW(G2_CF_ARGS);
		template<uint32_t I> static bool chMulL(G2_CF_ARGS);
		template<bool ToMem, uint32_t I> static bool chMovem(G2_CF_ARGS);
		template<uint32_t Kind> static bool chExt(G2_CF_ARGS);
		static bool chMoveq(G2_CF_ARGS);
		static bool chSwap(G2_CF_ARGS);
		static bool chNotL(G2_CF_ARGS);
		static bool chNegL(G2_CF_ARGS);
		static bool chLink(G2_CF_ARGS);
		static bool chUnlk(G2_CF_ARGS);
		static bool chRts(G2_CF_ARGS);
		static bool chNop(G2_CF_ARGS);
		void buildChainTable();
