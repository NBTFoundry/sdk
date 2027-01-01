# SPDX-License-Identifier: MPL-2.0
# The runners for the EntryNav2 (runner/runner.mk has the QNX ones), with the
# NBT toolchain's Linux target. They run the ARM payloads of NBT Evo: modules
# as they are, guests built with this SDK or a newer one.
#   nbt-runner-linux     ships with NBT Manager
#   runner-probe-linux   the system services alone, for the feasibility probes
# Included from the top Makefile after tools/qnx65-vm/vm.mk.

LINUX_OBJ := $(OBJ_DIR)/linux
LINUX_INC := -Irunner -Icommon -I$(GL_STREAM_DIR) $(INC) $(NBT_QNX_SDK_INC)
LINUX_CFLAGS = $(NBT_LINUX_CFLAGS) -O2 -std=gnu99 -DNBT_ENTRYNAV2=1 $(WARN) $(LINUX_INC)
LINUX_CXXFLAGS = $(NBT_LINUX_CXXFLAGS) -O2 -std=c++11 -DNBT_ENTRYNAV2=1 $(WARN) -fno-exceptions -fno-rtti $(LINUX_INC)
LINUX_COMMON_OBJS := $(addprefix $(LINUX_OBJ)/runner/,host_sys.o module_loader.o module_elf.o guest_server.o \
	guest_port_linux.o gl_runner.o) $(LINUX_OBJ)/gl_decode.o
NBT_RUNNER_LINUX := $(BUILD_DIR)/nbt-runner-linux
NBT_RUNNER_LINUX_OBJS := $(LINUX_COMMON_OBJS) $(addprefix $(LINUX_OBJ)/,runner/nbt_runner.o runner/host_files.o runner/fake_gl.o runner/fake_channels.o \
	common/membench.o gl_softfp.o)
RUNNER_PROBE_LINUX := $(BUILD_DIR)/runner-probe-linux
LINUX_SDK := $(LIB_DIR)/libnbt-sdk-linux.a

$(LINUX_OBJ)/%.o: %.cpp $(call stamp,linux) | $(GL_STREAM_GEN)
	@mkdir -p $(dir $@)
	$(NBT_QNX_CXX) $(LINUX_CXXFLAGS) -MMD -MP -c $< -o $@
$(LINUX_OBJ)/%.o: %.c $(call stamp,linux) | $(GL_STREAM_GEN)
	@mkdir -p $(dir $@)
	$(NBT_QNX_CC) $(LINUX_CFLAGS) -MMD -MP -c $< -o $@
$(LINUX_OBJ)/gl_decode.o $(LINUX_OBJ)/gl_softfp.o: $(LINUX_OBJ)/%.o: $(GL_STREAM_DIR)/%.c $(call stamp,linux)
	@mkdir -p $(dir $@)
	$(NBT_QNX_CC) $(LINUX_CFLAGS) -MMD -MP -c $< -o $@

$(LINUX_SDK): $(call objs,linux,$(RUNNER_SDK_SRC))
	@mkdir -p $(dir $@)
	rm -f $@
	$(NBT_MOD_AR) rcs $@ $^

# linux_link(output, objects and archives, libraries)
define linux_link
	@test -n "$(NBT_LINUX_LDFLAGS)" || { echo "No Linux target in the NBT toolchain at $(NBT_TOOLCHAIN)"; exit 1; }
	$(NBT_MOD_LD) $(NBT_LINUX_LDFLAGS) -Map $(1).map -o $(1) $(2) $(3) $(NBT_LINUX_LDLIBS)
endef
$(NBT_RUNNER_LINUX): $(NBT_RUNNER_LINUX_OBJS) $(LINUX_SDK)
	$(call linux_link,$@,$^,-lEGL -lGLESv2 -lwayland-client -lilmClient -lilmControl -lilmCommon)
$(RUNNER_PROBE_LINUX): $(LINUX_COMMON_OBJS) $(LINUX_OBJ)/runner/runner_probe.o $(LINUX_SDK)
	$(call linux_link,$@,$^,)

.PHONY: linux-runner
linux-runner: $(NBT_RUNNER_LINUX) $(RUNNER_PROBE_LINUX)

# The UI kit, its text core and LVGL for NBT Manager on this unit (ui/ui.mk
# has the other units'). A new archive each time, so no object stays behind.
define linux_lib
$(LIB_DIR)/lib$(1)-linux.a: $(call objs,linux,$(2))
	@mkdir -p $$(dir $$@)
	$$(NBT_MOD_AR) rcs $$@.new $$^
	mv $$@.new $$@
endef
$(eval $(call linux_lib,nbt-ui,$(UI_SRC)))
$(eval $(call linux_lib,nbt-ui-text,$(UI_TEXT_SRC)))
$(eval $(call linux_lib,nbt-lvgl,$(LVGL_SRC)))
$(eval $(call linux_lib,nbt-kd,$(KD_SRC)))
$(call objs,linux,$(UI_SRC) $(LVGL_SRC)): $(UI_DEPS)
$(call objs,linux,$(UI_SRC) $(LVGL_SRC)): LINUX_INC += $(UI_INC) $(NBT_MOD_NEON)
$(call objs,linux,$(LVGL_SRC)): WARN := -w

