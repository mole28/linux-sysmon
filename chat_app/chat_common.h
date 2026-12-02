#ifndef CHAT_COMMON_H
#define CHAT_COMMON_H

#include <stddef.h>
#include <sys/types.h>
#include <sys/un.h>

#define CHAT_SOCKET_PATH "/tmp/chat.sock"
#define MAX_CLIENTS 16
#define MAX_USERNAME_LEN 32
#define MAX_MESSAGE_LEN 512
#define MAX_LINE_LEN 600
#define SERVER_BACKLOG 16

int build_unix_socket_address(struct sockaddr_un *address, const char *path);
int ignore_sigpipe_signal(void);
int write_all_bytes(int fd, const char *buffer, size_t length);
int send_line_to_socket(int fd, const char *text);
int read_line_from_socket(int fd, char *buffer, size_t max_len);

#endif
