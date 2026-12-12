# rweather Crypto subset (MIT, github.com/rweather/arduinolibs): AES-128, SHA-256/512, Ed25519, Curve25519.
# Built on its portable C++ path (ESP32 is not defined), same algorithms MeshCore uses on every board.
idf_component_register(SRCS "AES128.cpp" "AESCommon.cpp" "BlockCipher.cpp" "Crypto.cpp" "Hash.cpp"
                            "SHA256.cpp" "SHA512.cpp" "Ed25519.cpp" "Curve25519.cpp" "BigNumberUtil.cpp"
                       INCLUDE_DIRS "." "utility")
target_compile_options(${COMPONENT_LIB} PRIVATE -w)   # upstream builds with -w
