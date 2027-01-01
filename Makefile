# SPDX-License-Identifier: MPL-2.0
SHELL := /bin/bash

# The head unit's CPU for the QNX SDP builds (NBT Manager's libraries, nbt-runner), as QNX names
# its target folders: armle-v7 (NBT Evo) or x86 (the original NBT), built in build/x86 by default.
QNX_CPU ?= armle-v7
ifeq ($(filter armle-v7 x86,$(QNX_CPU)),)
$(error QNX_CPU=$(QNX_CPU): armle-v7 or x86)
endif
ifeq ($(QNX_CPU),x86)
BUILD_DIR ?= build/x86
endif
BUILD_DIR ?= build
override BUILD_DIR := $(abspath $(BUILD_DIR))
OBJ_DIR := $(BUILD_DIR)/obj
LIB_DIR := $(BUILD_DIR)/lib
# Each kind of object rebuilds when its compiler or flags change (nbt-stamp.mk;
# the stamps are written at the end of this file).
include nbt-stamp.mk
stamp = $(OBJ_DIR)/$(1).stamp

# A QNX environment on PATH can set CC/CXX; host builds keep the host compiler.
ifeq ($(origin CC),default)
CC := gcc
endif
ifeq ($(origin CXX),default)
CXX := g++
endif
PYTHON ?= python3

# The QNX SDP is needed only for nbt-runner (runner/runner.mk), which ships
# with NBT Manager: QNX_ENV is its environment script to source. Everything
# else for the head unit builds with the NBT toolchain.
QNX_ENV ?=
QNX_SCREEN_LIBDIR ?=
QCC ?= qcc
# By QNX_CPU: qcc's name for the CPU, the binutils' prefix, the flags only ARM takes (NEON; ARM
# state for the runners, runner/runner.mk) and the link flags (the original NBT's loader is only
# known to read DT_HASH: its libraries carry no other).
ifeq ($(QNX_CPU),x86)
QNX_SDP_CPU := x86
QNX_SDP_TOOLS := ntox86
QNX_SDP_NEON :=
QNX_SDP_ARM_STATE :=
QNX_SDP_LDFLAGS := -Wl,--hash-style=both
else
QNX_SDP_CPU := armv7le
QNX_SDP_TOOLS := ntoarmv7
QNX_SDP_NEON := -Wc,-mfpu=neon
QNX_SDP_ARM_STATE := -Wc,-marm
QNX_SDP_LDFLAGS :=
endif
QNX_AR ?= $(QNX_SDP_TOOLS)-ar
QNX_READELF ?= $(QNX_SDP_TOOLS)-readelf
QNX_NM ?= $(QNX_SDP_TOOLS)-nm
QNX_STRIP ?= $(QNX_SDP_TOOLS)-strip

# Only for check-readers: the manager tree the reader copies come from.
NBT_MGR_DIR ?= ../manager

INC := -Iinclude -Isrc -Ithird_party/libretro-common/include -Ithird_party/font8x8
WARN := -Wall -Wextra -Wno-unused-parameter
HOST_CFLAGS := -std=gnu99 -O2 $(WARN) $(CFLAGS)
HOST_CXXFLAGS := -std=c++11 -O2 $(WARN) -fno-exceptions -fno-rtti $(CXXFLAGS)
ASAN_FLAGS := -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer
ASAN_CFLAGS := -std=gnu99 $(WARN) $(ASAN_FLAGS)
ASAN_CXXFLAGS := -std=c++11 $(WARN) -fno-exceptions -fno-rtti $(ASAN_FLAGS)
HOST_LDLIBS := -lX11 -lEGL -lGLESv2 -lm -ldl -lpthread

# nbt-runner (runner/runner.mk), with the QNX SDP, and the SDK built for it.
QNX_SDP_C_VARIANT := -Vgcc_nto$(QNX_SDP_CPU)
QNX_SDP_CPP_VARIANT := $(QNX_SDP_C_VARIANT)_gpp
QNX_SDP_CFLAGS := $(QNX_SDP_C_VARIANT) -D_QNX_SOURCE -O2 -Wc,-std=gnu99 -Wc,-Wall -Wc,-Wextra $(INC)
QNX_SDP_CXXFLAGS := $(QNX_SDP_CPP_VARIANT) -D_QNX_SOURCE -O2 -Wc,-std=c++11 -Wc,-fno-exceptions \
	-Wc,-fno-rtti -Wc,-Wall -Wc,-Wextra $(INC)
QNX_SDP_DEPFLAGS = -Wp,-MMD,$(@:.o=.d) -Wp,-MP -Wp,-MT,$@
# (No display library on the original NBT: its NVIDIA stack is opened at run time, and its QNX
# Screen is off the loader's path.)
QNX_SDP_LDLIBS := $(if $(filter x86,$(QNX_CPU)),,-lscreen -lEGL -lGLESv2) -lsocket -lm

# QNX 6.5 programs: the NBT toolchain's QNX target (module/flags.mk).
QNX_CFLAGS = $(NBT_QNX_CFLAGS) -O2 -std=gnu99 $(WARN) $(INC) $(NBT_QNX_SDK_INC)
QNX_CXXFLAGS = $(NBT_QNX_CXXFLAGS) -O2 -std=c++11 $(WARN) -fno-exceptions -fno-rtti $(INC) $(NBT_QNX_SDK_INC)
# kdMain is exported: the car's libKD calls it.
QNX_LDLIBS = --dynamic-list=qnx/exports.list $(NBT_QNX_DISPLAY_LIBS) -lsocket -lm

