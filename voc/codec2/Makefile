# Host build + test of the cfw Codec 2 subset.   make test   (run from voc/codec2)
CC     ?= cc
BUILD  ?= build
UP     := upstream
UP_SRCS := $(addprefix $(UP)/,codec2.c codec2_fft.c kiss_fft.c kiss_fftr.c interp.c lpc.c lsp.c nlp.c phase.c \
             postfilter.c quantise.c sine.c pack.c) gen/codebook.c gen/codebookd.c c2_stubs.c
OUR_SRCS := c2_alloc.c voc_codec2.c
DEFS   := -DCODEC2_MODE_EN_DEFAULT=0 -DCODEC2_MODE_3200_EN=1 -DCODEC2_MODE_1600_EN=1
CFLAGS_UP  := -std=gnu11 -O2 -g -w $(DEFS) -include c2_port.h -I. -I$(UP) -fsingle-precision-constant -fno-math-errno
CFLAGS_OUR := -std=c11 -O2 -g -Wall -Wextra -Werror $(DEFS) -I. -I$(UP)

.PHONY: all test codebooks clean
all: $(BUILD)/test_codec2

UP_OBJS  := $(patsubst %.c,$(BUILD)/%.o,$(UP_SRCS))
OUR_OBJS := $(patsubst %.c,$(BUILD)/%.o,$(OUR_SRCS))
$(UP_OBJS): $(BUILD)/%.o: %.c c2_port.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_UP) -c $< -o $@
$(OUR_OBJS): $(BUILD)/%.o: %.c voc_codec2.h c2_alloc.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_OUR) -c $< -o $@

$(BUILD)/test_codec2: $(UP_OBJS) $(OUR_OBJS) tests/test_codec2.c
	$(CC) $(CFLAGS_OUR) tests/test_codec2.c $(UP_OBJS) $(OUR_OBJS) -lm -o $@

test: $(BUILD)/test_codec2
	./$(BUILD)/test_codec2

# regenerate gen/*.c from the upstream codebook tables
codebooks:
	python3 tools/gen_codebook.py lsp_cb $(foreach i,1 2 3 4 5 6 7 8 9 10,codebook/lsp$(i).txt) > gen/codebook.c
	python3 tools/gen_codebook.py lsp_cbd $(foreach i,1 2 3 4 5 6 7 8 9 10,codebook/dlsp$(i).txt) > gen/codebookd.c

clean:
	rm -rf $(BUILD)
