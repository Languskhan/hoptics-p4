// Field test review additions for the UI simulator (r1-fieldtest): ft_active() for the stub in sim_fieldtest.cpp.
#include "sim.h"
#include "fieldtest.h"
extern "C" bool ft_active(void) { ft_status_t st; ft_get_status(&st); return st.state == FT_RUN || st.state == FT_PAUSED; }
