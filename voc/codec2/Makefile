# Host build + test of the cfw Codec 2 subset.   make test   (run from voc/codec2)
CC     ?= cc
BUILD  ?= build
UP     := upstream
UP_SRCS := $(addprefix $(UP)/,codec2.c codec2_fft.c interp.c lpc.c lsp.c nlp.c phase.c \
             postfilter.c quantise.c sine.c pack.c) gen/codebook.c gen/codebookd.c c2_stubs.c
OUR_SRCS := c2_alloc.c voc_codec2.c c2_fft.c
CFW_C2 := -DCFW_C2_FFT -DCFW_C2_FAST
DEFS   := $(CFW_C2) -DCODEC2_MODE_EN_DEFAULT=0 -DCODEC2_MODE_3200_EN=1 -DCODEC2_MODE_1600_EN=1
CFLAGS_UP  := -std=gnu11 -O2 -g -w $(DEFS) -include c2_port.h -I. -I$(UP) -fsingle-precision-constant -fno-math-errno
CFLAGS_OUR := -std=c11 -O2 -g -Wall -Wextra -Werror $(DEFS) -I. -I$(UP)

.PHONY: all test codebooks clean
all: $(BUILD)/test_codec2 $(BUILD)/test_c2_fft $(BUILD)/test_c2_fastmath

UP_OBJS  := $(patsubst %.c,$(BUILD)/%.o,$(UP_SRCS))
OUR_OBJS := $(patsubst %.c,$(BUILD)/%.o,$(OUR_SRCS))
$(UP_OBJS): $(BUILD)/%.o: %.c c2_port.h c2_fastmath.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_UP) -c $< -o $@
$(OUR_OBJS): $(BUILD)/%.o: %.c voc_codec2.h c2_alloc.h c2_fft.h gen/c2_fft_tw.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_OUR) -c $< -o $@

$(BUILD)/test_codec2: $(UP_OBJS) $(OUR_OBJS) voc_codec2.h tests/test_codec2.c
	$(CC) $(CFLAGS_OUR) tests/test_codec2.c $(UP_OBJS) $(OUR_OBJS) -lm -o $@

# c2_fft against upstream kiss_fft (kept in upstream/ as the reference; plain malloc here, no pool)
$(BUILD)/test_c2_fft: tests/test_c2_fft.c c2_fft.c c2_fft.h gen/c2_fft_tw.h $(UP)/kiss_fft.c $(UP)/kiss_fftr.c
	@mkdir -p $(BUILD)
	$(CC) -std=gnu11 -O2 -g -Wall -Wextra -I. -I$(UP) -Dcodec2_malloc=malloc -Dcodec2_free=free \
	  tests/test_c2_fft.c c2_fft.c $(UP)/kiss_fft.c $(UP)/kiss_fftr.c -lm -o $@

$(BUILD)/test_c2_fastmath: tests/test_c2_fastmath.c c2_fastmath.h
	@mkdir -p $(BUILD)
	$(CC) -std=c11 -O2 -g -Wall -Wextra -Werror -I. tests/test_c2_fastmath.c -lm -o $@

# Codec 2 with the cfw changes (c2_fft, CFW_C2_FAST) vs plain upstream Codec 2 with kiss_fft (reference build in
# $(BUILD)/kiss, same sources without CFW_C2_FFT / CFW_C2_FAST)
KDEFS := $(filter-out $(CFW_C2),$(DEFS))
K_SRCS := $(UP_SRCS) $(UP)/kiss_fft.c $(UP)/kiss_fftr.c
K_OBJS := $(patsubst %.c,$(BUILD)/kiss/%.o,$(K_SRCS))
$(K_OBJS): $(BUILD)/kiss/%.o: %.c c2_port.h
	@mkdir -p $(dir $@)
	$(CC) $(filter-out $(CFW_C2),$(CFLAGS_UP)) -c $< -o $@
$(BUILD)/test_c2_vectors_kiss: $(K_OBJS) c2_alloc.c voc_codec2.c voc_codec2.h tests/test_c2_vectors.c
	$(CC) $(filter-out $(CFW_C2),$(CFLAGS_OUR)) tests/test_c2_vectors.c c2_alloc.c voc_codec2.c $(K_OBJS) -lm -o $@
$(BUILD)/test_c2_vectors: $(UP_OBJS) $(OUR_OBJS) voc_codec2.h tests/test_c2_vectors.c
	$(CC) $(CFLAGS_OUR) tests/test_c2_vectors.c $(UP_OBJS) $(OUR_OBJS) -lm -o $@
$(BUILD)/c2_ref.bin: $(BUILD)/test_c2_vectors_kiss
	./$(BUILD)/test_c2_vectors_kiss gen $@

test: $(BUILD)/test_codec2 $(BUILD)/test_c2_fft $(BUILD)/test_c2_fastmath $(BUILD)/test_c2_vectors $(BUILD)/c2_ref.bin
	./$(BUILD)/test_c2_fft
	./$(BUILD)/test_c2_fastmath
	./$(BUILD)/test_c2_vectors check $(BUILD)/c2_ref.bin
	./$(BUILD)/test_codec2

# regenerate gen/*.c from the upstream codebook tables
codebooks:
	python3 tools/gen_codebook.py lsp_cb $(foreach i,1 2 3 4 5 6 7 8 9 10,codebook/lsp$(i).txt) > gen/codebook.c
	python3 tools/gen_codebook.py lsp_cbd $(foreach i,1 2 3 4 5 6 7 8 9 10,codebook/dlsp$(i).txt) > gen/codebookd.c

clean:
	rm -rf $(BUILD)
