QNX_VARIANT ?= gcc_ntox86_64
CC ?= qcc
CFLAGS := -V$(QNX_VARIANT) -O2 -Wall -Wextra -Werror

.PHONY: all clean hello

all: hello

hello: hello.c
	$(CC) $(CFLAGS) -o $@ $<

clean:
	rm -f hello *.o *.d