# The bridge readers are verbatim copies of NBT Manager's (see READERS).
READER_FILES := \
	src/readers/touch_input.cpp:src/sdk/touch_input.cpp \
	include/nbt/touch/input.hpp:include/nbt/touch/input.hpp \
	include/nbt/controller_wire.h:include/nbt/controller_wire.h \
	include/nbt/controller/input.hpp:include/nbt/controller/input.hpp \
	include/nbt/gamepad_wire.h:include/nbt/gamepad_wire.h \
	include/nbt/gamepad/input.hpp:include/nbt/gamepad/input.hpp \
	src/readers/controller_wire.cpp:src/sdk/controller_wire.cpp \
	src/readers/controller_input.cpp:src/sdk/controller_input.cpp \
	src/readers/gamepad_wire.cpp:src/sdk/gamepad_wire.cpp \
	src/readers/gamepad_input.cpp:src/sdk/gamepad_input.cpp \
	include/nbt/bridge_hold.h:include/nbt/bridge_hold.h \
	src/readers/bridge_hold.cpp:src/sdk/bridge_hold.cpp \
	include/nbt/diag_wire.h:include/nbt/diag_wire.h \
	src/readers/diag_wire.cpp:src/sdk/diag_wire.cpp \
	include/nbt/companion_wire.h:include/nbt/companion_wire.h \
	src/readers/companion_wire.cpp:src/sdk/companion_wire.cpp \
	include/nbt/most_wire.h:include/nbt/most_wire.h \
	src/readers/most_wire.cpp:src/sdk/most_wire.cpp \
	include/nbt/mic_wire.h:include/nbt/mic_wire.h \
	include/nbt/mic/input.hpp:include/nbt/mic/input.hpp \
	src/readers/mic_wire.cpp:src/sdk/mic_wire.cpp \
	src/readers/mic_input.cpp:src/sdk/mic_input.cpp \
	include/nbt/someip_wire.h:include/nbt/someip_wire.h \
	src/readers/someip_wire.cpp:src/sdk/someip_wire.cpp \
	include/nbt/dsi_wire.h:include/nbt/dsi_wire.h \
	src/readers/dsi_wire.cpp:src/sdk/dsi_wire.cpp \
	include/nbt/accessory_wire.h:include/nbt/accessory_wire.h \
	src/readers/accessory_wire.cpp:src/sdk/accessory_wire.cpp \
	include/nbt/wifi_wire.h:include/nbt/wifi_wire.h \
	src/readers/wifi_wire.cpp:src/sdk/wifi_wire.cpp \
	include/nbt/spp_wire.h:include/nbt/spp_wire.h \
	src/readers/spp_wire.cpp:src/sdk/spp_wire.cpp \
	include/nbt/tap_wire.h:include/nbt/tap_wire.h \
	src/readers/tap_wire.cpp:src/sdk/tap_wire.cpp \
	include/nbt/hud_wire.h:include/nbt/hud_wire.h \
	include/nbt/capture_wire.h:include/nbt/capture_wire.h \
	src/readers/capture_wire.cpp:src/sdk/capture_wire.cpp

