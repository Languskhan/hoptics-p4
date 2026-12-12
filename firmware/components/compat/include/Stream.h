// Minimal Arduino Print/Stream for MeshCore (Utils::printHex, Identity read/write).
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string.h>

class Print {
public:
    virtual ~Print() {}
    virtual size_t write(uint8_t c) = 0;
    virtual size_t write(const uint8_t *buf, size_t n) { size_t k = 0; while (k < n && write(buf[k])) k++; return k; }
    size_t print(const char *s) { return s ? write((const uint8_t *)s, strlen(s)) : 0; }
    size_t print(char c) { return write((uint8_t)c); }
    size_t print(long v) { char b[24]; int n = snprintf_l(b, v); return write((const uint8_t *)b, n); }
    size_t print(int v) { return print((long)v); }
    size_t println(const char *s = "") { size_t n = print(s); return n + print('\n'); }
    size_t println(long v) { size_t n = print(v); return n + print('\n'); }
    size_t println(int v) { return println((long)v); }
private:
    static int snprintf_l(char *b, long v);
};

class Stream : public Print {
public:
    virtual int available() = 0;
    virtual int read() = 0;
    virtual int peek() = 0;
    virtual size_t readBytes(uint8_t *buf, size_t n) {
        size_t k = 0;
        while (k < n) { int c = read(); if (c < 0) break; buf[k++] = (uint8_t)c; }
        return k;
    }
};
