// Time zones (tz_list.h): the table is sound and the clock moves the way each zone does.
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include "../main/tz.h"
static int fails;
#define OK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)
static void local(const char *id, time_t t, int h, int m, int dst) {
    int i = tz_find(id); OK(i >= 0); if (i < 0) return;
    setenv("TZ", HX_TZ[i].rule, 1); tzset();
    struct tm tm; localtime_r(&t, &tm);
    if (tm.tm_hour != h || tm.tm_min != m || (tm.tm_isdst > 0) != dst) { printf("FAIL %s: %02d:%02d dst %d\n", id, tm.tm_hour, tm.tm_min, tm.tm_isdst); fails++; }
}
int main() {
    OK(!strcmp(HX_TZ[HX_TZ_DEF].id, "America/Los_Angeles"));
    OK(tz_find("") == -1); OK(tz_find(NULL) == -1); OK(tz_find("PST8PDT") == -1); OK(tz_find("America/Los_Angele") == -1);
    for (int i = 0; i < HX_TZ_N; i++) {
        OK(tz_find(HX_TZ[i].id) == i);                                  // no doubles
        OK(strlen(HX_TZ[i].id) < 40); OK(strlen(HX_TZ[i].name) < 28);   // fits tz_boot's buffer and the buttons
        for (const char *p = HX_TZ[i].rule; *p; p++) OK(*p > 0x20 && *p < 0x7F);
    }
    const time_t jan = 1800014400, jul = 1815652800;                    // 2027-01-15 12:00 and 2027-07-15 12:00 UTC
    local("America/Los_Angeles", jan, 4, 0, 0);  local("America/Los_Angeles", jul, 5, 0, 1);
    local("America/New_York", jan, 7, 0, 0);     local("America/New_York", jul, 8, 0, 1);
    local("America/Phoenix", jan, 5, 0, 0);      local("America/Phoenix", jul, 5, 0, 0);
    local("America/St_Johns", jan, 8, 30, 0);    local("Asia/Kathmandu", jul, 17, 45, 0);
    local("Europe/London", jul, 13, 0, 1);       local("Australia/Sydney", jan, 23, 0, 1);   local("Australia/Sydney", jul, 22, 0, 0);
    local("America/Los_Angeles", 1805018399, 1, 59, 0); local("America/Los_Angeles", 1805018400, 3, 0, 1);   // 2027-03-14
    printf(fails ? "tz: %d FAILED\n" : "tz: all passed\n", fails);
    return fails != 0;
}
