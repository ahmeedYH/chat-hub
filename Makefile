# ============================================================
#  Chat Hub – Makefile
# ============================================================

CC      = gcc
CFLAGS  = -Wall -Wextra -pedantic -std=c11 -g
LDFLAGS = -lpthread

SERVER_SRC = server/chat_serverd.c
CLIENT_SRC = client/chat_client.c

SERVER_BIN = chat_serverd
CLIENT_BIN = chat_client

.PHONY: all clean

all: $(SERVER_BIN) $(CLIENT_BIN)

$(SERVER_BIN): $(SERVER_SRC) common/protocol.h
	$(CC) $(CFLAGS) -o $@ $(SERVER_SRC) $(LDFLAGS)

$(CLIENT_BIN): $(CLIENT_SRC) common/protocol.h
	$(CC) $(CFLAGS) -o $@ $(CLIENT_SRC) $(LDFLAGS)

clean:
	rm -f $(SERVER_BIN) $(CLIENT_BIN) chat_history.log
