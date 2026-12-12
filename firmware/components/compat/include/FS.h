#pragma once
// SimpleMeshTables::saveTo/restoreFrom take a File. Hoptics P4 never calls them (tables live in RAM),
// so File only needs to exist; every call is a safe no-op.
#include <stddef.h>
#include <stdint.h>
class File {
public:
    size_t read(uint8_t *, size_t) { return 0; }
    size_t write(const uint8_t *, size_t) { return 0; }
    explicit operator bool() const { return false; }
};
