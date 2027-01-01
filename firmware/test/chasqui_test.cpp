// The command post itself (main/chasqui.cpp) on a PC, with a stand-in radio and clock: a call for help gets out, is
// heard and ends for everyone; nobody's markers push out the others'. Message format: chq_test.cpp.
#include <vector>
#include "../main/chasqui.cpp"
uint32_t t_ms = 1000; std::map<std::string, std::string> nvs; std::string nvs_ns;
static std::vector<std::string> sent; static std::vector<hx_msg_t> in; static uint32_t busy_ms; static bool full, chan_up = true; static int alarms;
static const uint32_t T0 = 1800000000u;
extern "C" {
void hx_get_status(hx_status_t *o) { memset(o, 0, sizeof *o); strcpy(o->name, "Post"); o->clock_set = true; o->clock = T0 + t_ms / 1000; }
int hx_get_channels(char n[][HX_NAME_MAX], int) { if (!chan_up) return 0; strcpy(n[0], "Ridge"); return 1; }
int hx_get_messages(hx_msg_t *o, int max, uint32_t since) { int n = 0; for (auto &m : in) if (m.id > since && n < max) o[n++] = m; return n; }
uint32_t hx_msgs_version(void) { return (uint32_t)in.size(); }
uint32_t hx_chat_wait_ms(void) { return busy_ms; }
bool hx_cmd_send_chan(int, const char *t) { if (full) return false; sent.push_back(t); return true; }
bool hx_cmd_add_private(const char *, const uint8_t *) { return true; }
bool hx_cmd_remove_channel(const char *) { return true; }
void hx_block_exempt_chan(int) {}
bool hw_sd_ok(void) { return false; }
bool area_my_pos(double *a, double *b, bool *) { *a = 38.6; *b = -121.2; return true; }
}
void tone_event(int) { alarms++; }
static int fails;
#define CHECK(c) do { if (!(c)) { fails++; printf("FAIL %d: %s\n", __LINE__, #c); } } while (0)
static char e[96];
static void run(int sec) { for (int i = 0; i < sec; i++) { t_ms += 1000; chq_tick(); } }
static void say_as(const char *who, const char *line) {
    hx_msg_t m; memset(&m, 0, sizeof m); m.id = (uint32_t)in.size() + 1; m.t = T0 + t_ms / 1000; m.kind = HX_MSG_CHAN; snprintf(m.from, sizeof m.from, "%s", who); snprintf(m.text, sizeof m.text, "%s", line);
    in.push_back(m); run(1);
}
static int count(const char *p) { int n = 0; for (auto &l : sent) n += l.rfind(p, 0) == 0; return n; }
static void restart(void) {                                 // what lives in memory goes; NVS stays
    free(s_r); free(s_lg); free(s_mb); free(s_wjson); free(s_wbuild); memset(&s, 0, sizeof s); s_nr = s_nm = s_lh = s_ln = 0;
    s_last_send_ms = s_last_pos_ms = 0; s_help_on = s_help_ans = false; s_help_tries = s_ok_left = 0; s_help_note[0] = 0; busy_ms = 0; full = false;
    chq_start(); s_last_id = (uint32_t)in.size(); run(2);
}
static void fresh(void) { nvs.clear(); in.clear(); restart(); chq_leave(); CHECK((chan_up = false, s_left[0] = 0, chq_create("Ridge", e, sizeof e))); chan_up = true; run(5); sent.clear(); alarms = 0; }
static chq_runner_t who(const char *n) { chq_runner_t *r = runner(n, false); chq_runner_t z; memset(&z, 0, sizeof z); return r ? *r : z; }
int main() {
    chq_start();
    // out: right after another line, four times in all, until it's answered
    fresh(); CHECK(chq_set_status(ST_MOVE, "", e, sizeof e) && chq_help("fell", e, sizeof e) && sent.back() == "^H 38.60000,-121.20000 fell");
    CHECK(!chq_help("fell", e, sizeof e)); run(300); CHECK(count("^H") == 4 && sent.back() == "^H 38.60000,-121.20000 fell");
    fresh(); CHECK(chq_help("", e, sizeof e)); say_as("Kai", "^K ENRT Someone"); CHECK(!s_help_ans); say_as("Kai", "^K ENRT Post"); run(300); CHECK(count("^H") == 1);
    // the radio is busy: it goes once it can, before what waits in the queue; cancelled first, it never goes
    fresh(); busy_ms = 20000; say_as("Zed", "^S OK"); CHECK(!chq_help("fell", e, sizeof e) && strstr(e, "as soon as") && s.my_st == ST_HELP); run(20); CHECK(sent.empty());
    busy_ms = 0; full = true; run(5); full = false; run(1); CHECK(sent.size() == 1 && sent[0] == "^H 38.60000,-121.20000 fell");
    fresh(); full = true; chq_help("", e, sizeof e); full = false; run(0); CHECK(chq_set_status(ST_OK, "", e, sizeof e)); run(200); CHECK(count("^H") == 0);
    // a restart during the call: it goes on. Then OK, three times in all
    fresh(); CHECK(chq_help("", e, sizeof e)); restart(); CHECK(s.my_st == ST_HELP); run(32); CHECK(count("^H") == 2);
    sent.clear(); CHECK(chq_set_status(ST_OK, "", e, sizeof e)); run(300); CHECK(count("^S OK") == 3 && count("^H") == 0);
    // in: whichever line says HELP sounds the alarm, once
    for (const char *l : {"^P 38.6,-121.2 HELP", "^S HELP", "^A 5 HELP", "^H - fell"}) {
        fresh(); uint32_t n = s.help_n; say_as("Bo", l); CHECK(alarms == 1 && s.help_n == n + 1 && who("Bo").help);
        say_as("Bo", "^H - fell"); say_as("Bo", "^H -"); CHECK(alarms == 1 && !strcmp(who("Bo").note, "fell"));
        run(120); say_as("Bo", "^S HELP"); CHECK(alarms == 1); say_as("Bo", "^H -"); CHECK(alarms == 2);
        CHECK(chq_ack("Bo", e, sizeof e) && who("Bo").acked); say_as("Bo", "^S OK"); CHECK(!who("Bo").help && !who("Bo").acked); say_as("Bo", "^S HELP"); CHECK(alarms == 3);
    }
    // markers: one busy runner can't push out ours or another's
    fresh(); CHECK(chq_mark(MK_WATER, 38.5, -121.5, "Spring", e, sizeof e)); say_as("Kai", "^M abc HAZ 38.6,-121.6 Tree");
    for (int i = 0; i < 90; i++) { char l[64]; snprintf(l, sizeof l, "^M z%c%c NOTE 38.6,-121.6", 'a' + i / 26, 'a' + i % 26); say_as("Bo", l); }
    int mine = 0, kai = 0; for (int i = 0; i < s_nm; i++) { mine += s_m[i].mine; kai += !strcmp(s_m[i].owner, "Kai"); } CHECK(s_nm == CHQ_MARKS && mine == 1 && kai == 1);
    for (int i = 1; i < MY_MARKS; i++) { run(5); CHECK(chq_mark(MK_NOTE, 38.5, -121.5, "", e, sizeof e)); } run(5); CHECK(!chq_mark(MK_NOTE, 38.5, -121.5, "", e, sizeof e));
    // hostile lines: nothing breaks, the lists keep to their size
    fresh(); static const char C[] = "^PSHRAMTQULK 0123456789.,-|=/HELPOK\"<\\\xc3";
    for (int i = 0; i < 20000; i++) { char l[150], w[12]; int k = rand() % 60; l[0] = '^'; for (int j = 1; j <= k; j++) l[j] = C[rand() % (sizeof C - 1)]; l[k + 1] = 0; snprintf(w, sizeof w, "N%d", rand() % 60); if (in.size() > 500) { in.clear(); s_last_id = 0; } say_as(w, l); }
    CHECK(s_nr <= CHQ_RUNNERS && s_nm <= CHQ_MARKS);
    if (!fails) printf("chasqui (command post): all passed\n");
    return fails != 0;
}
