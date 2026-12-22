# SPDX-License-Identifier: MPL-2.0
# Applications without the QNX SDP (docs/native-apps.md): the module runtime
# library, the SDK built for modules and guests ("mod" libraries) and the test
# payloads, with the NBT toolchain. Included from the top Makefile; guests,
# the runner and the VM tests follow in guest/guest.mk, runner/runner.mk and
# tools/qnx65-vm/vm.mk.

NBT_MOD_ROOT := $(abspath .)
NBT_MOD_BUILD := $(BUILD_DIR)
include module/flags.mk

MODULE_RUNTIME_LIBS := $(NBT_MOD_RUNTIME)/picolibc/lib/libc.a $(NBT_MOD_RUNTIME)/builtins/libclang_rt.builtins.a \
	$(NBT_MOD_RUNTIME)/cxx/lib/libc++.a
MODULE_LIBC := $(firstword $(MODULE_RUNTIME_LIBS))
MODULE_RT := $(LIB_DIR)/libnbt-module-rt.a
MODULE_OBJ := $(OBJ_DIR)/module
MODULE_CFLAGS := $(NBT_MOD_CFLAGS) -O2 -std=gnu11 $(WARN) -Imodule/runtime
MODULE_CXXFLAGS := $(NBT_MOD_CXXFLAGS) -O2 -std=c++17 $(WARN) -Imodule/runtime

# --- The NBT toolchain release this SDK uses, into toolchain/ ---
# (module/toolchain.sha256 is that release's SHA256SUMS)
.PHONY: toolchain
toolchain:
	$(PYTHON) tools/get_toolchain.py $(NBT_TOOLCHAIN_VERSION) module/toolchain.sha256 toolchain

