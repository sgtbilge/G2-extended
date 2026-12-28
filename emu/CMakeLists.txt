# Experiments toward running the G2's own DSP code (see
# re/notes/g2-hardware-and-emulation.md). Off by default: built with
# -DG2_BUILD_EMU=ON. Uses Gearmulator's DSP56300 emulator (GPL-3.0), fetched at
# a pinned commit; nothing from Clavia is in the repository: the tools read the
# user's own firmware (tools/firmware/).
include(FetchContent)
FetchContent_Declare(dsp56300
  GIT_REPOSITORY https://github.com/dsp56300/dsp56300.git
  GIT_TAG 123804394c1669847962a808e39f69e83c2752a9
  GIT_SUBMODULES source/asmjit)
FetchContent_GetProperties(dsp56300)
if(NOT dsp56300_POPULATED)
  FetchContent_Populate(dsp56300)
endif()

# The library runs one engine per build: the JIT where it has one (g_useJIT, from g_jitSupported),
# otherwise the interpreter (or with DSP56K_FORCE_INTERPRETER). Calling the interpreter in a build
# that has the JIT mixes the two, which the library does not support (its maintainer, 2026-10-23):
# interrupts still run on the JIT, which lost the interpreter's pending condition codes (re/notes/
# g2-hardware-and-emulation.md 3.8), and cycles are not counted. g2emu runs on the JIT only. An
# earlier edit here flushed the condition codes before an interrupt; a build folder that still has
# it gets the library's own file back.
set(_dsp_cpp ${dsp56300_SOURCE_DIR}/source/dsp56kEmu/dsp.cpp)
file(READ ${_dsp_cpp} _dsp_src)
if(_dsp_src MATCHES "G2FRESH: flush the lazy CCR")
  string(REPLACE "			updateDirtyCCR();  // G2FRESH: flush the lazy CCR before the JIT stacks SR\n" ""
                 _dsp_unpatched "${_dsp_src}")
  file(WRITE ${_dsp_cpp} "${_dsp_unpatched}")
endif()

# A fix, for GCC: on x86-64 outside Windows the library lists no callee-saved XMM registers as
# `JitReg128 g_nonVolatileXMMs[] = {}`, a zero-size array GCC rejects (clang accepts it). An empty std::array
# works with every use (range-for in jit.cpp's static_asserts and in jitstackhelper.cpp). Idempotent.
set(_jit_regs ${dsp56300_SOURCE_DIR}/source/dsp56kEmu/jitregtypes.h)
file(READ ${_jit_regs} _jit_regs_src)
if(NOT _jit_regs_src MATCHES "G2FRESH: empty std::array")
  string(REPLACE "static constexpr JitReg128 g_nonVolatileXMMs[] = {};"
                 "static constexpr std::array<JitReg128, 0> g_nonVolatileXMMs{};  // G2FRESH: empty std::array (GCC)"
                 _jit_regs_patched "${_jit_regs_src}")
  string(REPLACE "#include \"jittypes.h\"" "#include \"jittypes.h\"\n\n#include <array>" _jit_regs_patched "${_jit_regs_patched}")
  if(_jit_regs_patched STREQUAL _jit_regs_src)
    message(FATAL_ERROR "dsp56300: could not apply the zero-size array fix to ${_jit_regs}")
  endif()
  file(WRITE ${_jit_regs} "${_jit_regs_patched}")
endif()

# Edits a fetched file: every "from" text is replaced by the "to" text after it. Once per file (an edited one has the
# word G2FRESH in it); configure fails if an anchor is missing (a new pin).
function(g2_patch_file _file)
  file(READ ${_file} _src)
  if(_src MATCHES "G2FRESH")
    return()
  endif()
  string(REPLACE "\r\n" "\n" _src "${_src}")  # git on Windows may check the library out with CRLF; the texts have LF
  math(EXPR _last "${ARGC} - 1")
  foreach(_i RANGE 1 ${_last} 2)
    math(EXPR _j "${_i} + 1")
    set(_from "${ARGV${_i}}")
    set(_to "${ARGV${_j}}")
    string(FIND "${_src}" "${_from}" _pos)
    if(_pos EQUAL -1)
      message(FATAL_ERROR "g2_patch_file: anchor not found in ${_file}: ${_from}")
    endif()
    string(REPLACE "${_from}" "${_to}" _src "${_src}")
  endforeach()
  file(WRITE ${_file} "${_src}")
