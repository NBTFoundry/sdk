# SPDX-License-Identifier: MPL-2.0
# Building NBT application modules and guests (docs/native-apps.md): the one
# definition of their compiler and linker settings, used by the SDK's own
# rules (module/module.mk, guest/guest.mk) and by applications (nbt-sdk.mk).
# Before including, set:
#   NBT_MOD_ROOT    the SDK checkout (absolute)
#   NBT_MOD_BUILD   the SDK build directory (absolute)
# and optionally:
#   NBT_TOOLCHAIN        the NBT toolchain (default: the release below, where
#                        "make toolchain" in the SDK installs it)
#   QNX_CPU              the head unit's CPU, as QNX names it: armle-v7 (NBT
#                        Evo, the default) or x86 (the original NBT)
#   NBT_MOD_UNALIGNED    1 to allow unaligned accesses (see below; ARM only)
#   NBT_MOD_ALIGN_CHECK  1 to trap misaligned C and C++ accesses in test builds

# The NBT toolchain (github.com/NBTFoundry/toolchains): clang, lld and the
# runtime every module and guest links statically (picolibc, compiler-rt,
# libc++), with the C library headers the module runtime implements.
NBT_TOOLCHAIN_VERSION := 1.6.0
NBT_TOOLCHAIN ?= $(NBT_MOD_ROOT)/toolchain/nbt-toolchain-$(NBT_TOOLCHAIN_VERSION)
NBT_LLVM_BIN := $(NBT_TOOLCHAIN)/bin
NBT_MOD_CC := $(NBT_LLVM_BIN)/clang
NBT_MOD_CXX := $(NBT_LLVM_BIN)/clang++
NBT_MOD_AR := $(NBT_LLVM_BIN)/llvm-ar
NBT_MOD_LD := $(NBT_LLVM_BIN)/ld.lld
NBT_MOD_READELF := $(NBT_LLVM_BIN)/llvm-readelf
NBT_PYTHON ?= python3

# Payloads are built for one CPU, and the runner of that CPU runs them (the
# same sources: one SDK for both units).
QNX_CPU ?= armle-v7
ifeq ($(filter armle-v7 x86,$(QNX_CPU)),)
$(error QNX_CPU=$(QNX_CPU): armle-v7 or x86)
endif
# The ARM runtime comes in two variants. NBT_MOD_UNALIGNED=1 allows unaligned
# accesses: faster (picolibc's ARMv7-A memcpy needs them) but faulting on
# boards with strict alignment (the QEMU VM); whether the head unit allows
# them is a car-session result. x86 has one (toolchain 1.4.0 or newer).
NBT_MOD_UNALIGNED ?= 0
NBT_MOD_ALIGN_CHECK ?= 0
ifeq ($(NBT_MOD_ALIGN_CHECK)$(NBT_MOD_UNALIGNED),11)
$(error NBT_MOD_ALIGN_CHECK=1 requires the aligned runtime (NBT_MOD_UNALIGNED=0))
endif
ifeq ($(QNX_CPU),x86)
NBT_MOD_SYSROOT := $(NBT_TOOLCHAIN)/i686-nbt
NBT_MOD_RUNTIME := $(NBT_MOD_SYSROOT)/runtime
# What only ARM has: NEON, for the code that uses it.
NBT_MOD_NEON :=
# Exceptions unwind through .eh_frame and its index (module/module.ld).
NBT_MOD_CPU_LDFLAGS := --eh-frame-hdr
# Where QNX links executables on each CPU (guests load there).
NBT_GUEST_BASE := 0x08048000
else
NBT_MOD_SYSROOT := $(NBT_TOOLCHAIN)/armv7a-nbt
NBT_MOD_RUNTIME := $(NBT_MOD_SYSROOT)/$(if $(filter 1,$(NBT_MOD_UNALIGNED)),unaligned,aligned)
NBT_MOD_NEON := -mfpu=neon
NBT_MOD_CPU_LDFLAGS :=
NBT_GUEST_BASE := 0x100000
endif
# What the runtime was compiled with, which code linking it must match: on
# ARM, ARMv7-A, soft-float calling convention with VFPv3-D16, ARM state,
# int-size enums; on x86, i686 for the Atom, unsigned plain char
# (NBT_TARGET_ARCH); PIC, emulated TLS (NBT_TARGET_CODEGEN); the POSIX
# features the module runtime provides (NBT_TARGET_DEFS, and for C++
# NBT_TARGET_CXX_DEFS).
-include $(NBT_MOD_RUNTIME)/target.mk
NBT_MOD_ARCH := $(NBT_TARGET_ARCH)

# Toolchain 1.2.0 supports the flags but predates the target.mk variable.
NBT_TARGET_ALIGN_CHECK_FLAGS ?= -fsanitize=alignment -fsanitize-trap=alignment
NBT_MOD_ALIGN_FLAGS := $(if $(filter 1,$(NBT_MOD_ALIGN_CHECK)),$(NBT_TARGET_ALIGN_CHECK_FLAGS))
NBT_MOD_COMMON := $(NBT_MOD_ARCH) $(NBT_TARGET_CODEGEN) -fvisibility=hidden -ffunction-sections -fdata-sections
# Khronos headers without platform types.
NBT_MOD_DEFS := $(NBT_TARGET_DEFS) -DEGL_NO_PLATFORM_SPECIFIC_TYPES
NBT_MOD_SDK_INC := -I$(NBT_MOD_ROOT)/include -I$(NBT_MOD_ROOT)/third_party/OpenGL-Registry/api \
	-I$(NBT_MOD_ROOT)/third_party/EGL-Registry/api
