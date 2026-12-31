# libg2flash: Nord Modular G2 OS image verifier (BOOT_128.bin-exact NMG2 + LZO1X)
# and USB Update Mode protocol framing/parsing. Pure C++20 with zero external
# dependencies so it compiles cleanly for macOS, Windows, Linux, iPadOS, and Android.
add_library(g2flash STATIC
  src/nmg2.cpp
  src/protocol.cpp
)
target_include_directories(g2flash PUBLIC include)
set_target_properties(g2flash PROPERTIES POSITION_INDEPENDENT_CODE ON)
