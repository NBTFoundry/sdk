# SPDX-License-Identifier: MPL-2.0
# Build and link the NBT App SDK from an application's Makefile:
#
#   NBT_SDK_DIR ?= ../sdk
#   NBT_SDK_BUILD_DIR := $(abspath build)/sdk
#   include $(NBT_SDK_DIR)/nbt-sdk.mk
#
#   CXXFLAGS += $(NBT_SDK_INC)
#   app-host: $(APP_OBJS) $(NBT_SDK_HOST_LIBS)
#   	$(CXX) $(APP_OBJS) $(NBT_SDK_HOST_LIBS) $(NBT_SDK_HOST_LDLIBS) -o $@
#
# The SDK is built by its own Makefile (targets libs-host, libs-asan,
# libs-qnx) into NBT_SDK_BUILD_DIR, the QNX libraries with the NBT toolchain.
# QNX_ENV and QNX_SCREEN_LIBDIR (the QNX SDP, only for nbt-runner) are passed on,
# and QNX_CPU (x86: the original NBT; one NBT_SDK_BUILD_DIR per CPU).

# The targets below must not become the including Makefile's default goal.
nbt_sdk_default_goal := $(.DEFAULT_GOAL)

NBT_SDK_DIR ?= ../sdk
override NBT_SDK_ROOT := $(abspath $(NBT_SDK_DIR))
NBT_SDK_BUILD_DIR ?= $(NBT_SDK_ROOT)/build
NBT_SDK_LIB_DIR = $(NBT_SDK_BUILD_DIR)/lib

NBT_SDK_INC := -I$(NBT_SDK_ROOT)/include

# Link order: the mixer uses the SDK; gles2 stands alone.
# On the original NBT (QNX_CPU=x86) a QNX program links no GLES 2: libnbt-gl-none, last, answers its
# gl* calls (they do nothing there: it draws on the CPU).
nbt_sdk_libs = $(NBT_SDK_LIB_DIR)/libnbt-audio-mixer-$(1).a $(NBT_SDK_LIB_DIR)/libnbt-gles2-$(1).a \
	$(NBT_SDK_LIB_DIR)/libnbt-sdk-$(1).a \
	$(if $(and $(filter qnx,$(1)),$(filter x86,$(QNX_CPU))),$(NBT_SDK_LIB_DIR)/libnbt-gl-none-qnx.a)
NBT_SDK_HOST_LIBS = $(call nbt_sdk_libs,host)
NBT_SDK_ASAN_LIBS = $(call nbt_sdk_libs,asan)
NBT_SDK_QNX_LIBS = $(call nbt_sdk_libs,qnx)
# The UI kit (nbt/ui/*.hpp, docs/ui.md) with its fonts and LVGL, then the SDK:
#   CXXFLAGS += $(NBT_SDK_INC) $(NBT_SDK_UI_INC)
#   app-host: $(APP_OBJS) $(NBT_SDK_UI_HOST_LIBS)
nbt_sdk_ui_libs = $(NBT_SDK_LIB_DIR)/libnbt-ui-$(1).a $(NBT_SDK_LIB_DIR)/libnbt-ui-text-$(1).a \
	$(NBT_SDK_LIB_DIR)/libnbt-ui-fonts-$(1).a $(NBT_SDK_LIB_DIR)/libnbt-lvgl-$(1).a $(call nbt_sdk_libs,$(1))
