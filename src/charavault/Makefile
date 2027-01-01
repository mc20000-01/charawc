CC ?= gcc
PKG_CONFIG ?= pkg-config

CFLAGS ?= -O2 -g
CFLAGS += -Wall -Wextra -D_GNU_SOURCE
PKG_CFLAGS := $(shell $(PKG_CONFIG) --cflags gtk+-3.0 libcurl json-c openssl libargon2)
PKG_LIBS := $(shell $(PKG_CONFIG) --libs gtk+-3.0 libcurl json-c openssl libargon2)
CFLAGS += $(PKG_CFLAGS) -pthread
LIBS = $(PKG_LIBS) -pthread -lm

SRCS = crypto.c webauthn.c vaultwarden.c vault.c import.c main.c
OBJS = $(SRCS:.c=.o)

all: charavault

charavault: $(OBJS)
	$(CC) $(CFLAGS) -o $@ $(OBJS) $(LIBS)

%.o: %.c
	$(CC) $(CFLAGS) -c -o $@ $<

crypto_test: test/crypto_test.o crypto.o webauthn.o
	$(CC) $(CFLAGS) -o $@ test/crypto_test.o crypto.o webauthn.o $(shell $(PKG_CONFIG) --libs json-c openssl libargon2) -pthread -lm

test: crypto_test
	./crypto_test

clean:
	rm -f charavault crypto_test $(OBJS) test/*.o

.PHONY: all test clean