# --- The module runtime library: entry, system calls, threads, memcpy ---
# (the C library the toolchain's headers declare, over the host table)
# (wildcards sorted: archive member order, and so the payloads, must not
# depend on the file system's directory order)
# memcpy.c and string.c stand in for picolibc's ARM assembly (unaligned
# accesses, Thumb code); x86 keeps picolibc's own.
MODULE_RT_ARM_ONLY := $(if $(filter x86,$(QNX_CPU)),module/runtime/memcpy.c module/runtime/string.c)
MODULE_RT_OBJS := $(patsubst module/runtime/%.c,$(MODULE_OBJ)/rt/%.o,\
	$(filter-out $(MODULE_RT_ARM_ONLY),$(sort $(wildcard module/runtime/*.c))))

$(MODULE_OBJ)/rt/%.o: module/runtime/%.c $(MODULE_LIBC) $(call stamp,module)
	@mkdir -p $(dir $@)
	$(NBT_MOD_CC) $(MODULE_CFLAGS) -MMD -MP -c $< -o $@

# memcpy's and string.c's loops must stay loops, not become calls to the
# functions they implement.
$(MODULE_OBJ)/rt/memcpy.o $(MODULE_OBJ)/rt/string.o: MODULE_CFLAGS += -fno-builtin

$(MODULE_RT): $(MODULE_RT_OBJS)
	@mkdir -p $(dir $@)
	rm -f $@
	$(NBT_MOD_AR) rcs $@ $^

# --- The SDK for modules and guests ("mod" libraries) ---
# The SDK's own sources, compiled with this toolchain; the platform files
# (window, audio device, bridge descriptors) are replaced by versions that ask
# the runner (module/sdk/). gl* calls go through a generated table.
MOD_OBJ := $(OBJ_DIR)/mod
MOD_CFLAGS := $(MODULE_CFLAGS) $(INC) -std=gnu99
MOD_CXXFLAGS := $(MODULE_CXXFLAGS) $(INC) -std=c++11 -fno-exceptions -fno-rtti
MOD_PLATFORM_SRC := src/lifecycle.cpp src/video_qnx.cpp src/video_egl.cpp src/audio_pcm.cpp src/audio_a2i.cpp \
	src/child.cpp src/diag_channel.cpp src/audio_mix.cpp src/audio_mix_client.cpp src/audio_voice.cpp src/companion_port.cpp \
	src/video_decoder.cpp src/video_mdev.cpp src/video_mmr.cpp src/video_renderer.cpp \
	src/readers/mic_input.cpp src/readers/mic_wire.cpp src/someip.cpp src/hud.cpp src/dsi.cpp \
	src/accessory.cpp src/accessory_link.cpp src/accessory_reader.cpp \
	src/car_link.cpp src/wifi.cpp src/spp.cpp src/tap.cpp src/capture.cpp \
	$(wildcard src/video_kd*.cpp)
# (The microphone reader sends requests: no `mic` for modules and guests yet;
# no `someip`, `dsi`, `accessory`, `wifi`, `spp`, `tap` or `capture` either.)
MOD_SDK_SRC := $(filter-out $(MOD_PLATFORM_SRC),$(SDK_SRC)) $(sort $(wildcard module/sdk/*.cpp))
MOD_GL_C := $(BUILD_DIR)/module-gl/gl_table.c

$(MOD_OBJ)/%.o: %.cpp $(MODULE_RUNTIME_LIBS) $(call stamp,module)
	@mkdir -p $(dir $@)
	$(NBT_MOD_CXX) $(MOD_CXXFLAGS) -MMD -MP -c $< -o $@

$(MOD_OBJ)/%.o: %.c $(MODULE_LIBC) $(call stamp,module)
	@mkdir -p $(dir $@)
	$(NBT_MOD_CC) $(MOD_CFLAGS) -MMD -MP -c $< -o $@

$(call objs,mod,$(NEON_SRC)): MOD_CXXFLAGS += $(NBT_MOD_NEON)

$(MOD_GL_C): tools/gen_gl_table.py tools/glregistry.py third_party/OpenGL-Registry/xml/gl.xml
	@mkdir -p $(dir $@)
	$(PYTHON) tools/gen_gl_table.py third_party/OpenGL-Registry/xml/gl.xml $@

$(MOD_OBJ)/gl_table.o: $(MOD_GL_C) $(MODULE_LIBC) $(call stamp,module)
	@mkdir -p $(dir $@)
	$(NBT_MOD_CC) $(MOD_CFLAGS) -Imodule/runtime -MMD -MP -c $< -o $@

# Keep the LVGL archive below the Windows process command-line limit. Use
# paths relative to its object tree, preserving prerequisite and member order.
# mod_lib(name, objects, optional object root)
define mod_lib
$(LIB_DIR)/libnbt-$(1).a: $(2)
	@mkdir -p $$(dir $$@)
	rm -f $$@
	$(if $(3),cd $(3) && )$(abspath $(NBT_MOD_AR)) rcs $$@ $(if $(3),$$(patsubst $(3)/%,%,$$^),$$^)
endef
$(eval $(call mod_lib,sdk-mod,$(call objs,mod,$(MOD_SDK_SRC))))
$(eval $(call mod_lib,gles2-mod,$(call objs,mod,$(GLES2_SRC))))
$(eval $(call mod_lib,audio-mixer-mod,$(call objs,mod,$(MIXER_SRC))))
$(eval $(call mod_lib,frontend-mod,$(call objs,mod,$(FRONTEND_SRC))))
$(eval $(call mod_lib,retro-mod,$(call objs,mod,$(RETRO_SRC))))
$(eval $(call mod_lib,module-gl,$(MOD_OBJ)/gl_table.o))
# The UI kit (ui/ui.mk), LVGL drawing with NEON on ARM.
$(eval $(call mod_lib,ui-mod,$(call objs,mod,$(UI_SRC))))
$(eval $(call mod_lib,ui-text-mod,$(call objs,mod,$(UI_TEXT_SRC))))
$(eval $(call mod_lib,ui-fonts-mod,$(call objs,mod,$(UI_FONT_SRC))))
$(eval $(call mod_lib,lvgl-mod,$(call objs,mod,$(LVGL_SRC)),$(MOD_OBJ)/third_party/lvgl))
$(call objs,mod,$(UI_SRC) $(UI_C_SRC)): $(UI_DEPS)
$(call objs,mod,$(UI_SRC) $(UI_TEST_SRC)): MOD_CXXFLAGS += $(UI_INC) $(NBT_MOD_NEON)
# The libretro host shows its menus with the kit (no LVGL drawing of its own).
$(call objs,mod,$(RETRO_SRC)): $(UI_DEPS)
$(call objs,mod,$(RETRO_SRC)): MOD_CXXFLAGS += $(UI_INC)
$(call objs,mod,$(UI_C_SRC)): MOD_CFLAGS := $(NBT_MOD_CFLAGS) -O2 -std=gnu99 -w -Imodule/runtime $(INC) \
	$(UI_INC) $(NBT_MOD_NEON)

.PHONY: libs-mod
libs-mod: $(NBT_MOD_SDK_LIBS) $(MODULE_RT)

# --- Test payloads, each as a module and as a guest ---
$(MODULE_OBJ)/tests/%.o: tests/module/%.c $(MODULE_LIBC) $(call stamp,module)
	@mkdir -p $(dir $@)
	$(NBT_MOD_CC) $(MODULE_CFLAGS) -Itests/module -Icommon -MMD -MP -c $< -o $@

$(MODULE_OBJ)/tests/%.o: tests/module/%.cpp $(MODULE_RUNTIME_LIBS) $(call stamp,module)
	@mkdir -p $(dir $@)
	$(NBT_MOD_CXX) $(MODULE_CXXFLAGS) -Itests/module -Icommon -MMD -MP -c $< -o $@

$(MODULE_OBJ)/common/%.o: common/%.c $(MODULE_LIBC) $(call stamp,module)
	@mkdir -p $(dir $@)
	$(NBT_MOD_CC) $(MODULE_CFLAGS) -MMD -MP -c $< -o $@

# payload(name, objects): $(BUILD_DIR)/<name>.so and .guest, checked.
define payload
$(BUILD_DIR)/$(1).so: $(2) $(NBT_MOD_LINK_DEPS)
	$$(call nbt_module_link,$$@,$(2),MPL-2.0)
$(BUILD_DIR)/$(1).guest: $(2) $(NBT_GUEST_RT_OBJS) $(NBT_MOD_LINK_DEPS)
	$$(call nbt_guest_link,$$@,$(2),MPL-2.0)
endef
TEST_CHECK_OBJ := $(MODULE_OBJ)/tests/check.o
# The feasibility probe: C and C++ runtime, threads, files, JIT memory.
$(eval $(call payload,probe,$(MODULE_OBJ)/tests/probe.o $(MODULE_OBJ)/tests/probe_cxx.o $(TEST_CHECK_OBJ)))
# The car-session probe: GL, audio, throughput, NEON.
$(eval $(call payload,car-probe,$(MODULE_OBJ)/tests/car_probe.o $(TEST_CHECK_OBJ) \
	$(MODULE_OBJ)/common/membench.o))
# The SDK smoke application (the runner's lifecycle tests).
$(eval $(call payload,smoke,$(MOD_OBJ)/tests/smoke_app.o))
# The UI kit's test application (tests/ui_app.cpp, make vm-ui).
$(eval $(call payload,ui-app,$(MOD_OBJ)/tests/ui_app.o))
# The CPU drawing test (tests/cpu_app.cpp) and the libretro host with the fake
# core (tests/retro_app.cpp), for the original NBT (make vm-cpu).
$(eval $(call payload,cpu-app,$(MOD_OBJ)/tests/cpu_app.o))
$(eval $(call payload,retro-fake,$(MOD_OBJ)/tests/retro_app.o $(MOD_OBJ)/tests/fake_core.o))

PROBE_MODULE := $(BUILD_DIR)/probe.so
PROBE_GUEST := $(BUILD_DIR)/probe.guest
CAR_PROBE := $(BUILD_DIR)/car-probe.so
CAR_PROBE_GUEST := $(BUILD_DIR)/car-probe.guest
SMOKE_MODULE := $(BUILD_DIR)/smoke.so
SMOKE_GUEST := $(BUILD_DIR)/smoke.guest
UI_APP_MODULE := $(BUILD_DIR)/ui-app.so
UI_APP_GUEST := $(BUILD_DIR)/ui-app.guest

.PHONY: module-probe module-check car-probe smoke-module ui-module
module-probe module-check: $(PROBE_MODULE)
car-probe: $(CAR_PROBE) $(CAR_PROBE_GUEST)
smoke-module: $(SMOKE_MODULE) $(SMOKE_GUEST)
# The UI kit as a module and a guest, checked (shape, licences: MPL, MIT, OFL).
ui-module: $(UI_APP_MODULE) $(UI_APP_GUEST)
