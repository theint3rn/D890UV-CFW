# Codec 2 (LGPL-2.1, upstream subset: 3200 + 1600 only) for the cfw firmware build; included by the cfw Makefile
# (paths relative to the cfw root, $(BUILD) set before the include). Upstream files compile unmodified with
# c2_port.h force-included (pool allocator, no stdio, NDEBUG). Upstream has one unused variable -> -Wno-unused-variable
# on its objects only. CFW_C2_FFT: the FFT is c2_fft.c (radix-4, real-input aware) instead of kiss_fft (the only
# upstream change, marked in upstream/codec2_fft.[ch]; see README.md). CFW_C2_FAST: decoder speed-ups (marked
# branches in upstream/*.c, c2_fastmath.h; README.md).
C2_DIR   := voc/codec2
C2_UP    := $(C2_DIR)/upstream
C2_SRCS  := $(addprefix $(C2_UP)/,codec2.c codec2_fft.c interp.c lpc.c lsp.c nlp.c phase.c \
              postfilter.c quantise.c sine.c pack.c) \
            $(C2_DIR)/gen/codebook.c $(C2_DIR)/gen/codebookd.c $(C2_DIR)/c2_stubs.c $(C2_DIR)/c2_alloc.c \
            $(C2_DIR)/voc_codec2.c $(C2_DIR)/c2_fft.c
C2_INC   := -I$(C2_DIR) -I$(C2_UP)
C2_DEFS  := -DCFW_C2_FFT -DCFW_C2_FAST -DCODEC2_MODE_EN_DEFAULT=0 -DCODEC2_MODE_3200_EN=1 -DCODEC2_MODE_1600_EN=1

SRCS      += $(C2_SRCS)
PROTO_INC += $(C2_INC)
$(BUILD)/$(C2_DIR)/%.o: CFLAGS += $(C2_DEFS)
$(BUILD)/$(C2_UP)/%.o $(BUILD)/$(C2_DIR)/gen/%.o $(BUILD)/$(C2_DIR)/c2_stubs.o: \
    CFLAGS += -include $(C2_DIR)/c2_port.h -Wno-unused-variable
