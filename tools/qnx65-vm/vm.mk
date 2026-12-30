# SPDX-License-Identifier: MPL-2.0
# Everything the QNX 6.5 SP1 VM (tools/qnx65-vm/run.sh) can check, in one
# boot: the feasibility probe in both modes, with a crash and a hang; then
# nbt-runner with the SDK smoke application and the car probe in both modes,
# GL and audio faked (the VM has neither). The guest GL stream and audio ring
# must give the same results as direct calls. Included from the top Makefile.

# The probes read a car-data value from the boot image (their NBT_CDS_DIR).
VM_ENV := NBT_DATA_DIR=/dev/shmem NBT_CDS_DIR=/proc/boot
VM_CDS_VALUE := $(BUILD_DIR)/nbt-bridge1-cds-probe
$(VM_CDS_VALUE): | $(BUILD_DIR)
	printf '1 probe\n' > $@

VM_FAKE := NBT_LAUNCH=user NBT_SURFACE=5 NBT_RUNNER_FAKE_GL=1 NBT_RUNNER_FAKE_AUDIO=1 $(VM_ENV)
# The phone page of a module and a guest (the smoke application's
# --companion): published through the runner, a tap and a window request read
# back from the events file in the boot image.
VM_EVENTS := $(BUILD_DIR)/smoke.events
$(VM_EVENTS): | $(BUILD_DIR)
	printf '1\tgo\t\n2\trows\t@20\n' > $@
VM_PAGE = NBT_APP_ID=smoke-$(1) NBT_RUNNER_FAKE_CHANNELS=1 NBT_RUNNER_FAKE_COMPANION=/dev/shmem/smoke-$(1).page \
	NBT_COMPANION_EVENTS=/proc/boot/smoke.events $(VM_FAKE) nbt-runner --nbt-payload /proc/boot/smoke.$(2) \
	--companion --channels --stop-after-ms 1500
VM_SMOKE := NBT_LAUNCH=check NBT_SETTING_SPEED=fast $(VM_ENV) nbt-runner --stop-after-ms 300 --nbt-payload
# The car probe's draw loop, as the fake GL records it.
VM_GL_RECORD := fake-gl: closed: 600 frames, 600 draws \(2400 vertices\), 2 shaders \(230 bytes\), \
	1 buffers \(32 bytes, sum ebee6df8\)

ifeq ($(NBT_MOD_ALIGN_CHECK),1)
VM_ALIGNMENT := -c "$(VM_ENV) runner-probe-qnx --guest --expect-fault /proc/boot/probe.guest --unaligned" \
	-c "$(VM_ENV) runner-probe-qnx --guest --expect-fault /proc/boot/probe.guest --unaligned-asm" \
	-x 'cpu: copy from unaligned bytes +ok' -x 'unaligned: loading from C' \
	-x 'probe\.guest\) terminated SIG(TRAP|ILL)' -x 'unaligned: loading in assembly' \
	-x 'probe\.guest\) terminated SIGBUS code=1'
endif

# By CPU: the car probe's check that the kernel keeps each thread's vector
# registers (NEON's upper half, SSE), and its frames: drawn by GL, or on the
# original NBT by the CPU (video_present).
ifeq ($(QNX_CPU),x86)
VM_SIMD := sse: xmm0-xmm7 preserved +ok
VM_FRAMES := fake-video: closed: 600 frames from the CPU, last 400x240 sum ecbc9f00
else
VM_SIMD := neon: d16-d31 preserved +ok
VM_FRAMES := $(VM_GL_RECORD)
endif

# vm_background(command, seconds): run it, then stop it as the manager would.
vm_background = -c "$(1) &" -c "waitfor /none $(2)" -c "slay -s TERM nbt-runner" -c "waitfor /none 2"

.PHONY: vm-test
vm-test: $(RUNNER_PROBE_QNX) $(NBT_RUNNER) $(PROBE_MODULE) $(PROBE_GUEST) $(SMOKE_MODULE) $(SMOKE_GUEST) \
		$(CAR_PROBE) $(CAR_PROBE_GUEST) $(VM_CDS_VALUE) $(VM_EVENTS)
	tools/qnx65-vm/run.sh \
		-c "$(VM_ENV) runner-probe-qnx /proc/boot/probe.so" \
		-c "$(VM_ENV) runner-probe-qnx --guest /proc/boot/probe.guest" \
		-c "runner-probe-qnx --guest --expect-fault /proc/boot/probe.guest --crash" \
		-c "runner-probe-qnx --guest --expect-fault --timeout 3 /proc/boot/probe.guest --hang" \
		$(VM_ALIGNMENT) \
		-c "$(VM_SMOKE) /proc/boot/smoke.so" \
		-c "$(VM_SMOKE) /proc/boot/smoke.guest" \
		-c "$(call VM_PAGE,module,so)" \
		-c "$(call VM_PAGE,guest,guest)" \
		$(call vm_background,$(VM_FAKE) nbt-runner --nbt-payload /proc/boot/car-probe.so,25) \
		$(call vm_background,$(VM_FAKE) nbt-runner --nbt-payload /proc/boot/car-probe.guest,40) \
		-x 'settings gen=0 speed=fast' -x 'runner: guest exited status=0' -x '$(VM_FRAMES)' \
		-x 'audio: tone kept up +ok' -x '$(VM_SIMD)' \
		-x 'pixels: 1555 to 565 +ok' -x 'probe: flushed before this' \
		-x 'companion smoke-module event go' -x 'companion smoke-module published rows from 20' \
		-x 'companion smoke-guest event go' -x 'companion smoke-guest published rows from 20' \
		-x 'channels smoke-module diag=0 1af8' -x 'channels smoke-module hud=2 sent=1' \
		-x 'channels smoke-guest diag=0 1af8' -x 'channels smoke-guest hud=2 sent=1' \
		$^