NBT_SDK_UI_HOST_LIBS = $(call nbt_sdk_ui_libs,host)
NBT_SDK_UI_ASAN_LIBS = $(call nbt_sdk_ui_libs,asan)
NBT_SDK_UI_QNX_LIBS = $(call nbt_sdk_ui_libs,qnx)
# The texts alone (nbt/ui/text.hpp, a catalog of the application's own), no
# LVGL: for an application that draws nothing (its phone page), then the SDK.
nbt_sdk_text_libs = $(NBT_SDK_LIB_DIR)/libnbt-ui-text-$(1).a $(call nbt_sdk_libs,$(1))
NBT_SDK_TEXT_HOST_LIBS = $(call nbt_sdk_text_libs,host)
NBT_SDK_TEXT_ASAN_LIBS = $(call nbt_sdk_text_libs,asan)
NBT_SDK_TEXT_QNX_LIBS = $(call nbt_sdk_text_libs,qnx)
NBT_SDK_UI_INC := -I$(NBT_SDK_ROOT)/ui/lvgl -isystem $(NBT_SDK_ROOT)/third_party/lvgl \
	-DLV_CONF_INCLUDE_SIMPLE -DLV_LVGL_H_INCLUDE_SIMPLE
# NBT Manager's (QNX SDP, libs-qnx-sdp): the kit alone, compiled by qcc with
# -Wc,-isystem, (NBT_SDK_UI_SDP_INC).
NBT_SDK_UI_SDP_LIBS = $(addprefix $(NBT_SDK_LIB_DIR)/,libnbt-ui-qnx-sdp.a libnbt-ui-text-qnx-sdp.a \
	libnbt-ui-fonts-qnx-sdp.a libnbt-lvgl-qnx-sdp.a)
NBT_SDK_UI_SDP_INC := -I$(NBT_SDK_ROOT)/ui/lvgl -Wc,-isystem,$(NBT_SDK_ROOT)/third_party/lvgl \
	-DLV_CONF_INCLUDE_SIMPLE -DLV_LVGL_H_INCLUDE_SIMPLE
# The front end (libnbt-frontend) and the libretro host (libnbt-retro), for
# applications that use them: put them first, the core (if any) before them.
# The UI kit comes with them.
nbt_sdk_front_libs = $(NBT_SDK_LIB_DIR)/libnbt-retro-$(1).a $(NBT_SDK_LIB_DIR)/libnbt-frontend-$(1).a \
	$(call nbt_sdk_ui_libs,$(1))
NBT_SDK_FRONT_HOST_LIBS = $(call nbt_sdk_front_libs,host)
NBT_SDK_FRONT_ASAN_LIBS = $(call nbt_sdk_front_libs,asan)
NBT_SDK_FRONT_QNX_LIBS = $(call nbt_sdk_front_libs,qnx)
# The TLS client (nbt/app/tls.hpp, on mbedTLS), for applications that use it:
# before the libraries above.
NBT_SDK_TLS_HOST_LIBS = $(NBT_SDK_LIB_DIR)/libnbt-tls-host.a
NBT_SDK_TLS_ASAN_LIBS = $(NBT_SDK_LIB_DIR)/libnbt-tls-asan.a
NBT_SDK_TLS_QNX_LIBS = $(NBT_SDK_LIB_DIR)/libnbt-tls-qnx.a
# libretro.h for an application's own sources (a core brings its own copy).
NBT_SDK_LIBRETRO_INC := -I$(NBT_SDK_ROOT)/third_party/libretro-common/include

NBT_SDK_HOST_LDLIBS := -lX11 -lEGL -lGLESv2 -lm -ldl -lpthread
# A QNX 6.5 program with the SDK, built without the QNX SDP (module/flags.mk):
#   app-qnx: $(APP_QNX_OBJS) $(NBT_SDK_QNX_LIBS)
#   	$(call nbt_qnx_link,$@,$(APP_QNX_OBJS) $(NBT_SDK_QNX_LIBS),$(NBT_SDK_QNX_LDLIBS))
# compiled with $(NBT_QNX_CXX) $(NBT_QNX_CXXFLAGS) $(NBT_QNX_SDK_INC). kdMain must
# be exported for libKD (see qnx/exports.list).
NBT_SDK_QNX_LDLIBS = --dynamic-list=$(NBT_SDK_ROOT)/qnx/exports.list $(NBT_QNX_DISPLAY_LIBS) -lsocket -lm
# "screen" where the unit's programs link libscreen (Evo), empty on the original NBT.
NBT_SDK_SCREEN = $(if $(filter x86,$(QNX_CPU)),,screen)
# Programs that present through VideoDecoder or have no graphics of their own.
NBT_SDK_PROJECTION_LDLIBS = --dynamic-list=$(NBT_SDK_ROOT)/qnx/exports.list $(if $(NBT_SDK_SCREEN),-lscreen) -lsocket -lm

