# SPDX-License-Identifier: MPL-2.0
# h264-probe (tools/h264probe/h264_probe.cpp): software H.264 decoding speed
# with openh264 (third_party/openh264, BSD-2-Clause), for Android Auto on the
# original NBT (x86 only: its Atom has no decoder the SDK reaches). Included
# from the top Makefile.
#
#   make h264-probe-host                 the desktop (x86-64), to check it
#   make h264-probe-qnx QNX_CPU=x86      the original NBT (i686, Bonnell)
#   make vm-h264 QNX_CPU=x86             in the x86 QNX 6.5 VM (KVM: the
#                                        host's speed, not the Atom's)

OH264 := third_party/openh264/codec
OH264_CXX_SRC := $(addprefix $(OH264)/common/src/,common_tables.cpp copy_mb.cpp cpu.cpp \
	crt_util_safe_x.cpp deblocking_common.cpp expand_pic.cpp intra_pred_common.cpp mc.cpp \
	memory_align.cpp sad_common.cpp utils.cpp welsCodecTrace.cpp WelsTaskThread.cpp WelsThread.cpp \
	WelsThreadLib.cpp WelsThreadPool.cpp) \
	$(addprefix $(OH264)/decoder/core/src/,au_parser.cpp bit_stream.cpp cabac_decoder.cpp deblocking.cpp \
	decode_mb_aux.cpp decode_slice.cpp decoder.cpp decoder_core.cpp decoder_data_tables.cpp \
	error_concealment.cpp fmo.cpp get_intra_predictor.cpp manage_dec_ref.cpp memmgr_nal_unit.cpp \
	mv_pred.cpp parse_mb_syn_cabac.cpp parse_mb_syn_cavlc.cpp pic_queue.cpp rec_mb.cpp \
	wels_decoder_thread.cpp) \
	$(OH264)/decoder/plus/src/welsDecoderExt.cpp
OH264_ASM_SRC := $(addprefix $(OH264)/common/x86/,cpuid.asm dct.asm deblock.asm expand_picture.asm \
	intra_pred_com.asm mb_copy.asm mc_chroma.asm mc_luma.asm satd_sad.asm vaa.asm) \
	$(addprefix $(OH264)/decoder/core/x86/,dct.asm intra_pred.asm)
OH264_INC := -I$(OH264)/api/wels -I$(OH264)/common/inc -I$(OH264)/decoder/core/inc -I$(OH264)/decoder/plus/inc
NASM ?= nasm

# By kind: host (x86-64) or qnx (i686, the original NBT).
H264_HOST_DEFS := -DX86_ASM
H264_HOST_NASM := -f elf64 -DUNIX64
H264_QNX_DEFS := -DX86_ASM -DX86_32_ASM -DX86_32_PICASM
H264_QNX_NASM := -f elf32 -DX86_32 -DX86_32_PICASM

h264_objs = $(patsubst %.cpp,$(OBJ_DIR)/h264-$(1)/%.o,$(OH264_CXX_SRC)) \
	$(patsubst %.asm,$(OBJ_DIR)/h264-$(1)/%.o,$(OH264_ASM_SRC))

$(OBJ_DIR)/h264-host/%.o: %.cpp
	@mkdir -p $(dir $@)
	$(CXX) -O3 -DNDEBUG -fno-strict-aliasing -w $(H264_HOST_DEFS) $(OH264_INC) -c $< -o $@
$(OBJ_DIR)/h264-host/%.o: %.asm
	@mkdir -p $(dir $@)
	$(NASM) $(H264_HOST_NASM) -I$(OH264)/common/x86/ -o $@ $<
$(OBJ_DIR)/h264-qnx/%.o: %.cpp
	@mkdir -p $(dir $@)
	$(NBT_QNX_CXX) $(NBT_QNX_CXXFLAGS) -O3 -DNDEBUG -fno-strict-aliasing -w $(H264_QNX_DEFS) $(OH264_INC) \
		-Itools/h264probe/compat \
		-c $< -o $@