.PHONY: linux-ui
linux-ui: $(foreach l,nbt-ui nbt-ui-text nbt-lvgl nbt-kd,$(LIB_DIR)/lib$(l)-linux.a)

# The checks of tools/qnx65-vm/vm.mk in the unit's own system, in an emulator
# (GL and audio faked). LINUX_VM: a program that boots it, called as
#   LINUX_VM [-t SECONDS] -c COMMAND... -x REGEX... FILE...
# with the files in the commands' folder; it needs the unit's software, which
# no repository of ours holds.
LINUX_VM ?=
LINUX_VM_ENV := NBT_DATA_DIR=/var/local NBT_CDS_DIR=/mnt/nbt
LINUX_VM_FAKE := NBT_LAUNCH=user NBT_SURFACE=5 NBT_RUNNER_FAKE_GL=1 NBT_RUNNER_FAKE_AUDIO=1 $(LINUX_VM_ENV)
LINUX_VM_SMOKE := NBT_LAUNCH=check NBT_SETTING_SPEED=fast $(LINUX_VM_ENV) ./nbt-runner-linux --stop-after-ms 300 \
	--nbt-payload
LINUX_VM_PAGE = NBT_APP_ID=smoke-$(1) NBT_RUNNER_FAKE_CHANNELS=1 NBT_RUNNER_FAKE_COMPANION=/tmp/smoke-$(1).page \
	NBT_COMPANION_EVENTS=/mnt/nbt/smoke.events $(LINUX_VM_FAKE) ./nbt-runner-linux --nbt-payload ./smoke.$(2) \
	--companion --channels --stop-after-ms 1500
linux_vm_background = -c "$(1) & sleep $(2); kill -TERM \$$!; wait"
LINUX_VM_FILES := $(RUNNER_PROBE_LINUX) $(NBT_RUNNER_LINUX) $(PROBE_MODULE) $(PROBE_GUEST) $(SMOKE_MODULE) \
	$(SMOKE_GUEST) $(CAR_PROBE) $(CAR_PROBE_GUEST) $(BUILD_DIR)/nbt-bridge1-cds-probe $(BUILD_DIR)/smoke.events

.PHONY: linux-vm-test linux-vm-probe linux-vm-car linux-vm-car-guest
# Three boots, which make -j runs at once.
linux-vm-test: linux-vm-probe linux-vm-car linux-vm-car-guest
linux-vm-probe linux-vm-car linux-vm-car-guest: $(LINUX_VM_FILES)
	@test -n "$(LINUX_VM)" || { echo "LINUX_VM is not set (runner/linux.mk)"; exit 1; }
	$(LINUX_VM) -t 60 $(LINUX_VM_RUN) -n 'runner: FAIL' -n '  FAIL ' $(LINUX_VM_FILES)
linux-vm-probe: LINUX_VM_RUN = \
	-c "$(LINUX_VM_ENV) ./runner-probe-linux probe.so" \
	-c "$(LINUX_VM_ENV) ./runner-probe-linux --guest ./probe.guest" \
	-c "./runner-probe-linux --guest --expect-fault ./probe.guest --crash" \
	-c "./runner-probe-linux --guest --expect-fault --timeout 3 ./probe.guest --hang" \
	-c "$(LINUX_VM_SMOKE) ./smoke.so" -c "$(LINUX_VM_SMOKE) ./smoke.guest" \
	-c "$(call LINUX_VM_PAGE,module,so)" -c "$(call LINUX_VM_PAGE,guest,guest)" \
	-x 'settings gen=0 speed=fast' -x 'runner: guest exited status=0' -x 'pixels: 1555 to 565 +ok' \
	-x 'probe: flushed before this' \
	-x 'companion smoke-module event go' -x 'companion smoke-module published rows from 20' \
	-x 'companion smoke-guest event go' -x 'companion smoke-guest published rows from 20' \
	-x 'channels smoke-module diag=0 1af8' -x 'channels smoke-module hud=2 sent=1' \
	-x 'channels smoke-guest diag=0 1af8' -x 'channels smoke-guest hud=2 sent=1'
LINUX_VM_CAR = $(call linux_vm_background,$(LINUX_VM_FAKE) ./nbt-runner-linux --nbt-payload ./car-probe.$(1),15) \
	-x '$(VM_GL_RECORD)' -x 'audio: tone kept up +ok' -x 'neon: d16-d31 preserved +ok'
linux-vm-car: LINUX_VM_RUN = $(call LINUX_VM_CAR,so)
linux-vm-car-guest: LINUX_VM_RUN = $(call LINUX_VM_CAR,guest)
