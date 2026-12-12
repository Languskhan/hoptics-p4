# MeshCore core + chat layer + SX1262 wrapper (MIT). See SOURCE for the pinned commit.
file(GLOB MC_SRCS "src/*.cpp" "src/helpers/*.cpp" "src/helpers/radiolib/*.cpp" "lib/ed25519/*.c")
idf_component_register(SRCS ${MC_SRCS}
                       INCLUDE_DIRS "src" "lib/ed25519"
                       REQUIRES compat rweather_crypto jgromes__radiolib)
target_compile_options(${COMPONENT_LIB} PRIVATE -w -include Arduino.h)   # upstream builds with -w; Arduino.h is implicit there
