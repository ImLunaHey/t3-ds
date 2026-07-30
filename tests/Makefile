CC ?= cc
CFLAGS := -std=c11 -Wall -Wextra -Werror -pedantic -g -I../include

.PHONY: all clean

all: test_protocol
	./test_protocol

test_protocol: test_protocol.c ../source/json.c ../source/protocol.c ../source/http.c ../source/client.c
	$(CC) $(CFLAGS) $^ -o $@

clean:
	rm -f test_protocol
