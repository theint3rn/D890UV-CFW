# proto/m17 for the cfw firmware build (included by the cfw Makefile; glue = app/protos/proto_m17.c)
PROTO_SRCS += $(wildcard proto/m17/src/*.c)
PROTO_INC  += -Iproto/m17/include
# M17 voice needs Codec 2 (voc/codec2, LGPL-2.1)
include voc/codec2/cfw.mk