NBT_MOD_LIBC_INC := -isystem $(NBT_MOD_SYSROOT)/include -isystem $(NBT_MOD_RUNTIME)/picolibc/include
NBT_MOD_C_INC := -nostdlibinc $(NBT_MOD_LIBC_INC) $(NBT_MOD_SDK_INC)
# libc++ wraps the C headers: its directory comes first.
NBT_MOD_CXX_INC := -nostdlibinc -nostdinc++ -isystem $(NBT_MOD_RUNTIME)/cxx/include/c++/v1 \
	$(NBT_MOD_LIBC_INC) $(NBT_MOD_SDK_INC)
NBT_MOD_CFLAGS := $(NBT_MOD_COMMON) $(NBT_MOD_ALIGN_FLAGS) $(NBT_MOD_DEFS) $(NBT_MOD_C_INC)
NBT_MOD_CXXFLAGS := $(NBT_MOD_COMMON) $(NBT_MOD_ALIGN_FLAGS) -fvisibility-inlines-hidden \
	$(strip $(NBT_MOD_DEFS) $(NBT_TARGET_CXX_DEFS)) $(NBT_MOD_CXX_INC)

nbt_empty :=
nbt_space := $(nbt_empty) $(nbt_empty)
# Modules: one export, only relative relocations, no loader-run constructors.
NBT_MOD_LDFLAGS := -shared -Bsymbolic --no-undefined --target2=got-rel -z text -z noexecstack \
	-z max-page-size=4096 --hash-style=both --gc-sections --build-id \
	--version-script $(NBT_MOD_ROOT)/module/exports.map -T $(NBT_MOD_ROOT)/module/module.ld \
	-u stdin -u stdout -u stderr$(addprefix $(nbt_space),$(NBT_MOD_CPU_LDFLAGS))
# Guests: static, at QNX's executable address, 4 KiB pages.
NBT_GUEST_LDFLAGS := -static -nostdlib -e _start --image-base=$(NBT_GUEST_BASE) --target2=got-rel \
	-z max-page-size=4096 -z common-page-size=4096 -z noexecstack --gc-sections --build-id \
	-T $(NBT_MOD_ROOT)/module/module.ld -u stdin -u stdout -u stderr$(addprefix $(nbt_space),$(NBT_MOD_CPU_LDFLAGS))
NBT_GUEST_RT_OBJS := $(addprefix $(NBT_MOD_BUILD)/obj/guest/,start.o host.o qnx.o qnx_sync.o \
	$(if $(filter x86,$(QNX_CPU)),,linux.o linux_calls.o) rpc.o media.o crt.o gl_stream.o gl_encode.o)

# The C and C++ runtime every module and guest links, and the SDK for them
# (front end and libretro host first: link order).
NBT_MOD_RT_LIBS := $(NBT_MOD_BUILD)/lib/libnbt-module-rt.a $(NBT_MOD_RUNTIME)/cxx/lib/libc++.a \
	$(NBT_MOD_RUNTIME)/cxx/lib/libunwind.a $(NBT_MOD_RUNTIME)/picolibc/lib/libc.a \
	$(NBT_MOD_RUNTIME)/builtins/libclang_rt.builtins.a
NBT_MOD_SDK_LIBS := $(addprefix $(NBT_MOD_BUILD)/lib/,libnbt-retro-mod.a libnbt-frontend-mod.a \
	libnbt-ui-mod.a libnbt-ui-text-mod.a libnbt-ui-fonts-mod.a libnbt-lvgl-mod.a \
	libnbt-audio-mixer-mod.a libnbt-gles2-mod.a libnbt-sdk-mod.a libnbt-module-gl.a)
NBT_MOD_LINK_DEPS := $(NBT_MOD_SDK_LIBS) $(NBT_MOD_RT_LIBS) $(NBT_MOD_ROOT)/module/module.ld \
	$(NBT_MOD_ROOT)/module/exports.map
NBT_MOD_APP_LIBS := --start-group $(NBT_MOD_SDK_LIBS) $(NBT_MOD_RT_LIBS) --end-group

# Without the toolchain, say how to get it, when something needs it (a build
# without modules or guests does not).
nbt_mod_goal := $(.DEFAULT_GOAL)
$(filter $(NBT_MOD_RUNTIME)/%,$(NBT_MOD_RT_LIBS)):
	$(error No NBT toolchain $(NBT_TOOLCHAIN_VERSION) for $(QNX_CPU) in $(NBT_TOOLCHAIN): run "make toolchain" in the SDK or set NBT_TOOLCHAIN (docs/native-apps.md; x86 needs 1.4.0 or newer))
