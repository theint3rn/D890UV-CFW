# proto/m17 host build + tests.   make test
CC      ?= cc
CFLAGS  ?= -std=c11 -O2 -g -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wno-sign-conversion -Werror
CFLAGS  += -Iinclude $(CFLAGS_EXTRA)
BUILD   ?= build
SRCS    := src/m17_fec.c src/m17_rx.c src/m17_tx.c

.PHONY: all test clean
all: $(BUILD)/test_m17

$(BUILD)/test_m17: $(SRCS) tests/test_m17.c include/m17.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(SRCS) tests/test_m17.c -o $@

test: $(BUILD)/test_m17
	./$(BUILD)/test_m17

clean:
	rm -rf $(BUILD)

# M17 through the cfw MCU-DSP chain (cfw/dsp demodulator + channel simulator)
DSP := ../../dsp
$(BUILD)/test_dsp_loop: $(SRCS) tests/test_dsp_loop.c $(DSP)/dsp_demod.c $(DSP)/test/chansim.c
	@mkdir -p $(BUILD)
	$(CC) -std=gnu11 -O2 -g -Wall -Wextra -Iinclude -I$(DSP) -I$(DSP)/test $(SRCS) tests/test_dsp_loop.c \
	    $(DSP)/dsp_demod.c $(DSP)/test/chansim.c -lm -o $@

test-dsp: $(BUILD)/test_dsp_loop
	./$(BUILD)/test_dsp_loop
.PHONY: test-dsp