endfunction()

# A speed-up (G2FRESH) that changes nothing the DSP computes (re/notes/g2-hardware-and-emulation.md 3.9.7): the G2's
# OS moves every slot of the DSPs' serial audio with line transfers between the ESAI's data registers and X or Y
# memory, and the library's DMA took each word of them through its general path (address space, peripheral range,
# external bus and address mode, all over again), the largest single cost of a light patch. Such a line now goes in
# one piece (DmaChannel::execEsaiLine, g2emu/dsp56300/dmaEsaiLine.inl, which says when); every other transfer takes the
# library's path as before. Dma::m_esaiLines turns it off and counts it, for the test that compares the two
# (tests/test_dsp_dma.cpp).
g2_patch_file(${dsp56300_SOURCE_DIR}/source/dsp56kEmu/dma.h
  "		bool execTransfer();
"
  "		bool execTransfer();
		bool execEsaiLine(bool& _blockEnd);	// G2FRESH: emu/g2emu/dsp56300/dmaEsaiLine.inl
"
  "		void removeTriggerTarget(const DmaChannel* _channel);

	private:
"
  "		void removeTriggerTarget(const DmaChannel* _channel);

		// G2FRESH: the direct path for lines between an ESAI and memory: whether it is used, and the lines it moved
		struct EsaiLines { bool enabled = true; uint64_t moved = 0; } m_esaiLines;

	private:
")
g2_patch_file(${dsp56300_SOURCE_DIR}/source/dsp56kEmu/dma.cpp
  "	bool DmaChannel::execTransfer()
	{
"
  "#include \"dmaEsaiLine.inl\"  // G2FRESH: emu/g2emu/dsp56300

	bool DmaChannel::execTransfer()
	{
		if(bool blockEnd; execEsaiLine(blockEnd))	// G2FRESH
			return blockEnd;

")

# Link-time optimisation in Release for the emulator's libraries (dsp56300's, asmjit, the ColdFire core, g2emu), where
# the compiler has it: small functions of one file run in the inner loops of another (Esai::readRX in the DMA, the DSP's
# peripherals in g2emu). The plugin itself has it from juce_recommended_lto_flags; the library's own build files have
# it too, except with GCC, but we don't use those. A policy: asmjit asks for a CMake older than the property.
# Only with the compilers CI builds with: Clang elsewhere than on a Mac needs a linker plugin or lld for every program
# that links these libraries, which the check below (one program that is itself built this way) does not tell.
set(G2_EMU_LTO OFF)
if(CMAKE_CXX_COMPILER_ID MATCHES "^(AppleClang|GNU|MSVC)$")
  include(CheckIPOSupported)
  check_ipo_supported(RESULT G2_EMU_LTO LANGUAGES CXX)
endif()
if(NOT G2_EMU_LTO)
  message(STATUS "g2emu: no link-time optimisation with this compiler")
endif()
# Profile-guided optimisation of the same libraries, a local opt-in: the profile comes from running Clavia's OS on the
# user's own computer (tools/firmware/g2emupgo.py), which CI cannot do, so released builds do not have it. GENERATE
# builds programs that count what runs; USE compiles with the merged counts. Clang only. Off, nothing changes.
set(G2_EMU_PGO OFF CACHE STRING "Profile-guided optimisation of the emulator: OFF, GENERATE or USE (Clang)")
set_property(CACHE G2_EMU_PGO PROPERTY STRINGS OFF GENERATE USE)
set(G2_EMU_PGO_PROFILE "" CACHE FILEPATH "The .profdata for G2_EMU_PGO=USE")
if(G2_EMU_PGO)
  if(NOT CMAKE_CXX_COMPILER_ID MATCHES "^(AppleClang|Clang)$")
    message(FATAL_ERROR "G2_EMU_PGO=${G2_EMU_PGO} needs Clang or AppleClang, not ${CMAKE_CXX_COMPILER_ID}")
  endif()
  if(G2_EMU_PGO STREQUAL "GENERATE")
    set(G2_EMU_PGO_FLAGS -fprofile-instr-generate)
  elseif(G2_EMU_PGO STREQUAL "USE")
    get_filename_component(_profile "${G2_EMU_PGO_PROFILE}" ABSOLUTE BASE_DIR ${PROJECT_SOURCE_DIR})
    if(G2_EMU_PGO_PROFILE STREQUAL "" OR NOT EXISTS "${_profile}" OR IS_DIRECTORY "${_profile}")
      message(FATAL_ERROR "G2_EMU_PGO=USE needs G2_EMU_PGO_PROFILE, a .profdata file (tools/firmware/g2emupgo.py "
        "makes one); not found: '${G2_EMU_PGO_PROFILE}'")
    endif()
    # The profile's hash as a definition, so that a new profile under the old name compiles everything again. A profile
    # that no longer fits the code is the compiler's warning (profile-instr-out-of-date), which a fresh profile gives
    # too for a few inline functions; code that the training did not run is not worth one.
    file(SHA256 "${_profile}" _profile_hash)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_profile}")
    set(G2_EMU_PGO_FLAGS "-fprofile-instr-use=${_profile}" -Wno-profile-instr-unprofiled
      -DG2_EMU_PGO_PROFILE_HASH=${_profile_hash})
  else()
    message(FATAL_ERROR "G2_EMU_PGO is OFF, GENERATE or USE, not '${G2_EMU_PGO}'")
  endif()
  message(STATUS "g2emu: profile-guided optimisation, ${G2_EMU_PGO}")
endif()
function(g2_emu_pgo)
  if(NOT G2_EMU_PGO)
    return()
  endif()
  foreach(_t ${ARGN})
    target_compile_options(${_t} PRIVATE ${G2_EMU_PGO_FLAGS})
    if(G2_EMU_PGO STREQUAL "GENERATE")
      target_link_options(${_t} PUBLIC -fprofile-instr-generate)  # the profiling runtime, for what links it
    endif()
  endforeach()
endfunction()

set(CMAKE_POLICY_DEFAULT_CMP0069 NEW)
function(g2_emu_lto)
  if(G2_EMU_LTO)
    set_target_properties(${ARGN} PROPERTIES INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
  endif()
endfunction()

if(NOT TARGET dsp56kEmu)
  # Only the libraries: the emulator, its base and asmjit (not its tests or tools).
  set(ASMJIT_STATIC TRUE)
  add_subdirectory(${dsp56300_SOURCE_DIR}/source/asmjit ${dsp56300_BINARY_DIR}/asmjit EXCLUDE_FROM_ALL)
  add_subdirectory(${dsp56300_SOURCE_DIR}/source/dsp56kBase ${dsp56300_BINARY_DIR}/dsp56kBase EXCLUDE_FROM_ALL)
  # dsp56kEmu links its JIT profiling helper (Intel's ITT API) on Windows and Linux; the library's top-level
  # CMakeLists adds it, which we skip.
  if(WIN32 OR (UNIX AND NOT APPLE))
    add_subdirectory(${dsp56300_SOURCE_DIR}/source/vtuneSdk ${dsp56300_BINARY_DIR}/vtuneSdk EXCLUDE_FROM_ALL)
  endif()
  add_subdirectory(${dsp56300_SOURCE_DIR}/source/dsp56kEmu ${dsp56300_BINARY_DIR}/dsp56kEmu EXCLUDE_FROM_ALL)
  target_include_directories(dsp56kEmu PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/g2emu/dsp56300)  # G2FRESH: dmaEsaiLine.inl
  # g2emu goes into the plugin, a shared library
  foreach(_t asmjit dsp56kBase dsp56kEmu vtuneSdk)
    if(TARGET ${_t})
      set_target_properties(${_t} PROPERTIES POSITION_INDEPENDENT_CODE ON)
    endif()
  endforeach()
  g2_emu_lto(asmjit dsp56kBase dsp56kEmu)
  g2_emu_pgo(asmjit dsp56kBase dsp56kEmu)
  # What links them (the plugin, the tools, the tests) generates the code: with GCC on several cores instead of one,
  # with MSVC without its linker starting again to do it. Apple's linker needs no flag.
  if(G2_EMU_LTO AND MSVC)
    target_link_options(dsp56kEmu INTERFACE $<$<CONFIG:Release>:/LTCG>)
  elseif(G2_EMU_LTO AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_GREATER_EQUAL 10.1)
    target_link_options(dsp56kEmu INTERFACE $<$<CONFIG:Release>:-flto=auto>)
  endif()
endif()

# The research tools below (3.5-3.8, the Python emulator; g2emu replaced them) step the interpreter in
# this build that has the JIT, which the library does not support (above): their cycle counts do not
# advance, and in g2dspbridge a conditional right after an interrupt can go the wrong way (3.8.2).
# g2dspframe and g2dsppoc run frame code without interrupts.

# g2dsppoc: runs one DSP fragment of the G2 OS on the emulated DSP56300.
add_executable(g2dsppoc dsppoc/g2dsppoc.cpp)
target_include_directories(g2dsppoc PRIVATE ${dsp56300_SOURCE_DIR}/source)
target_link_libraries(g2dsppoc PRIVATE dsp56kEmu)
target_compile_features(g2dsppoc PRIVATE cxx_std_17)
target_compile_definitions(g2dsppoc PRIVATE _USE_MATH_DEFINES)  # M_PI with MSVC

# g2dspbridge: a C interface to emulated DSP56367s for tools/firmware/g2hostemu.py
# (the ColdFire OS in Unicorn drives them through their HDI08 host ports).
add_library(g2dspbridge SHARED dspbridge/g2dspbridge.cpp)
target_include_directories(g2dspbridge PRIVATE ${dsp56300_SOURCE_DIR}/source)
target_link_libraries(g2dspbridge PRIVATE dsp56kEmu)
target_compile_features(g2dspbridge PRIVATE cxx_std_17)

# g2protobridge: G2fresh's protocol client (proto/) behind a C interface, so that
# g2hostemu.py can connect it to the emulated G2's USB chip.
add_library(g2protobridge SHARED protobridge/g2protobridge.cpp)
target_link_libraries(g2protobridge PRIVATE g2proto)
target_compile_features(g2protobridge PRIVATE cxx_std_20)

# g2dspframe: runs one DSP's per-frame program offline from the memories
# g2hostemu.py dumps after a patch upload, one sample per frame.
add_executable(g2dspframe dspframe/g2dspframe.cpp)
target_include_directories(g2dspframe PRIVATE ${dsp56300_SOURCE_DIR}/source)
target_link_libraries(g2dspframe PRIVATE dsp56kEmu)
target_compile_features(g2dspframe PRIVATE cxx_std_17)
target_compile_definitions(g2dspframe PRIVATE _USE_MATH_DEFINES)  # M_PI with MSVC

# ---------------------------------------------------------------------------------------------------------------
# g2emu: the real-time C++ emulator of the whole G2 (re/notes/g2-hardware-and-emulation.md 3.9): the user's own OS
# on Gearmulator's ColdFire core, the board's hardware, four DSP56367s on dsp56300's JIT, USB and MIDI.
#
# Gearmulator's ColdFire core (source/cpu/coldfire/cfCpu.*, GPL-3.0, https://github.com/dsp56300/gearmulator) is
# fetched file by file at a pinned commit: the repository's archive is 160 MB and we need two files of it.
set(G2_GEARMULATOR_COMMIT fd3777fb63ecd6d4697706dfb3d4ada97953454f)
set(_gm_raw https://raw.githubusercontent.com/dsp56300/gearmulator/${G2_GEARMULATOR_COMMIT}/source/cpu/coldfire)
FetchContent_Declare(gm_cfcpu_cpp URL ${_gm_raw}/cfCpu.cpp DOWNLOAD_NO_EXTRACT TRUE
  URL_HASH SHA256=ea959630200344fe9e419868d8950a14c8edc0124c5ce5c4195c6dfc8128ba51)
FetchContent_Declare(gm_cfcpu_h URL ${_gm_raw}/cfCpu.h DOWNLOAD_NO_EXTRACT TRUE
  URL_HASH SHA256=5852758e419fc6174bf4074df1c078b0c023cd5ce0584286c59b9bfef8df2e89)
foreach(_gm gm_cfcpu_cpp gm_cfcpu_h)
  FetchContent_GetProperties(${_gm})
  if(NOT ${_gm}_POPULATED)
    FetchContent_Populate(${_gm})
  endif()
endforeach()
# laid out as Gearmulator has them (#include "coldfire/cfCpu.h")
set(_cf_dir ${CMAKE_CURRENT_BINARY_DIR}/gearmulator/coldfire)
configure_file(${gm_cfcpu_cpp_SOURCE_DIR}/cfCpu.cpp ${_cf_dir}/cfCpu.cpp COPYONLY)
configure_file(${gm_cfcpu_h_SOURCE_DIR}/cfCpu.h ${_cf_dir}/cfCpu.h COPYONLY)

# Speed-ups (G2FRESH), none of which changes what the core computes (re/notes/g2-hardware-and-emulation.md 3.9.7):
# * a window of plain RAM (the G2's SDRAM, where the OS runs) that the core fetches from, reads and writes directly
#   instead of through the virtual Bus calls; everything else still goes to the bus;
# * Cpu::run(), the stepping loop inside the core, and the bus's wait cycles in a field of the core
#   (m_g2WaitCycles) instead of a virtual call per instruction;
# * the frequent instructions, as long as they touch only registers and that window, in a chain of specialised handlers
#   (operand size and address mode as template arguments) that hand each other the PC, the condition codes and the
#   counts in registers; the core's own handlers do the rest, with the address decoding and memory access helpers
#   inlined: g2emu/coldfire/cfFast*.
# Edits the copies above with g2_patch_file.
g2_patch_file(${_cf_dir}/cfCpu.h
  "#include <functional>"
  "#include <functional>

#include \"cfFast.h\"  // G2FRESH: emu/g2emu/coldfire"
  "		uint32_t step();"
  "		uint32_t step();

		// G2FRESH: steps until the cycle count reaches _cycleLimit, _stop is set (by the bus), or the core stops or halts.
		// getInstructionPC() is right while an instruction accesses the bus, but not after run() nor in an interrupt
		// acknowledge: the chain (cfFast.inl) does not keep it.
		void run(uint64_t _cycleLimit, const bool& _stop);

		// G2FRESH: bus wait cycles, added by the bus while an instruction runs and taken by the core at its end, as
		// Bus::consumeWaitCycles (a virtual call per instruction) returns them
		uint32_t m_g2WaitCycles = 0;"
  "		void buildTable();"
  "		void buildTable();
#include \"cfFastMembers.inl\"  // G2FRESH"
  "		void push32(uint32_t _value);"
  "		G2_CF_INLINE void push32(uint32_t _value);"
  "		uint32_t pop32();"
  "		G2_CF_INLINE uint32_t pop32();"
  "		uint32_t controlAddress(uint32_t _mode, uint32_t _reg);"
  "		G2_CF_INLINE uint32_t controlAddress(uint32_t _mode, uint32_t _reg);"
  "		void jump(uint32_t _target);"
  "		G2_CF_INLINE void jump(uint32_t _target);"
  "		bool testCondition(uint32_t _cc) const;"
  "		G2_CF_INLINE bool testCondition(uint32_t _cc) const;"
  "		uint32_t add(uint32_t _src, uint32_t _dst, bool _withX);"
  "		G2_CF_INLINE uint32_t add(uint32_t _src, uint32_t _dst, bool _withX);"
  "		uint32_t sub(uint32_t _src, uint32_t _dst, bool _withX);"
  "		G2_CF_INLINE uint32_t sub(uint32_t _src, uint32_t _dst, bool _withX);"
  "		void cmp(uint32_t _src, uint32_t _dst);"
  "		G2_CF_INLINE void cmp(uint32_t _src, uint32_t _dst);"
  "		uint16_t fetch16();"
  "		G2_CF_INLINE uint16_t fetch16();"
  "		uint32_t fetch32();"
  "		G2_CF_INLINE uint32_t fetch32();"
  "		uint32_t read(uint32_t _addr, Size _size);"
  "		G2_CF_INLINE uint32_t read(uint32_t _addr, Size _size);"
  "		void write(uint32_t _addr, uint32_t _value, Size _size);"
  "		G2_CF_INLINE void write(uint32_t _addr, uint32_t _value, Size _size);"
  "		Ea decodeEa(uint32_t _mode, uint32_t _reg, Size _size);"
  "		G2_CF_INLINE Ea decodeEa(uint32_t _mode, uint32_t _reg, Size _size);"
  "		uint32_t readEa(const Ea& _ea, Size _size);"
  "		G2_CF_INLINE uint32_t readEa(const Ea& _ea, Size _size);"
  "		void writeEa(const Ea& _ea, uint32_t _value, Size _size);"
  "		G2_CF_INLINE void writeEa(const Ea& _ea, uint32_t _value, Size _size);"
  "		static uint32_t eaClass(uint32_t _mode, uint32_t _reg);"
  "		G2_CF_INLINE static uint32_t eaClass(uint32_t _mode, uint32_t _reg);"
  "		void setNZ(uint32_t _result, Size _size);"
  "		G2_CF_INLINE void setNZ(uint32_t _result, Size _size);"
  "		void setLogicFlags(uint32_t _result, Size _size);"
  "		G2_CF_INLINE void setLogicFlags(uint32_t _result, Size _size);"
  "		void setUnimplementedCallback(UnimplementedCallback _cb)"
  "		// G2FRESH: plain RAM at [_base, _base + _size) that is accessed directly, not through the bus
		void setFastMemory(uint8_t* _mem, const uint32_t _base, const uint32_t _size)
		{
			m_fastMem = _mem; m_fastBase = _base;
			m_fastEnd2 = _size >= 2 ? _size - 1 : 0; m_fastEnd4 = _size >= 4 ? _size - 3 : 0;
			m_chainEnd = _size >= 16 ? _size - 12 : 0;
		}

		// G2FRESH: how many of the instructions ran in the chain (cfFast.inl)
		uint64_t getChainedCount() const { return m_chained; }

		void setUnimplementedCallback(UnimplementedCallback _cb)"
  "		Bus& m_bus;"
  "		Bus& m_bus;
		uint8_t* m_fastMem = nullptr;	// G2FRESH: see setFastMemory
		uint32_t m_fastBase = 0, m_fastEnd2 = 0, m_fastEnd4 = 0, m_chainEnd = 0;	// (m_chainEnd: for the chain's opcodes)
		uint64_t m_chainAcct = 0, m_chained = 0;
		uint16_t fast16(const uint32_t _o) const { return loadBe16(m_fastMem + _o); }
		uint32_t fast32(const uint32_t _o) const { return loadBe32(m_fastMem + _o); }"
  "		std::array<Handler, 65536> m_table{};"
  "		std::array<Handler, 65536> m_table{};
		std::array<ChainHandler, 65536> m_chain{};	// G2FRESH: cfFastMembers.inl")
g2_patch_file(${_cf_dir}/cfCpu.cpp
  "		buildTable();
"
  "		buildTable();
		buildChainTable();
"
  "	uint32_t Cpu::step()
	{"
  "	uint32_t Cpu::step()
	{
		return stepInline();
	}

	uint32_t Cpu::stepInline()
	{"
  "m_cycles += m_bus.consumeWaitCycles();"
  "m_cycles += m_g2WaitCycles; m_g2WaitCycles = 0;"
  "		read(addr + 4, Size::Long);
		m_cycles += 5;
	}
}"
  "		read(addr + 4, Size::Long);
		m_cycles += 5;
	}
}

#include \"cfFast.inl\"  // G2FRESH
"
  "		const uint16_t w = m_bus.fetch16(m_pc);"
  "		const uint32_t fo = m_pc - m_fastBase;
		const uint16_t w = fo < m_fastEnd2 ? fast16(fo) : m_bus.fetch16(m_pc);"
  "			return m_bus.read8(_addr);"
  "			if(_addr - m_fastBase < m_fastEnd2) return m_fastMem[_addr - m_fastBase];
			return m_bus.read8(_addr);"
  "			return m_bus.read16(_addr);"
  "			if(_addr - m_fastBase < m_fastEnd2) return fast16(_addr - m_fastBase);
			return m_bus.read16(_addr);"
  "			return m_bus.read32(_addr);"
  "			if(_addr - m_fastBase < m_fastEnd4) return fast32(_addr - m_fastBase);
			return m_bus.read32(_addr);"
  "			m_bus.write8(_addr, static_cast<uint8_t>(_value));"
  "			if(_addr - m_fastBase < m_fastEnd2) { m_fastMem[_addr - m_fastBase] = static_cast<uint8_t>(_value); break; }
			m_bus.write8(_addr, static_cast<uint8_t>(_value));"
  "			m_bus.write16(_addr, static_cast<uint16_t>(_value));"
  "			if(_addr - m_fastBase < m_fastEnd2) { m_fastMem[_addr - m_fastBase] = static_cast<uint8_t>(_value >> 8); m_fastMem[_addr - m_fastBase + 1] = static_cast<uint8_t>(_value); break; }
			m_bus.write16(_addr, static_cast<uint16_t>(_value));"
  "			m_bus.write32(_addr, _value);"
  "			if(_addr - m_fastBase < m_fastEnd4) { uint8_t* p = m_fastMem + (_addr - m_fastBase); p[0] = static_cast<uint8_t>(_value >> 24); p[1] = static_cast<uint8_t>(_value >> 16); p[2] = static_cast<uint8_t>(_value >> 8); p[3] = static_cast<uint8_t>(_value); break; }
			m_bus.write32(_addr, _value);")
add_library(g2coldfire STATIC ${_cf_dir}/cfCpu.cpp)
target_include_directories(g2coldfire SYSTEM PUBLIC ${CMAKE_CURRENT_BINARY_DIR}/gearmulator ${CMAKE_CURRENT_SOURCE_DIR}/g2emu/coldfire)
target_compile_features(g2coldfire PUBLIC cxx_std_20)
# Hidden symbols: GCC refuses to force-inline a function another module could interpose (-fPIC), as the core's fast
# path asks (always_inline fetch16 & co.).
set_target_properties(g2coldfire PROPERTIES POSITION_INDEPENDENT_CODE ON CXX_VISIBILITY_PRESET hidden
  VISIBILITY_INLINES_HIDDEN ON)
g2_emu_lto(g2coldfire)
g2_emu_pgo(g2coldfire)
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
  target_compile_options(g2coldfire PRIVATE -fno-semantic-interposition)
endif()
if(NOT MSVC)
  target_compile_options(g2coldfire PRIVATE -w)
endif()

add_library(g2emu STATIC
  g2emu/src/firmware.cpp
  g2emu/src/hw.cpp
  g2emu/src/dsp.cpp
  g2emu/src/machine.cpp
  g2emu/src/panel.cpp
  g2emu/src/runner.cpp
  g2emu/src/speedtest.cpp)
target_include_directories(g2emu PUBLIC g2emu/include)
target_include_directories(g2emu SYSTEM PRIVATE ${dsp56300_SOURCE_DIR}/source)
target_link_libraries(g2emu PUBLIC g2proto g2clavia PRIVATE g2coldfire dsp56kEmu)  # g2clavia: the .dmg
target_compile_features(g2emu PUBLIC cxx_std_20)
set_target_properties(g2emu PROPERTIES POSITION_INDEPENDENT_CODE ON)
g2_emu_lto(g2emu)
g2_emu_pgo(g2emu)

# g2emurun: boots the user's firmware, connects our protocol client, uploads patches, plays notes, records the DACs
# and reports the speed (the firmware-gated check of the whole machine).
add_executable(g2emurun g2emu/tools/g2emurun.cpp)
target_link_libraries(g2emurun PRIVATE g2emu)
set(G2_DSP56300_SOURCE_DIR ${dsp56300_SOURCE_DIR} PARENT_SCOPE)