.DEFAULT_GOAL := $(nbt_mod_goal)

# --- Ordinary QNX 6.5 programs without the QNX SDP: the toolchain's QNX
# target (its target.mk gives NBT_QNX_CFLAGS, NBT_QNX_CXXFLAGS,
# NBT_QNX_LDFLAGS and NBT_QNX_LDLIBS). Compile with
#   $(NBT_QNX_CC) $(NBT_QNX_CFLAGS) / $(NBT_QNX_CXX) $(NBT_QNX_CXXFLAGS)
# (plus $(NBT_QNX_SDK_INC) for the SDK and Khronos headers) and link with
#   $(call nbt_qnx_link,output,objects,libraries such as -lsocket)
# The program links the car's own shared libraries when it starts. On x86
# (QNX_CPU=x86) the toolchain's i686 target (1.4.0 or newer), for the
# original NBT's Atom.
NBT_QNX := $(NBT_TOOLCHAIN)/$(if $(filter x86,$(QNX_CPU)),i686-nbt,armv7a-nbt)/qnx
-include $(NBT_QNX)/target.mk
# The display libraries a program with the SDK links: QNX Screen, EGL and GLES 2
# on NBT Evo; none on the original NBT, whose NVIDIA stack the SDK opens at run
# time (nbt/app/video_kd.hpp) and whose QNX Screen is off the loader's path.
NBT_QNX_DISPLAY_LIBS := $(if $(filter x86,$(QNX_CPU)),,-lscreen -lEGL -lGLESv2)
NBT_QNX_CC := $(NBT_LLVM_BIN)/clang
NBT_QNX_CXX := $(NBT_LLVM_BIN)/clang++
NBT_QNX_SDK_INC := -I$(NBT_MOD_ROOT)/include -I$(NBT_MOD_ROOT)/third_party/OpenGL-Registry/api \
	-I$(NBT_MOD_ROOT)/third_party/EGL-Registry/api -DEGL_NO_PLATFORM_SPECIFIC_TYPES
# $(call nbt_qnx_link,output,objects,libraries)
define nbt_qnx_link
	@test -n "$(NBT_QNX_LDFLAGS)" || { echo "No QNX target in the NBT toolchain at $(NBT_TOOLCHAIN): run \"make toolchain\" in the SDK or set NBT_TOOLCHAIN"; exit 1; }
	$(NBT_MOD_LD) $(NBT_QNX_LDFLAGS) -Map $(1).map -o $(1) $(2) $(3) $(NBT_QNX_LDLIBS)
endef

# $(call nbt_qnx_shared_link,output,objects,libraries,soname,version script)
# A shared library the car's loader opens for a QNX 6.5 program (dlopen):
# the program's link flags without its start file, entry and load address.
define nbt_qnx_shared_link
	@test -n "$(NBT_QNX_LDFLAGS)" || { echo "No QNX target in the NBT toolchain at $(NBT_TOOLCHAIN): run \"make toolchain\" in the SDK or set NBT_TOOLCHAIN"; exit 1; }
	$(NBT_MOD_LD) -shared -soname $(4) --version-script $(5) --no-undefined -z text \
		$(filter-out $(NBT_QNX)/lib/crt1.o -e _start --image-base=%,$(NBT_QNX_LDFLAGS)) \
		-Map $(1).map -o $(1) $(2) $(3) $(NBT_QNX_LDLIBS)
endef

# --- The runner's Linux target (runner/linux.mk): the EntryNav2, a hard-float
# Linux system. Its target.mk gives NBT_LINUX_CFLAGS, NBT_LINUX_CXXFLAGS,
# NBT_LINUX_LDFLAGS and NBT_LINUX_LDLIBS. Applications need none of it: their
# modules and guests are the ones NBT Evo runs.
NBT_LINUX := $(NBT_TOOLCHAIN)/armv7a-nbt/linux
-include $(NBT_LINUX)/target.mk

# Payload checks: shape, ABI note, no Thumb code and, from the link
# map, licences (GPL/LGPL objects only in a guest).
NBT_MOD_CHECK := $(NBT_PYTHON) $(NBT_MOD_ROOT)/tools/check_module.py --readelf $(NBT_MOD_READELF) \
	--objdump $(NBT_LLVM_BIN)/llvm-objdump$(if $(filter x86,$(QNX_CPU)), --cpu x86)

# $(call nbt_module_link,output,objects,SPDX licence of the objects)
define nbt_module_link
	$(NBT_MOD_LD) $(NBT_MOD_LDFLAGS) -Map $(1).map -o $(1) $(2) $(NBT_MOD_APP_LIBS)
	$(NBT_MOD_CHECK) --map $(1).map --app-license "$(3)" $(1)
endef
# $(call nbt_guest_link,output,objects,SPDX licence of the objects)
define nbt_guest_link
	$(NBT_MOD_LD) $(NBT_GUEST_LDFLAGS) -Map $(1).map -o $(1) $(NBT_GUEST_RT_OBJS) $(2) $(NBT_MOD_APP_LIBS)
	$(NBT_MOD_CHECK) --map $(1).map --app-license "$(3)" $(1)
endef