$(OBJ_DIR)/h264-qnx/%.o: %.asm
	@mkdir -p $(dir $@)
	$(NASM) $(H264_QNX_NASM) -I$(OH264)/common/x86/ -o $@ $<

H264_PROBE_HOST := $(BUILD_DIR)/h264-probe-host
H264_PROBE_QNX := $(BUILD_DIR)/h264-probe-qnx

$(OBJ_DIR)/h264-host/probe.o: tools/h264probe/h264_probe.cpp
	@mkdir -p $(dir $@)
	$(CXX) -O2 -std=c++11 -Wall -Wextra -Werror $(OH264_INC) -c $< -o $@
$(OBJ_DIR)/h264-qnx/probe.o: tools/h264probe/h264_probe.cpp
	@mkdir -p $(dir $@)
	$(NBT_QNX_CXX) $(NBT_QNX_CXXFLAGS) -O2 -std=c++11 -Wall -Wextra -Werror $(OH264_INC) -c $< -o $@

$(H264_PROBE_HOST): $(OBJ_DIR)/h264-host/probe.o $(OBJ_DIR)/host/tests/video_clip.o $(call h264_objs,host)
	$(CXX) $^ -lpthread -o $@

$(H264_PROBE_QNX): $(OBJ_DIR)/h264-qnx/probe.o $(OBJ_DIR)/qnx/tests/video_clip.o $(call h264_objs,qnx)
	$(call nbt_qnx_link,$@,$^,-lm)

.PHONY: h264-probe-host h264-probe-qnx vm-h264
h264-probe-host: $(H264_PROBE_HOST)
	$(H264_PROBE_HOST) --loops 20 --rgb

h264-probe-qnx: $(H264_PROBE_QNX)
	@test "$(QNX_CPU)" = x86 || { echo "h264-probe-qnx: x86 only (QNX_CPU=x86)"; exit 1; }
	$(call qnx_import_check,$(H264_PROBE_QNX))

# Decoding works under the car's kernel and C library: the SDK's clip, then
# paced at 30 pictures a second with two decoder threads.
vm-h264: $(H264_PROBE_QNX)
	@test "$(QNX_CPU)" = x86 || { echo "vm-h264: x86 only (QNX_CPU=x86)"; exit 1; }
	tools/qnx65-vm/run.sh -c "h264-probe-qnx --loops 20 --rgb" -c "h264-probe-qnx --loops 3 --threads 2 --pace 30" \
		-x 'SIZE 800x480' -x 'DECODE pictures=1200 .* errors=0' -x 'PACE fps=30 late=[0-9]+ busy=[0-9]+% cpu=' \
		-x 'RESULT OK' $^

.PHONY: test-software-video
test-software-video: $(BUILD_DIR)/software-video-test
	$<
$(BUILD_DIR)/software-video-test: tests/software_video_test.cpp src/video_decoder.cpp src/video_software.hpp \
		src/video_i420.hpp src/video_nvva.hpp src/video_nvva_h264.hpp $(OBJ_DIR)/host/tests/video_clip.o $(call h264_objs,host) $(LIB_DIR)/libnbt-sdk-host.a
	$(CXX) -std=c++11 -O2 -Wall -Wextra -Werror -DNBT_TEST_SOFTWARE_VIDEO -rdynamic -ldl $(INC) $(OH264_INC) \
		$(filter %.cpp %.o %.a,$^) -lpthread -o $@

ifeq ($(QNX_CPU),x86)
$(BUILD_DIR)/software-video-test-qnx: $(OBJ_DIR)/qnx/tests/software_video_test.o \
		$(OBJ_DIR)/qnx/tests/video_clip.o $(LIB_DIR)/libnbt-sdk-qnx.a $(H264_QNX_LIBS)
	$(call nbt_qnx_link,$@,$^,-lm)
.PHONY: vm-software-video
vm-software-video: $(BUILD_DIR)/software-video-test-qnx
	tools/qnx65-vm/run.sh -c software-video-test-qnx -x "software video: 120 frames" $<
endif
