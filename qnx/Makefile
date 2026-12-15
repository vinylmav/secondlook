QNX_VARIANT ?= gcc_ntox86_64
CC := qcc
CFLAGS := -V$(QNX_VARIANT) -O2 -Wall -Wextra -Werror -Iinclude -I../core
LDFLAGS := -V$(QNX_VARIANT)

CORE_SRCS := ../core/filt.c ../core/qrs.c ../core/pulse.c ../core/sqi.c ../core/rules.c
SLR_SRCS  := ../core/slr.c

BINS := bin/annunciator bin/bedsim bin/verifier bin/slinject bin/slforge bin/wardview bin/sleval

.PHONY: all clean hello

all: $(BINS)

bin:
	mkdir -p bin

bin/annunciator: annunciator/annunciator.c $(CORE_SRCS) include/sl_proto.h include/sl_ring.h | bin
	$(CC) $(CFLAGS) -o $@ annunciator/annunciator.c $(CORE_SRCS) -lm

bin/bedsim: bedsim/bedsim.c $(SLR_SRCS) ../core/rules.c ../core/filt.c ../core/qrs.c ../core/pulse.c ../core/sqi.c include/sl_proto.h include/sl_ring.h | bin
	$(CC) $(CFLAGS) -o $@ bedsim/bedsim.c $(SLR_SRCS) $(CORE_SRCS) -lm

bin/verifier: verifier/verifier.c $(CORE_SRCS) include/sl_proto.h include/sl_ring.h | bin
	$(CC) $(CFLAGS) -o $@ verifier/verifier.c $(CORE_SRCS) -lm

bin/slinject: slinject/slinject.c $(CORE_SRCS) include/sl_proto.h include/sl_ring.h | bin
	$(CC) $(CFLAGS) -o $@ slinject/slinject.c $(CORE_SRCS) -lm

bin/slforge: slforge/slforge.c include/sl_proto.h | bin
	$(CC) $(CFLAGS) -o $@ slforge/slforge.c

bin/wardview: wardview/wardview.c $(CORE_SRCS) include/sl_proto.h include/sl_ring.h | bin
	$(CC) $(CFLAGS) -o $@ wardview/wardview.c $(CORE_SRCS) -lsocket -lm

bin/sleval: sleval/sleval.c $(SLR_SRCS) $(CORE_SRCS) | bin
	$(CC) $(CFLAGS) -o $@ sleval/sleval.c $(SLR_SRCS) $(CORE_SRCS) -lm

hello: hello.c
	$(CC) -V$(QNX_VARIANT) -O2 -Wall -Wextra -Werror -o $@ $<

clean:
	rm -rf bin hello *.o *.d