SDK_SRC := $(sort $(wildcard src/*.cpp src/*.c src/readers/*.cpp))
MIXER_SRC := mixer/audio_mixer.cpp
GLES2_SRC := $(sort $(wildcard gles2/*.c))
FRONTEND_SRC := $(sort $(wildcard frontend/*.cpp frontend/*.c))
RETRO_SRC := $(sort $(wildcard retro/*.cpp))
# libnbt-tls: nbt::app::TlsClient on mbedTLS (src/tls/nbt_mbedtls_config.h),
# a library of its own for the applications that link it (nbt-sdk.mk).
MBEDTLS_DIR := third_party/mbedtls
MBEDTLS_SRC := $(sort $(wildcard $(MBEDTLS_DIR)/library/*.c))
TLS_SRC := src/tls/tls_client.cpp $(MBEDTLS_SRC)
TLS_INC := -I$(MBEDTLS_DIR)/include -Isrc/tls -DMBEDTLS_CONFIG_FILE='"nbt_mbedtls_config.h"'
# nbt-asound.so: libasound's PCM playback API over AudioPcm (asound/).
ASOUND_SRC := asound/asound_front.cpp asound/asound_queue.cpp

objs = $(patsubst %.cpp,$(OBJ_DIR)/$(1)/%.o,$(filter %.cpp,$(2))) \
	$(patsubst %.c,$(OBJ_DIR)/$(1)/%.o,$(filter %.c,$(2)))
# On the original NBT a QNX program links no GLES 2 (module/flags.mk): libnbt-gl-none, last,
# answers its gl* calls.
libs = $(LIB_DIR)/libnbt-audio-mixer-$(1).a $(LIB_DIR)/libnbt-gles2-$(1).a \
	$(LIB_DIR)/libnbt-sdk-$(1).a $(if $(and $(filter qnx,$(1)),$(filter x86,$(QNX_CPU))),$(LIB_DIR)/libnbt-gl-none-qnx.a)
# The front end and the libretro host, before the libraries above (link order).
front_libs = $(LIB_DIR)/libnbt-retro-$(1).a $(LIB_DIR)/libnbt-frontend-$(1).a
# The UI kit (ui/ui.mk), before the libraries above too.
ui_libs = $(LIB_DIR)/libnbt-ui-$(1).a $(LIB_DIR)/libnbt-ui-text-$(1).a $(LIB_DIR)/libnbt-ui-fonts-$(1).a \
	$(LIB_DIR)/libnbt-lvgl-$(1).a

HOST_LIBS := $(call libs,host)
ASAN_LIBS := $(call libs,asan)
QNX_LIBS := $(call libs,qnx)
# OpenH264 for VideoDecoder on the original NBT, in its own library: its x86
# assembly needs NASM, so only a program that decodes video links it, after
# libnbt-sdk-qnx.a (nbt-sdk.mk's NBT_SDK_H264_QNX_LIBS; tools/h264probe/h264probe.mk).
# Nothing on Evo.
H264_QNX_LIBS := $(if $(filter x86,$(QNX_CPU)),$(LIB_DIR)/libnbt-h264-qnx.a)

UNIT_TEST := $(BUILD_DIR)/sdk-unit-test
# The original NBT's display on a faked NVIDIA stack (tests/kd_test.cpp, tests/fake_kd.c).
KD_TEST := $(BUILD_DIR)/sdk-kd-test
FAKE_KD := $(BUILD_DIR)/fake-kd/libKD.so
KD_PIXELS_TEST := $(BUILD_DIR)/sdk-kd-pixels-test
FAKE_KD_GLES := $(BUILD_DIR)/fake-kd-gles/libKD.so
UNIT_ASAN := $(BUILD_DIR)/sdk-unit-asan
SMOKE := $(BUILD_DIR)/nbt-sdk-smoke
SMOKE_ASAN := $(BUILD_DIR)/nbt-sdk-smoke-asan
SMOKE_QNX := $(BUILD_DIR)/nbt-sdk-smoke-qnx
FRONTEND_TEST := $(BUILD_DIR)/sdk-frontend-test
TLS_TEST := $(BUILD_DIR)/sdk-tls-test
TLS_ASAN := $(BUILD_DIR)/sdk-tls-asan
TLS_PEER := $(BUILD_DIR)/sdk-tls-peer
FRONTEND_ASAN := $(BUILD_DIR)/sdk-frontend-asan
RETRO_APP := $(BUILD_DIR)/nbt-retro-fake
GL_LOOPBACK := $(BUILD_DIR)/sdk-gl-loopback
# The head unit's liba2i_client, faked for AudioPcm's A2I output (tests/sdk_test.cpp).
FAKE_A2I := $(BUILD_DIR)/fake/liba2i_client.so
# Files that answer late: the heartbeat of an application and of a guest (tests/slow_files_test.cpp).
SLOW_FILES_TEST := $(BUILD_DIR)/sdk-slow-files-test
# The module runtime's poll() on the desktop (tests/module_poll_test.c).
MODULE_POLL_TEST := $(BUILD_DIR)/sdk-module-poll-test
# The module runtime's fflush() on the desktop (tests/module_stdio_test.c).
MODULE_STDIO_TEST := $(BUILD_DIR)/sdk-module-stdio-test
ASOUND_SO := $(LIB_DIR)/nbt-asound.so
ASOUND_TEST := $(BUILD_DIR)/sdk-asound-test
# The host build of asound/ reads the toolchain's QNX <sys/asoundlib.h> alone.
ASOUND_HOST_INC := $(BUILD_DIR)/asound-inc

.PHONY: all host libs-host libs-asan libs-qnx libs-qnx-sdp test perf test-asan test-asound check-static-init \
	check-generic check-readers qnx qnx-check qnx-env asound-qnx format clean

all: host

host: libs-host $(UNIT_TEST) $(SMOKE) $(FRONTEND_TEST) $(TLS_TEST) $(TLS_PEER) $(RETRO_APP) $(GL_LOOPBACK) $(FAKE_A2I) \
	$(KD_TEST) $(FAKE_KD) $(KD_PIXELS_TEST) $(FAKE_KD_GLES) $(MODULE_POLL_TEST) $(MODULE_STDIO_TEST) \
	$(SLOW_FILES_TEST)
libs-host: $(HOST_LIBS) $(call front_libs,host) $(call ui_libs,host) $(LIB_DIR)/libnbt-tls-host.a $(LIB_DIR)/libnbt-kd-host.a
libs-asan: $(ASAN_LIBS) $(call front_libs,asan) $(call ui_libs,asan) $(LIB_DIR)/libnbt-tls-asan.a
libs-qnx: $(QNX_LIBS) $(call front_libs,qnx) $(call ui_libs,qnx) $(LIB_DIR)/libnbt-tls-qnx.a
# The UI kit for NBT Manager, with the QNX SDP (ui/ui.mk); on x86 the
# original NBT's display too.
libs-qnx-sdp: $(call ui_libs,qnx-sdp) $(if $(filter x86,$(QNX_CPU)),$(LIB_DIR)/libnbt-kd-qnx-sdp.a)

# --- Objects ---
$(OBJ_DIR)/host/%.o: %.cpp $(call stamp,host)
	@mkdir -p $(dir $@)
	$(CXX) $(INC) $(HOST_CXXFLAGS) -MMD -MP -c $< -o $@

$(OBJ_DIR)/host/%.o: %.c $(call stamp,host)
	@mkdir -p $(dir $@)
	$(CC) $(INC) $(HOST_CFLAGS) -MMD -MP -c $< -o $@

$(OBJ_DIR)/asan/%.o: %.cpp $(call stamp,asan)
	@mkdir -p $(dir $@)
	$(CXX) $(INC) $(ASAN_CXXFLAGS) -MMD -MP -c $< -o $@

$(OBJ_DIR)/asan/%.o: %.c $(call stamp,asan)
	@mkdir -p $(dir $@)
	$(CC) $(INC) $(ASAN_CFLAGS) -MMD -MP -c $< -o $@

$(OBJ_DIR)/qnx/%.o: %.cpp $(call stamp,qnx)
	@mkdir -p $(dir $@)
	$(NBT_QNX_CXX) $(QNX_CXXFLAGS) -MMD -MP -c $< -o $@

$(OBJ_DIR)/qnx/%.o: %.c $(call stamp,qnx)
	@mkdir -p $(dir $@)
	$(NBT_QNX_CC) $(QNX_CFLAGS) -MMD -MP -c $< -o $@

# GCC 4.8 has the SSE2 intrinsics only with -msse2; every NBT's Atom has SSE2.
ifeq ($(QNX_CPU),x86)
$(OBJ_DIR)/qnx-sdp/src/video_kd_rgba.o: QNX_SDP_CXXFLAGS += -Wc,-msse2
endif
$(OBJ_DIR)/qnx-sdp/%.o: %.cpp $(call stamp,qnx-sdp) | qnx-env
	@mkdir -p $(dir $@)
	. "$(QNX_ENV)" && $(QCC) $(QNX_SDP_CXXFLAGS) $(QNX_SDP_DEPFLAGS) -c $< -o $@

$(OBJ_DIR)/qnx-sdp/%.o: %.c $(call stamp,qnx-sdp) | qnx-env
	@mkdir -p $(dir $@)
	. "$(QNX_ENV)" && $(QCC) $(QNX_SDP_CFLAGS) $(QNX_SDP_DEPFLAGS) -c $< -o $@

# --- Libraries ---
define host_lib
$(LIB_DIR)/lib$(1)-$(2).a: $(call objs,$(2),$(3))
	@mkdir -p $$(dir $$@)
	rm -f $$@
	ar rcs $$@ $$^
endef
$(eval $(call host_lib,nbt-sdk,host,$(SDK_SRC)))
$(eval $(call host_lib,nbt-audio-mixer,host,$(MIXER_SRC)))
$(eval $(call host_lib,nbt-gles2,host,$(GLES2_SRC)))
$(eval $(call host_lib,nbt-frontend,host,$(FRONTEND_SRC)))
$(eval $(call host_lib,nbt-retro,host,$(RETRO_SRC)))
$(eval $(call host_lib,nbt-sdk,asan,$(SDK_SRC)))
$(eval $(call host_lib,nbt-audio-mixer,asan,$(MIXER_SRC)))
$(eval $(call host_lib,nbt-gles2,asan,$(GLES2_SRC)))
$(eval $(call host_lib,nbt-frontend,asan,$(FRONTEND_SRC)))
$(eval $(call host_lib,nbt-retro,asan,$(RETRO_SRC)))
$(eval $(call host_lib,nbt-tls,host,$(TLS_SRC)))
$(eval $(call host_lib,nbt-tls,asan,$(TLS_SRC)))

define qnx_lib
$(LIB_DIR)/lib$(1)-qnx.a: $(call objs,qnx,$(2))
	@mkdir -p $$(dir $$@)
	rm -f $$@
	$$(NBT_MOD_AR) rcs $$@ $$(filter %.o,$$^)
endef
$(eval $(call qnx_lib,nbt-sdk,$(SDK_SRC)))
$(eval $(call qnx_lib,nbt-audio-mixer,$(MIXER_SRC)))
$(eval $(call qnx_lib,nbt-gles2,$(GLES2_SRC)))
$(eval $(call qnx_lib,nbt-frontend,$(FRONTEND_SRC)))
$(eval $(call qnx_lib,nbt-retro,$(RETRO_SRC)))
$(eval $(call qnx_lib,nbt-tls,$(TLS_SRC)))
# gl* entry points that do nothing, for QNX programs on the original NBT (libs above).
GL_NONE_C := $(BUILD_DIR)/gl-none/gl_none.c
$(GL_NONE_C): tools/gen_gl_table.py tools/glregistry.py third_party/OpenGL-Registry/xml/gl.xml
	@mkdir -p $(dir $@)
	$(PYTHON) tools/gen_gl_table.py --none third_party/OpenGL-Registry/xml/gl.xml $@
$(OBJ_DIR)/qnx/gl_none.o: $(GL_NONE_C) $(call stamp,qnx)
	@mkdir -p $(dir $@)
	$(NBT_QNX_CC) $(QNX_CFLAGS) -w -c $< -o $@
$(LIB_DIR)/libnbt-gl-none-qnx.a: $(OBJ_DIR)/qnx/gl_none.o
	@mkdir -p $(dir $@)
	rm -f $@
	$(NBT_MOD_AR) rcs $@ $^

# NEON, where a source has it (the head unit's CPU: docs/native-apps.md); the
# same sources build without it for the host.
NEON_SRC := frontend/pixel_convert.cpp
$(call objs,qnx,$(NEON_SRC)): QNX_CXXFLAGS += $(NBT_MOD_NEON)

# The UI kit: libnbt-ui, libnbt-ui-text, libnbt-ui-fonts, libnbt-lvgl (docs/ui.md).
include ui/ui.mk

# mbedTLS's own sources: its configuration, its include directory, its
# warnings left alone.
TLS_TEST_SRC := tests/tls_test.cpp tests/tls_peer.cpp
$(call objs,host,$(TLS_SRC) $(TLS_TEST_SRC)) $(call objs,asan,$(TLS_SRC) $(TLS_TEST_SRC)) \
	$(call objs,qnx,$(TLS_SRC)): INC += $(TLS_INC)
$(call objs,host,$(MBEDTLS_SRC)): HOST_CFLAGS := -std=gnu99 -O2 -w $(CFLAGS)
$(call objs,asan,$(MBEDTLS_SRC)): ASAN_CFLAGS := -std=gnu99 -w $(ASAN_FLAGS)
$(call objs,qnx,$(MBEDTLS_SRC)): WARN := -w

# The SDK for nbt-runner, with the QNX SDP. The runner hosts no video decoder
# (modules and guests have none either), and the manager's release image has
# none of its resource-manager headers.
RUNNER_SDK_SRC := $(filter-out src/video_decoder.cpp src/video_mdev.cpp src/video_mmr.cpp src/video_memory.cpp \
	src/video_renderer.cpp,$(SDK_SRC))
$(LIB_DIR)/libnbt-sdk-qnx-sdp.a: $(call objs,qnx-sdp,$(RUNNER_SDK_SRC)) | qnx-env
	@mkdir -p $(dir $@)
	rm -f $@
	. "$(QNX_ENV)" && $(QNX_AR) rcs $@ $(filter %.o,$^)

# The original NBT's display (nbt/app/video_kd.hpp) alone, for NBT Manager's
# screen and display probe: in libnbt-sdk too (VideoEgl on x86), none of
# whose other parts the manager links.
KD_SRC := src/video_kd.cpp src/video_kd_api.cpp
$(eval $(call host_lib,nbt-kd,host,$(KD_SRC)))
$(LIB_DIR)/libnbt-kd-qnx-sdp.a: $(call objs,qnx-sdp,$(KD_SRC)) | qnx-env
	@mkdir -p $(dir $@)
	rm -f $@
	. "$(QNX_ENV)" && $(QNX_AR) rcs $@ $(filter %.o,$^)

# --- nbt-asound.so ---
$(ASOUND_SO): $(call objs,qnx,$(ASOUND_SRC)) $(LIB_DIR)/libnbt-sdk-qnx.a asound/exports.map
	@mkdir -p $(dir $@)
	$(call nbt_qnx_shared_link,$@,$(filter %.o %.a,$^),-lsocket -lm,nbt-asound.so,asound/exports.map)

asound-qnx: $(ASOUND_SO)

$(call objs,host,$(ASOUND_SRC) tests/asound_test.cpp): INC += -I$(ASOUND_HOST_INC)
$(call objs,host,$(ASOUND_SRC) tests/asound_test.cpp): | $(ASOUND_HOST_INC)/sys/asoundlib.h

$(ASOUND_TEST): $(call objs,host,tests/asound_test.cpp $(ASOUND_SRC)) $(LIB_DIR)/libnbt-sdk-host.a
	$(CXX) $^ $(LDFLAGS) -lm -ldl -lpthread -o $@

# Needs the toolchain (make toolchain) for the QNX header.
test-asound: $(ASOUND_TEST)
	$(ASOUND_TEST)

# --- Host tests ---
# The NVIDIA stack faked (tests/fake_kd.c), one library under the three names
# the window opens; NBT Manager's tests build it too.
$(FAKE_KD): tests/fake_kd.c $(call stamp,host)
$(FAKE_KD_GLES): tests/fake_kd_gles.c tests/fake_kd.c $(call stamp,host)
$(FAKE_KD) $(FAKE_KD_GLES):
	@mkdir -p $(dir $@)
	$(CC) -std=gnu99 -O1 -fPIC -shared $(WARN) $< -o $@
	ln -sfn libKD.so $(dir $@)libEGL.so
	ln -sfn libKD.so $(dir $@)libGLESv2_CM.so
$(KD_TEST): $(OBJ_DIR)/host/tests/kd_test.o $(LIB_DIR)/libnbt-kd-host.a
$(KD_PIXELS_TEST): $(OBJ_DIR)/host/tests/kd_pixels_test.o $(OBJ_DIR)/host/src/video_kd_pixels.o \
		$(OBJ_DIR)/host/src/video_kd_rgba.o \
		$(LIB_DIR)/libnbt-kd-host.a
$(KD_TEST) $(KD_PIXELS_TEST):
	$(CXX) $^ $(LDFLAGS) -ldl -lpthread -o $@

$(MODULE_POLL_TEST): tests/module_poll_test.c module/runtime/sys_poll.c module/runtime/nbt_module.h \
		include/nbt/host_abi.h $(call stamp,host)
	@mkdir -p $(dir $@)
	$(CC) -Iinclude -Imodule/runtime $(HOST_CFLAGS) $< $(LDFLAGS) -o $@

$(MODULE_STDIO_TEST): tests/module_stdio_test.c module/runtime/stdio.c $(call stamp,host)
	@mkdir -p $(dir $@)
	$(CC) $(HOST_CFLAGS) $< $(LDFLAGS) -o $@

$(SLOW_FILES_TEST): tests/slow_files_test.cpp runner/host_files.cpp runner/host_files.h runner/guest_server.c \
		runner/guest_port.h runner/host_sys.c runner/host_sys.h $(HOST_LIBS) $(call stamp,host)
	@mkdir -p $(dir $@)
	$(CC) $(HOST_CFLAGS) $(INC) -Irunner -Icommon -I$(GL_STREAM_DIR) -c runner/guest_server.c -o $@-server.o
	$(CC) $(HOST_CFLAGS) $(INC) -Irunner -Icommon -D_GNU_SOURCE -c runner/host_sys.c -o $@-sys.o
	$(CXX) $(HOST_CXXFLAGS) $(INC) -Irunner -Icommon -I$(GL_STREAM_DIR) tests/slow_files_test.cpp runner/host_files.cpp \
		$@-server.o $@-sys.o $(HOST_LIBS) $(LDFLAGS) -lpthread -o $@

$(FAKE_A2I): tests/fake_a2i_client.cpp include/nbt/app/audio_a2i.hpp $(call stamp,host)
	@mkdir -p $(dir $@)
	$(CXX) $(INC) $(HOST_CXXFLAGS) -fPIC -shared -fvisibility=hidden $< -o $@

$(UNIT_TEST): $(addprefix $(OBJ_DIR)/host/tests/,sdk_test.o sdk_test_audio.o sdk_test_bridge.o sdk_test_mix.o) \
		$(OBJ_DIR)/host/tests/video_test.o \
		$(OBJ_DIR)/host/tests/accessory_test.o $(OBJ_DIR)/host/tests/car_link_test.o $(HOST_LIBS)
	$(CXX) $^ $(LDFLAGS) $(HOST_LDLIBS) -o $@

# The TLS client against mbedTLS's server (tls_test) and OpenSSL's (test_tls.py).
$(TLS_TEST): $(OBJ_DIR)/host/tests/tls_test.o $(LIB_DIR)/libnbt-tls-host.a
	$(CXX) $^ $(LDFLAGS) -o $@

$(TLS_ASAN): $(OBJ_DIR)/asan/tests/tls_test.o $(LIB_DIR)/libnbt-tls-asan.a
	$(CXX) $(ASAN_FLAGS) $^ $(LDFLAGS) -o $@

$(TLS_PEER): $(OBJ_DIR)/host/tests/tls_peer.o $(LIB_DIR)/libnbt-tls-host.a
	$(CXX) $^ $(LDFLAGS) -o $@

$(SMOKE): $(OBJ_DIR)/host/tests/smoke_app.o $(HOST_LIBS)
	$(CXX) $^ $(LDFLAGS) $(HOST_LDLIBS) -o $@

$(FRONTEND_TEST): $(OBJ_DIR)/host/tests/frontend_test.o $(call front_libs,host) $(HOST_LIBS)
	$(CXX) $^ $(LDFLAGS) $(HOST_LDLIBS) -o $@

$(FRONTEND_ASAN): $(OBJ_DIR)/asan/tests/frontend_test.o $(call front_libs,asan) $(ASAN_LIBS)
	$(CXX) $(ASAN_FLAGS) $^ $(LDFLAGS) $(HOST_LDLIBS) -o $@

# The libretro host with a fake core (tests/test_retro.py).
$(RETRO_APP): $(OBJ_DIR)/host/tests/retro_app.o $(OBJ_DIR)/host/tests/fake_core.o \
		$(call front_libs,host) $(call ui_libs,host) $(HOST_LIBS)
	$(CXX) $^ $(LDFLAGS) $(HOST_LDLIBS) -o $@

$(UNIT_ASAN): $(addprefix $(OBJ_DIR)/asan/tests/,sdk_test.o sdk_test_audio.o sdk_test_bridge.o sdk_test_mix.o) \
		$(OBJ_DIR)/asan/tests/video_test.o \
		$(OBJ_DIR)/asan/tests/accessory_test.o $(OBJ_DIR)/asan/tests/car_link_test.o $(ASAN_LIBS)
	$(CXX) $(ASAN_FLAGS) $^ $(LDFLAGS) $(HOST_LDLIBS) -o $@

$(SMOKE_ASAN): $(OBJ_DIR)/asan/tests/smoke_app.o $(ASAN_LIBS)
	$(CXX) $(ASAN_FLAGS) $^ $(LDFLAGS) $(HOST_LDLIBS) -o $@

test: host
	NBT_TEST_FAKE_A2I=$(abspath $(FAKE_A2I)) $(UNIT_TEST)
	$(FRONTEND_TEST)
	$(TLS_TEST)
	$(GL_LOOPBACK)
	$(KD_TEST) $(dir $(FAKE_KD))
	$(KD_PIXELS_TEST) $(dir $(FAKE_KD_GLES))
	$(MODULE_POLL_TEST)
	$(MODULE_STDIO_TEST)
	$(SLOW_FILES_TEST)
	$(UI_TEST)
	$(UI_PERF)
	$(UI_GALLERY) > /dev/null
	@$(MAKE) --no-print-directory ui-art-check
	NBT_SDK_BUILD_DIR=$(BUILD_DIR) $(PYTHON) -m unittest discover -s tests -v
	@$(MAKE) --no-print-directory check-generic

# Performance (before every release, skill release-version): the UI kit's
# cost per move, then the libretro host's menus keeping up with the moves.
# Run at the last release's tag and here, on the same machine, and compare.
perf: $(UI_PERF) $(RETRO_APP)
	$(UI_PERF)
	NBT_SDK_BUILD_DIR=$(BUILD_DIR) $(PYTHON) -m unittest -v \
		tests.test_retro.RetroHostTest.test_the_menu_cursor_arrives_without_more_input

test-asan: $(UNIT_ASAN) $(SMOKE_ASAN) $(FRONTEND_ASAN) $(TLS_ASAN) $(UI_ASAN) $(FAKE_A2I)
	ASAN_OPTIONS=detect_leaks=0 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
		NBT_TEST_FAKE_A2I=$(abspath $(FAKE_A2I)) $(UNIT_ASAN)
	ASAN_OPTIONS=detect_leaks=0 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 $(FRONTEND_ASAN)
	ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 $(TLS_ASAN)
	ASAN_OPTIONS=detect_leaks=0 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 $(UI_ASAN)
	ASAN_OPTIONS=detect_leaks=0 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
		NBT_SDK_BUILD_DIR=$(BUILD_DIR) NBT_SDK_SMOKE=$(SMOKE_ASAN) \
		$(PYTHON) -m unittest discover -s tests

# No object may run code before main (.init_array/.ctors): QNX 6.5's loader
# and the manager's sandbox expect none.
check-static-init: libs-host
	@set -e; \
	for obj in $(call objs,host,$(SDK_SRC) $(MIXER_SRC) $(GLES2_SRC) $(FRONTEND_SRC) $(RETRO_SRC) \
			$(UI_SRC) $(UI_C_SRC)); do \
		ctors="$$(readelf -S "$$obj" | awk '/\.init_array|\.ctors/ {print $$2}')"; \
		if test -n "$$ctors"; then \
			echo "ERROR: static constructor section in $$obj: $$ctors"; exit 1; \
		fi; \
	done; \
	echo "OK: no .init_array/.ctors in SDK objects"

# The SDK stays application-neutral and machine-neutral. The pattern is built
# from pieces so that this file does not match it. Links to the sibling
# repositories (the README's project row) are allowed.
GENERIC_DENY := $(subst _,,d_oom|pr_boom|/ho_me/)
check-generic:
	@if grep -rIinE '$(GENERIC_DENY)' --exclude-dir=build --exclude-dir=.git --exclude=.git --exclude-dir=third_party \
		--exclude-dir=toolchain . \
		| grep -v 'https://github\.com/NBTFoundry/'; then \
		echo "ERROR: application- or machine-specific text in the files above"; exit 1; \
	fi; \
	echo "OK: SDK is application-neutral"

check-readers:
	@test -d "$(NBT_MGR_DIR)/src/sdk" || { echo "NBT_MGR_DIR=$(NBT_MGR_DIR) is not a manager tree"; exit 1; }
	@set -e; status=0; \
	for pair in $(READER_FILES); do \
		ours="$${pair%%:*}"; theirs="$(NBT_MGR_DIR)/$${pair#*:}"; \
		if ! cmp -s "$$ours" "$$theirs"; then echo "DIFFERS: $$ours vs $$theirs"; status=1; fi; \
	done; \
	test $$status -eq 0 && echo "OK: readers match $(NBT_MGR_DIR)"

# --- QNX 6.5 ARMv7: ordinary programs, with the NBT toolchain (no SDP) ---
qnx-env:
	@test -n "$(QNX_ENV)" || { echo "QNX_ENV is not set: make QNX_ENV=/path/to/qnx-env.sh ..."; exit 1; }
	@test -r "$(QNX_ENV)" || { echo "QNX_ENV=$(QNX_ENV) is not readable"; exit 1; }

$(SMOKE_QNX): $(OBJ_DIR)/qnx/tests/smoke_app.o $(QNX_LIBS) qnx/exports.list
	$(call nbt_qnx_link,$@,$(filter %.o %.a,$^),$(QNX_LDLIBS))

# video-probe: the video decoder in the car on a test pattern
# (tests/video_probe_app.cpp); `make video-probe-qnx`, then packaged for a kit.
VIDEO_PROBE_QNX := $(BUILD_DIR)/video-probe-qnx
# Its own variable, not a target-specific one: `private` needs GNU Make 3.82, and the
# QNX 6.5 environment puts its 3.81 first in PATH.
VIDEO_PROBE_LDLIBS = $(if $(filter x86,$(QNX_CPU)),-lsocket -lm,$(QNX_LDLIBS))
$(VIDEO_PROBE_QNX): $(OBJ_DIR)/qnx/tests/video_probe_app.o $(OBJ_DIR)/qnx/tests/video_clip.o \
		$(QNX_LIBS) $(H264_QNX_LIBS) qnx/exports.list
	$(call nbt_qnx_link,$@,$(filter %.o %.a,$^),$(VIDEO_PROBE_LDLIBS))
$(OBJ_DIR)/qnx/tests/video_clip.o: tests/data/avsync-800x480.h264 tests/data/avsync-48k-mono.s16
.PHONY: video-probe-qnx
video-probe-qnx: $(VIDEO_PROBE_QNX)
	$(call qnx_import_check,$(VIDEO_PROBE_QNX))

qnx: libs-qnx libs-h264-qnx $(SMOKE_QNX) $(ASOUND_SO)

# The car runs QNX 6.5.0 SP1: imports must exist there, not just in the 6.6 SDP.
QNX65_SP1_SYSROOT ?= $(HOME)/src/tools/qnx-6.5sp1-tools/sdk/target/qnx6
# qnx_import_check(binaries)
define qnx_import_check
	@if test -d "$(QNX65_SP1_SYSROOT)"; then \
		$(PYTHON) tools/check_qnx_imports.py --sysroot "$(QNX65_SP1_SYSROOT)" --readelf $(NBT_MOD_READELF) $(1); \
	else echo "skipped: no QNX 6.5.0 SP1 sysroot at $(QNX65_SP1_SYSROOT)"; fi
endef

qnx-check: qnx
	$(NBT_MOD_READELF) -h -d $(SMOKE_QNX)
ifneq ($(QNX_CPU),x86)
	@$(NBT_LLVM_BIN)/llvm-nm -D --defined-only $(SMOKE_QNX) | grep -qw kdMain || { echo "kdMain is not exported"; exit 1; }
	@echo "OK: kdMain exported"
endif
	$(call qnx_import_check,$(SMOKE_QNX))
	$(PYTHON) tools/check_shared_lib.py --readelf $(NBT_MOD_READELF) --nm $(NBT_LLVM_BIN)/llvm-nm \
		--exports 'snd_' $(ASOUND_SO)
	$(call qnx_import_check,$(ASOUND_SO))
	$(call qnx_import_check,$(UI_APP_QNX))

# --- Housekeeping ---
FORMAT_FILES = $(filter-out src/readers/% $(foreach p,$(READER_FILES),$(firstword $(subst :, ,$(p)))), \
	$(shell find include src mixer gles2 frontend retro ui/*.cpp ui/*.hpp tests \( -name '*.c' -o -name '*.h' -o -name '*.cpp' -o -name '*.hpp' \)))

format:
	clang-format -i $(FORMAT_FILES)

clean:
	rm -rf $(BUILD_DIR)

DEPS := $(shell find $(OBJ_DIR) -name '*.d' 2>/dev/null)
-include $(DEPS)

# --- Applications without the QNX SDP (docs/native-apps.md) ---
include module/module.mk
include guest/guest.mk
include runner/runner.mk

include tools/h264probe/h264probe.mk
.PHONY: libs-h264-qnx
libs-h264-qnx: $(H264_QNX_LIBS)
ifeq ($(QNX_CPU),x86)
$(OBJ_DIR)/qnx/src/video_decoder.o: INC += $(OH264_INC)
$(LIB_DIR)/libnbt-h264-qnx.a: $(call h264_objs,qnx)
	@mkdir -p $(dir $@)
	rm -f $@
	$(NBT_MOD_AR) rcs $@ $^
endif
include tools/qnx65-vm/vm.mk
include runner/linux.mk
include tests/loopback.mk

# The toolchain's QNX header for the host build of asound/ (NBT_QNX: module/flags.mk).
$(ASOUND_HOST_INC)/sys/asoundlib.h: $(NBT_QNX)/include/sys/asoundlib.h
	@mkdir -p $(dir $@)
	cp $< $@

# The stamps, now that every flag is set.
$(call nbt_stamp,$(call stamp,host),$(CC) $(INC) $(HOST_CFLAGS) | $(CXX) $(INC) $(HOST_CXXFLAGS),$(CC) $(CXX))
$(call nbt_stamp,$(call stamp,asan),$(CC) $(INC) $(ASAN_CFLAGS) | $(CXX) $(INC) $(ASAN_CXXFLAGS),$(CC) $(CXX))
$(call nbt_stamp,$(call stamp,loopback),$(CC) $(LOOPBACK_CFLAGS) | $(CXX) $(INC) $(HOST_CXXFLAGS),$(CC) $(CXX))
$(call nbt_stamp,$(call stamp,qnx),$(NBT_QNX_CC) $(QNX_CFLAGS) | $(NBT_QNX_CXX) $(QNX_CXXFLAGS),,$(NBT_TOOLCHAIN)/VERSION)
$(call nbt_stamp,$(call stamp,linux),$(if $(NBT_LINUX_CFLAGS),$(LINUX_CFLAGS) | $(LINUX_CXXFLAGS)),,$(NBT_TOOLCHAIN)/VERSION)
$(call nbt_stamp,$(call stamp,qnx-sdp),$(if $(QNX_ENV),$(QNX_ENV) $(QCC) $(QNX_SDP_CFLAGS) | $(QNX_SDP_CXXFLAGS) \
	| $(RUNNER_FLAGS)))
$(call nbt_stamp,$(call stamp,module),$(NBT_MOD_CC) $(MODULE_CFLAGS) | $(MODULE_CXXFLAGS) | $(MOD_CFLAGS) \
	| $(MOD_CXXFLAGS) | $(GUEST_CFLAGS),,$(NBT_TOOLCHAIN)/VERSION)
