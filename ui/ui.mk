# SPDX-License-Identifier: MPL-2.0
# The UI kit (docs/ui.md), one library each for every form (host, asan, qnx;
# mod in module/module.mk), in link order:
#   libnbt-ui        the kit (ui/*.cpp)                          MPL-2.0
#   libnbt-ui-fonts  its fonts in every language (ui/fonts/)     OFL-1.1
#   libnbt-lvgl      LVGL 9 (third_party/lvgl, ui/lvgl/lv_conf.h) MIT
#   libnbt-ui-text   the texts' core (ui/text.cpp), no LVGL: also
#                    alone, for an application that draws nothing    MPL-2.0
# Included from the top Makefile. LVGL draws with NEON in every ARM head
# unit build (ui/lvgl/lv_conf.h).

LVGL_DIR := third_party/lvgl
LVGL_SRC := $(sort $(shell find $(LVGL_DIR)/src -name '*.c' 2>/dev/null))
UI_TEXT_SRC := ui/text.cpp
UI_SRC := $(filter-out $(UI_TEXT_SRC),$(sort $(wildcard ui/*.cpp)))
UI_FONT_SRC := $(sort $(wildcard ui/fonts/*.c))
# For the kit's sources and an application's that include nbt/ui/draw.hpp
# (nbt-sdk.mk: NBT_SDK_UI_INC).
UI_INC := -Iui/lvgl -isystem $(LVGL_DIR) -DLV_CONF_INCLUDE_SIMPLE -DLV_LVGL_H_INCLUDE_SIMPLE
UI_DEPS := ui/lvgl/lv_conf.h ui/lvgl/nbt_lvgl_neon.h $(LVGL_DIR)/lvgl.h
# LVGL's sources and the generated fonts: their warnings left alone.
UI_C_SRC := $(LVGL_SRC) $(UI_FONT_SRC)

$(LVGL_DIR)/lvgl.h:
	@echo "LVGL is missing: run 'git submodule update --init third_party/lvgl'" >&2; exit 1

$(eval $(call host_lib,nbt-ui,host,$(UI_SRC)))
$(eval $(call host_lib,nbt-ui-text,host,$(UI_TEXT_SRC)))
$(eval $(call host_lib,nbt-ui-fonts,host,$(UI_FONT_SRC)))
$(eval $(call host_lib,nbt-lvgl,host,$(LVGL_SRC)))
$(eval $(call host_lib,nbt-ui,asan,$(UI_SRC)))
$(eval $(call host_lib,nbt-ui-text,asan,$(UI_TEXT_SRC)))
$(eval $(call host_lib,nbt-ui-fonts,asan,$(UI_FONT_SRC)))
$(eval $(call host_lib,nbt-lvgl,asan,$(LVGL_SRC)))
$(eval $(call qnx_lib,nbt-ui,$(UI_SRC)))
$(eval $(call qnx_lib,nbt-ui-text,$(UI_TEXT_SRC)))
$(eval $(call qnx_lib,nbt-ui-fonts,$(UI_FONT_SRC)))
$(eval $(call qnx_lib,nbt-lvgl,$(LVGL_SRC)))

UI_TEST_SRC := tests/ui_gallery.cpp tests/ui_test.cpp tests/ui_app.cpp tests/ui_perf.cpp tests/cpu_app.cpp
UI_OBJS = $(call objs,$(1),$(UI_SRC) $(UI_C_SRC) $(UI_TEST_SRC))
$(call UI_OBJS,host) $(call UI_OBJS,asan) $(call UI_OBJS,qnx): INC += $(UI_INC)
$(call UI_OBJS,host) $(call UI_OBJS,asan) $(call UI_OBJS,qnx): $(UI_DEPS)
# The libretro host (retro/) shows its menus with the kit.
RETRO_UI_OBJS = $(call objs,$(1),$(RETRO_SRC))
$(call RETRO_UI_OBJS,host) $(call RETRO_UI_OBJS,asan) $(call RETRO_UI_OBJS,qnx): INC += $(UI_INC)
$(call objs,host,$(UI_C_SRC)): HOST_CFLAGS := -std=gnu99 -O2 -w $(CFLAGS)
$(call objs,asan,$(UI_C_SRC)): ASAN_CFLAGS := -std=gnu99 -w $(ASAN_FLAGS)
$(call objs,qnx,$(UI_C_SRC)): WARN := -w
$(call objs,qnx,$(UI_SRC) $(UI_C_SRC)): QNX_CFLAGS += $(NBT_MOD_NEON)
$(call objs,qnx,$(UI_SRC) $(UI_C_SRC)): QNX_CXXFLAGS += $(NBT_MOD_NEON)

# For NBT Manager, built with the QNX SDP (gcc 4.8; libs-qnx-sdp): its own
# flags, NEON as above on ARM (QNX_CPU).
define qnx_sdp_lib
$(LIB_DIR)/lib$(1)-qnx-sdp.a: $(call objs,qnx-sdp,$(2)) | qnx-env
	@mkdir -p $$(dir $$@)
	rm -f $$@
	. "$$(QNX_ENV)" && $$(QNX_AR) rcs $$@ $$(filter %.o,$$^)
endef
$(eval $(call qnx_sdp_lib,nbt-ui,$(UI_SRC)))
$(eval $(call qnx_sdp_lib,nbt-ui-text,$(UI_TEXT_SRC)))
$(eval $(call qnx_sdp_lib,nbt-ui-fonts,$(UI_FONT_SRC)))
$(eval $(call qnx_sdp_lib,nbt-lvgl,$(LVGL_SRC)))
UI_SDP_INC := -Iui/lvgl -Wc,-isystem,$(LVGL_DIR) -DLV_CONF_INCLUDE_SIMPLE -DLV_LVGL_H_INCLUDE_SIMPLE
$(call objs,qnx-sdp,$(UI_SRC) $(UI_C_SRC)): $(UI_DEPS)
$(call objs,qnx-sdp,$(UI_SRC)): QNX_SDP_CXXFLAGS += $(UI_SDP_INC) $(QNX_SDP_NEON)
$(call objs,qnx-sdp,$(UI_C_SRC)): QNX_SDP_CFLAGS := $(QNX_SDP_C_VARIANT) -D_QNX_SOURCE -O2 -Wc,-std=gnu99 -w \
	$(INC) $(UI_SDP_INC) $(QNX_SDP_NEON)

.PHONY: ui-text ui-text-check
# The kit's words (ui/text/*.txt) into C++ (include/nbt/ui/kit_text.hpp, ui/kit_text.cpp).
UI_TEXT_ARGS := --catalog ui/text --header include/nbt/ui/kit_text.hpp --source ui/kit_text.cpp \
	--include nbt/ui/kit_text.hpp --namespace nbt::ui::kit --prefix K_ --function word \
	--guard NBT_UI_KIT_TEXT_HPP
ui-text:
	$(PYTHON) tools/ui_text.py --all $(UI_TEXT_ARGS)
ui-text-check:
	$(PYTHON) tools/ui_text.py --all $(UI_TEXT_ARGS) --check
	$(PYTHON) tools/ui_text.py --all $(RETRO_TEXT_ARGS) --check
# The libretro host's (retro/text/*.txt) into retro/retro_text.hpp and .cpp.
RETRO_TEXT_ARGS := --catalog retro/text --header retro/retro_text.hpp --source retro/retro_text.cpp \
	--include retro_text.hpp --namespace nbt::retro --prefix R_ --function word \
	--guard NBT_RETRO_TEXT_HPP
.PHONY: retro-text
retro-text:
	$(PYTHON) tools/ui_text.py --all $(RETRO_TEXT_ARGS)

.PHONY: ui-art ui-art-check
# The kit's pictures (ui/art/*.json, Lottie) into frames (ui/art_*.cpp), after
# a change to one or to ui/art/art.json (needs rlottie-python and numpy:
# tools/make_ui_art.py); the check only compares what the files record.
ui-art:
	$(PYTHON) tools/make_ui_art.py
ui-art-check:
	$(PYTHON) tools/make_ui_art.py --check

.PHONY: ui-fonts
# The kit's fonts (ui/fonts/): its texts' characters and the libretro host's
# (retro/text), after a change to a Chinese, Japanese or Korean text:
#   make ui-fonts MONTSERRAT=Montserrat-Medium.ttf [NOTO_CJK=NotoSansCJK-Regular.ttc]
# (versions and sources: tools/make_ui_fonts.py; their SHA-256 in ui/fonts/glyphs.json).
NOTO_CJK ?= /usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc
ui-fonts:
	@test -f "$(MONTSERRAT)" || { echo "ui-fonts: MONTSERRAT=<Montserrat-Medium.ttf 9.000>" >&2; exit 1; }
	$(PYTHON) tools/make_ui_fonts.py --montserrat "$(MONTSERRAT)" --cjk "$(NOTO_CJK)" \
		--catalog retro/text --prefix nbt_ui_fonts --out ui/fonts

# --- Tests (make test, test-asan) ---
UI_GALLERY := $(BUILD_DIR)/ui-gallery
$(UI_GALLERY): $(OBJ_DIR)/host/tests/ui_gallery.o $(call ui_libs,host)
	$(CXX) $^ $(LDFLAGS) -lm -o $@
UI_TEST := $(BUILD_DIR)/ui-test
UI_ASAN := $(BUILD_DIR)/ui-asan
$(UI_TEST): $(OBJ_DIR)/host/tests/ui_test.o $(call ui_libs,host) $(HOST_LIBS)
	$(CXX) $^ $(LDFLAGS) $(HOST_LDLIBS) -o $@
$(UI_ASAN): $(OBJ_DIR)/asan/tests/ui_test.o $(call ui_libs,asan) $(ASAN_LIBS)
	$(CXX) $(ASAN_FLAGS) $^ $(LDFLAGS) $(HOST_LDLIBS) -o $@
# The kit's cost per move, with budgets (tests/ui_perf.cpp; make perf).
UI_PERF := $(BUILD_DIR)/ui-perf
$(UI_PERF): $(OBJ_DIR)/host/tests/ui_perf.o $(call ui_libs,host) $(HOST_LIBS)
	$(CXX) $^ $(LDFLAGS) $(HOST_LDLIBS) -o $@
# The kit's test application (tests/ui_app.cpp): the desktop, the head unit;
# as a module and a guest in module/module.mk.
UI_APP := $(BUILD_DIR)/ui-app
UI_APP_QNX := $(BUILD_DIR)/ui-app-qnx
$(UI_APP): $(OBJ_DIR)/host/tests/ui_app.o $(call ui_libs,host) $(HOST_LIBS)
	$(CXX) $^ $(LDFLAGS) $(HOST_LDLIBS) -o $@
# The CPU drawing test (tests/cpu_app.cpp): the kit and the overlay drawn
# over a picture without GL, as on the original NBT (make vm-cpu).
CPU_APP := $(BUILD_DIR)/cpu-app
$(CPU_APP): $(OBJ_DIR)/host/tests/cpu_app.o $(call front_libs,host) $(call ui_libs,host) $(HOST_LIBS)
	$(CXX) $^ $(LDFLAGS) $(HOST_LDLIBS) -o $@
host: $(UI_TEST) $(UI_GALLERY) $(UI_APP) $(UI_PERF) $(CPU_APP)
qnx: $(UI_APP_QNX)
$(UI_APP_QNX): $(OBJ_DIR)/qnx/tests/ui_app.o $(call ui_libs,qnx) $(QNX_LIBS) qnx/exports.list
	$(call nbt_qnx_link,$@,$(filter %.o %.a,$^),$(QNX_LDLIBS))
