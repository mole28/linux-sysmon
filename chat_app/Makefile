CC = gcc
CFLAGS = -Wall -Wextra -Werror -g -pthread
LDFLAGS = -pthread

TARGETS = chat_server chat_client

.PHONY: all clean

all: $(TARGETS)

chat_server: chat_server.c chat_common.c chat_common.h
	$(CC) $(CFLAGS) chat_server.c chat_common.c -o chat_server $(LDFLAGS)

chat_client: chat_client.c chat_common.c chat_common.h
	$(CC) $(CFLAGS) chat_client.c chat_common.c -o chat_client $(LDFLAGS)

clean:
	rm -f $(TARGETS)