NBT_SDK_MAKE = $(MAKE) --no-print-directory -C $(NBT_SDK_ROOT) BUILD_DIR=$(NBT_SDK_BUILD_DIR) \
	QNX_ENV="$(QNX_ENV)" QNX_SCREEN_LIBDIR="$(QNX_SCREEN_LIBDIR)" NBT_TOOLCHAIN="$(NBT_TOOLCHAIN)" \
	NBT_MOD_UNALIGNED="$(NBT_MOD_UNALIGNED)" NBT_MOD_ALIGN_CHECK="$(NBT_MOD_ALIGN_CHECK)" \
	$(if $(QNX_CPU),QNX_CPU=$(QNX_CPU))

# Each nbt-sdk-* target below is a sub-make of the SDK into the same build
# folder, and make -j runs them at once: two that build a same file must be
# ordered (tests/test_submakes.py checks it).
.PHONY: nbt-sdk-host nbt-sdk-asan nbt-sdk-qnx nbt-sdk-qnx-sdp
nbt-sdk-host:
	+@$(NBT_SDK_MAKE) libs-host
nbt-sdk-asan:
	+@$(NBT_SDK_MAKE) libs-asan
nbt-sdk-qnx:
	+@$(NBT_SDK_MAKE) libs-qnx
# After the runner: on x86 both build the original NBT's display (src/video_kd*).
nbt-sdk-qnx-sdp: | nbt-sdk-runner
	+@$(NBT_SDK_MAKE) libs-qnx-sdp
# OpenH264 for nbt::app::VideoDecoder on the original NBT (x86 assembly: needs
# NASM). Only a program that decodes video links it, after the SDK libraries:
#   $(call nbt_qnx_link,$@,$(OBJS) $(NBT_SDK_QNX_LIBS) $(NBT_SDK_H264_QNX_LIBS),...)
# Empty on NBT Evo.
NBT_SDK_H264_QNX_LIBS = $(if $(filter x86,$(QNX_CPU)),$(NBT_SDK_LIB_DIR)/libnbt-h264-qnx.a)
.PHONY: nbt-sdk-h264-qnx
nbt-sdk-h264-qnx: | nbt-sdk-qnx
	+@$(NBT_SDK_MAKE) libs-h264-qnx

$(sort $(NBT_SDK_FRONT_HOST_LIBS) $(NBT_SDK_TEXT_HOST_LIBS) $(NBT_SDK_TLS_HOST_LIBS)): nbt-sdk-host ;
$(sort $(NBT_SDK_FRONT_ASAN_LIBS) $(NBT_SDK_TEXT_ASAN_LIBS) $(NBT_SDK_TLS_ASAN_LIBS)): nbt-sdk-asan ;
$(sort $(NBT_SDK_FRONT_QNX_LIBS) $(NBT_SDK_TEXT_QNX_LIBS) $(NBT_SDK_TLS_QNX_LIBS)): nbt-sdk-qnx ;
$(NBT_SDK_UI_SDP_LIBS): nbt-sdk-qnx-sdp ;
$(NBT_SDK_LIB_DIR)/libnbt-h264-qnx.a: nbt-sdk-h264-qnx ;
# An application's check-static-init runs the SDK's ($(NBT_SDK_MAKE)
# check-static-init), which checks the host libraries' objects: they are built
# first, by nbt-sdk-host, never by both sub-makes at once.
check-static-init: | nbt-sdk-host

