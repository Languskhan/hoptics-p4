// Host tests for UTM/MGRS against the reference 'mgrs' Python package (fixtures/mgrs_vec.h, 312 points).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../main/mgrs.h"
#include "fixtures/mgrs_vec.h"
static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL %s:%d ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)
int main() {
    int exact = 0, n = (int)(sizeof V / sizeof V[0]);
    for (int i = 0; i < n; i++) {
        char o[32]; CHECK(ll_to_mgrs(V[i].la, V[i].lo, 5, o, sizeof o), "convert %f %f", V[i].la, V[i].lo);
        char c[32]; int k = 0; for (char *p = o; *p; p++) if (*p != ' ') c[k++] = *p; c[k] = 0;
        // same zone, band and square; numbers within 1 m (the reference truncates the same way, rounding may differ)
        size_t L = strlen(V[i].m);
        bool head = strlen(c) == L && !strncmp(c, V[i].m, L - 10);
        long e1 = atol(c + L - 10) , n1 = 0, e2 = 0, n2 = 0;
        char t[6]; memcpy(t, c + L - 10, 5); t[5] = 0; e1 = atol(t); n1 = atol(c + L - 5);
        memcpy(t, V[i].m + L - 10, 5); e2 = atol(t); n2 = atol(V[i].m + L - 5);
        CHECK(head && labs(e1 - e2) <= 1 && labs(n1 - n2) <= 1, "%f %f: %s vs %s", V[i].la, V[i].lo, c, V[i].m);
        if (!strcmp(c, V[i].m)) exact++;
        utm_t u; double la, lo;
        CHECK(ll_to_utm(V[i].la, V[i].lo, 0, &u) && utm_to_ll(u.zone, u.north, u.e, u.n, &la, &lo) && fabs(la - V[i].la) < 1e-7 && fabs(lo - V[i].lo) < 1e-7,
              "round trip %f %f -> %f %f", V[i].la, V[i].lo, la, lo);
    }
    char o[32];
    CHECK(!ll_to_mgrs(85, 0, 5, o, sizeof o) && !ll_to_mgrs(-81, 0, 5, o, sizeof o) && !ll_to_mgrs(NAN, 0, 5, o, sizeof o), "outside");
    CHECK(ll_to_mgrs(38.5816, -121.4944, 3, o, sizeof o) && !strcmp(o, "10S FH 311 714"), "3 digits: %s", o);
    printf("mgrs_test: %d/%d exact\n", exact, n);
    if (fails) { printf("mgrs_test: %d failure(s)\n", fails); return 1; }
    printf("mgrs_test: all passed\n"); return 0;
}