# nbt-asound.so under the car's loader: dlopen, the functions a program asks
# for, and an open without output (tests/asound_probe.c).
ASOUND_PROBE := $(BUILD_DIR)/asound-probe
$(ASOUND_PROBE): $(OBJ_DIR)/qnx/tests/asound_probe.o
	$(call nbt_qnx_link,$@,$<,)

.PHONY: vm-asound
vm-asound: $(ASOUND_PROBE) $(ASOUND_SO)
	tools/qnx65-vm/run.sh -c "asound-probe /proc/boot/nbt-asound.so" \
		-x 'asound-probe: 11 functions, open without output: -19 ' $^

# The video decoder's input channel against a fake streamer under the car's
# kernel (tests/video_mdev_probe.cpp): records whole, a stalled streamer
# leaves the sender within its timeout, a gone one is reported.
VIDEO_PROBE := $(BUILD_DIR)/video-mdev-probe
$(VIDEO_PROBE): $(OBJ_DIR)/qnx/tests/video_mdev_probe.o $(OBJ_DIR)/qnx/src/video_mdev.o
	$(call nbt_qnx_link,$@,$^,)

.PHONY: vm-video
vm-video: $(VIDEO_PROBE)
	tools/qnx65-vm/run.sh -c "video-mdev-probe" \
		-x 'video-mdev-probe: records ok, stalled errno (11|260) after the timeout, gone errno [1-9]' $^

# The UI kit under the car's system (tests/ui_app.cpp): its test pages drawn
# by a module and a guest must have the desktop's digests, NEON and all.
UI_DIGESTS := $(BUILD_DIR)/ui-pages.txt
$(UI_DIGESTS): $(UI_APP)
	NBT_LAUNCH=check NBT_DATA_DIR=$(BUILD_DIR) timeout 60 $(UI_APP) 2>&1 \
		| sed -n 's/.*\(ui page .*\)/\1/p' > $@
	@test "$$(wc -l < $@)" -eq 96 || { echo "ui-app: expected 96 pages"; exit 1; }
VM_UI_RUN = NBT_LAUNCH=check $(VM_ENV) nbt-runner --stop-after-ms 90000 --nbt-payload /proc/boot/ui-app.$(1)
.PHONY: vm-ui
vm-ui: $(NBT_RUNNER) $(BUILD_DIR)/ui-app.so $(BUILD_DIR)/ui-app.guest $(UI_DIGESTS)
	QEMU_RUN_SECS=$${QEMU_RUN_SECS:-400} QEMU_KEEP_LOG=$(BUILD_DIR)/vm-ui.log tools/qnx65-vm/run.sh \
		-c "$(call VM_UI_RUN,so)" -c "$(call VM_UI_RUN,guest)" \
		-x 'ui pages done' $(filter-out $(UI_DIGESTS),$^)
	$(PYTHON) tools/ui_digests.py $(UI_DIGESTS) $(BUILD_DIR)/vm-ui.log module guest

# The original NBT's drawing by the CPU (tests/cpu_app.cpp; the libretro host
# with tests/fake_core.c): each screen's last frame, from a module and a
# guest, must have the sum of tests/cpu_frames.txt, as on the desktop
# (tests/test_cpu.py). For QNX_CPU=x86. VM_CPU_LOG: where the VM's log goes.
CPU_FRAMES := tests/cpu_frames.txt
VM_CPU_LOG ?= $(BUILD_DIR)/vm-cpu.log
VM_CPU_GAME := $(BUILD_DIR)/Still.fake
$(VM_CPU_GAME): | $(BUILD_DIR)
	printf 'STILL GAME' > $@
VM_CPU_ENV := NBT_MOTION=off NBT_FILES_DIR=/proc/boot $(VM_FAKE)
vm_cpu = $(call vm_background,$(VM_CPU_ENV) nbt-runner --nbt-payload /proc/boot/$(3).$(2) $(4),8)
VM_CPU_SCREENS := $(shell sed -n 's/^\([a-z]*\) .*/\1/p' $(CPU_FRAMES) 2>/dev/null)
vm_cpu_screen = $(if $(filter retro,$(1)),$(call vm_cpu,$(1),$(2),retro-fake,--game Still.fake),\
	$(call vm_cpu,$(1),$(2),cpu-app,--screen $(1)))
.PHONY: vm-cpu
vm-cpu: $(NBT_RUNNER) $(BUILD_DIR)/cpu-app.so $(BUILD_DIR)/cpu-app.guest $(BUILD_DIR)/retro-fake.so \
		$(BUILD_DIR)/retro-fake.guest $(VM_CPU_GAME)
	QEMU_RUN_SECS=$${QEMU_RUN_SECS:-400} QEMU_KEEP_LOG=$(VM_CPU_LOG) tools/qnx65-vm/run.sh \
		$(foreach s,$(VM_CPU_SCREENS),$(call vm_cpu_screen,$(s),so) $(call vm_cpu_screen,$(s),guest)) $^
	$(PYTHON) tools/cpu_frames.py $(CPU_FRAMES) $(VM_CPU_LOG)
