# Hoptics P4 UI simulator. Normally run through run.sh.
FW      ?= $(abspath ../..)
LVGL_DIR ?= /tmp/p4b/deps/lvgl__lvgl
BUILD   ?= /tmp/hx_sim_build
SIM     := $(abspath .)
CC      ?= gcc
CXX     ?= g++
VER     := $(shell sed -n 's/.*PROJECT_VER "\(.*\)".*/\1/p' $(FW)/CMakeLists.txt)
DEFS    := -DLV_CONF_KCONFIG_EXTERNAL_INCLUDE='"sim_kconfig.h"' -DLV_LVGL_H_INCLUDE_SIMPLE -DHX_SIM_VER='"$(VER)"'
INC     := -I$(SIM)/include -I$(LVGL_DIR) -I$(LVGL_DIR)/src -I$(FW)/main
OPT     := -O2 -g0
# -MMD: every object also depends on the headers it really included (LVGL's, the firmware's, the stand-ins), so a
# changed header or LVGL tree rebuilds what uses it. run.sh also keys BUILD on the LVGL version, sim_kconfig.h and
# this Makefile, so a different LVGL never reuses old objects.
DEP     := -MMD -MP
CFLAGS  := $(OPT) $(DEFS) $(INC) -w
CXXFLAGS := $(OPT) $(DEFS) $(INC) -std=gnu++17 -Wall -Wno-unused-function -Wno-unused-variable -Wno-missing-field-initializers -Wno-reorder -Wno-class-memaccess

LV_SRC  := $(shell find $(LVGL_DIR)/src -name '*.c')
LV_OBJ  := $(patsubst $(LVGL_DIR)/%.c,$(BUILD)/lvgl/%.o,$(LV_SRC))
UI_CPP  := $(wildcard $(FW)/main/ui*.cpp) $(FW)/main/tones.cpp $(FW)/main/theme.cpp $(FW)/main/fonts.cpp $(FW)/main/map.cpp $(FW)/main/chasqui.cpp $(FW)/main/tz.cpp $(FW)/main/prefs.cpp
UI_C    := $(FW)/main/hx_logo.c $(wildcard $(FW)/main/fonts/*.c)
SIM_CPP := $(wildcard $(SIM)/src/*.cpp)
FW_OBJ  := $(patsubst $(FW)/main/%,$(BUILD)/fw/%.o,$(UI_CPP) $(UI_C))
SIM_OBJ := $(patsubst $(SIM)/src/%.cpp,$(BUILD)/sim/%.o,$(SIM_CPP))

all: $(BUILD)/hx_sim

$(BUILD)/liblvgl.a: $(LV_OBJ)
	@ar rcs $@ $^

$(BUILD)/lvgl/%.o: $(LVGL_DIR)/%.c $(SIM)/include/sim_kconfig.h $(SIM)/Makefile
	@mkdir -p $(dir $@)
	@$(CC) $(CFLAGS) $(DEP) -c $< -o $@

$(BUILD)/fw/%.cpp.o: $(FW)/main/%.cpp $(SIM)/Makefile
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(DEP) -c $< -o $@

$(BUILD)/fw/%.c.o: $(FW)/main/%.c $(SIM)/Makefile
	@mkdir -p $(dir $@)
	@$(CC) $(CFLAGS) $(DEP) -c $< -o $@

$(BUILD)/sim/%.o: $(SIM)/src/%.cpp $(SIM)/Makefile
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(DEP) -c $< -o $@

-include $(shell find $(BUILD) -name '*.d' 2>/dev/null)

# emoji pack (gitignored *.bin): the firmware's if present, else an empty one (fonts.cpp then skips emoji)
$(BUILD)/emoji.o: $(wildcard $(EMOJI)) $(SIM)/Makefile
	@mkdir -p $(BUILD)/emoji
	@if [ -f "$(EMOJI)" ]; then cp "$(EMOJI)" $(BUILD)/emoji/emoji20.bin; else printf 'none' > $(BUILD)/emoji/emoji20.bin; fi
	cd $(BUILD)/emoji && ld -r -b binary -z noexecstack -o ../emoji.o emoji20.bin

# terrain for the 3D view (main/terrain/smf_dem.bin), embedded the same way as on the board
$(BUILD)/dem.o: $(FW)/main/terrain/smf_dem.bin
	@mkdir -p $(BUILD)/dem
	cp $< $(BUILD)/dem/
	cd $(BUILD)/dem && ld -r -b binary -z noexecstack -o ../dem.o smf_dem.bin

# the themes' pictures, the same way (one object each, so the names match the board's)
ART := $(patsubst $(FW)/main/themes/%.jpg,$(BUILD)/art/%.o,$(wildcard $(FW)/main/themes/*.jpg))
$(BUILD)/art/%.o: $(FW)/main/themes/%.jpg
	@mkdir -p $(BUILD)/art/$*
	cp $< $(BUILD)/art/$*/
	cd $(BUILD)/art/$* && ld -r -b binary -z noexecstack -o ../$*.o $*.jpg

$(BUILD)/hx_sim: $(FW_OBJ) $(SIM_OBJ) $(BUILD)/emoji.o $(BUILD)/dem.o $(ART) $(BUILD)/liblvgl.a
	$(CXX) -o $@ $^ -lz -lm

clean:
	rm -rf $(BUILD)
.PHONY: all clean