# --- Without the QNX SDP: modules and guests, run by nbt-runner ---
# (docs/native-apps.md) Compile with $(NBT_MOD_CC) $(NBT_MOD_CFLAGS) or
# $(NBT_MOD_CXX) $(NBT_MOD_CXXFLAGS) plus the application's own flags, then
# link and check one of:
#   app.so: $(OBJS) $(NBT_SDK_MOD_DEPS)       a module (not GPL/LGPL)
#   	$(call nbt_module_link,$@,$(OBJS),<SPDX licence of OBJS>)
#   app.guest: $(OBJS) $(NBT_SDK_MOD_DEPS)    a guest (GPL/LGPL allowed)
#   	$(call nbt_guest_link,$@,$(OBJS),<SPDX licence of OBJS>)
NBT_MOD_ROOT := $(NBT_SDK_ROOT)
NBT_MOD_BUILD := $(abspath $(NBT_SDK_BUILD_DIR))
include $(NBT_SDK_ROOT)/module/flags.mk
# Build stamps for the application's own objects: $(call nbt_stamp,...)
# (nbt-stamp.mk).
include $(NBT_SDK_ROOT)/nbt-stamp.mk
NBT_SDK_MOD_DEPS = $(NBT_MOD_LINK_DEPS) $(NBT_GUEST_RT_OBJS)

# A test package's executable for today's NBT Manager: nbt-runner with the
# payload appended (built with the QNX SDP: needs QNX_ENV and QNX_SCREEN_LIBDIR).
#   $(NBT_SDK_BUNDLE) app.so app-bundle
NBT_SDK_RUNNER = $(NBT_SDK_BUILD_DIR)/nbt-runner
NBT_SDK_BUNDLE = $(NBT_PYTHON) $(NBT_SDK_ROOT)/tools/nbt_bundle.py $(NBT_SDK_RUNNER)
# An application's VM test: QNX 6.5 SP1 under QEMU (docs/native-apps.md,
# "Testing without a head unit") with nbt-runner and the payload in its boot
# image. QNX_ENV and QNX_SCREEN_LIBDIR come from the command line or the
# environment; the application's Makefile need not name them.
#   vm-test: $(NBT_SDK_RUNNER) app.so
#   	$(NBT_SDK_VM_RUN) -c "nbt-runner --nbt-payload /proc/boot/app.so" -x 'expected' $^
NBT_SDK_VM_RUN = $(NBT_SDK_ROOT)/tools/qnx65-vm/run.sh
# Any payload appended to an application's executable, for a companion program
# the application starts itself (nbt/app/child.hpp):
#   $(NBT_SDK_APPEND) app companion app-with-companion
NBT_SDK_APPEND = $(NBT_PYTHON) $(NBT_SDK_ROOT)/tools/nbt_payload.py

# nbt-asound.so: libasound's PCM playback API over the SDK's audio output (the
# manager's mixer, else the Native audio output), for a program an application
# carries that loads its libasound at run time (docs/api.md, "Audio"). Built
# with the NBT toolchain; the program is pointed at it, not linked with it.
NBT_SDK_ASOUND = $(NBT_SDK_LIB_DIR)/nbt-asound.so

.PHONY: nbt-sdk-runner nbt-sdk-mod nbt-sdk-asound
nbt-sdk-runner:
	+@$(NBT_SDK_MAKE) nbt-runner
$(NBT_SDK_RUNNER): nbt-sdk-runner ;
nbt-sdk-mod:
	+@$(NBT_SDK_MAKE) libs-mod guest-runtime
# nbt-asound.so links libnbt-sdk-qnx.a: after nbt-sdk-qnx, which builds it.
nbt-sdk-asound: | nbt-sdk-qnx
	+@$(NBT_SDK_MAKE) asound-qnx
$(NBT_SDK_ASOUND): nbt-sdk-asound ;
# (the toolchain's own files are not the SDK's to make: module/flags.mk)
$(filter-out $(NBT_MOD_SYSROOT)/%,$(NBT_SDK_MOD_DEPS)): nbt-sdk-mod ;

.DEFAULT_GOAL := $(nbt_sdk_default_goal)
