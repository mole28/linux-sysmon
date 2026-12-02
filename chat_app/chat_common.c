#define _POSIX_C_SOURCE 200809L

#include "chat_common.h"

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

int build_unix_socket_address(struct sockaddr_un *address, const char *path)
{
    int written = 0;

    if (address == NULL || path == NULL)
    {
        return -1;
    }

    memset(address, 0, sizeof(*address));
    address->sun_family = AF_UNIX;
    written = snprintf(address->sun_path, sizeof(address->sun_path), "%s", path);
    if (written < 0 || (size_t)written >= sizeof(address->sun_path))
    {
        return -1;
    }

    return 0;
}

int ignore_sigpipe_signal(void)
{
    struct sigaction action;

    memset(&action, 0, sizeof(action));
    action.sa_handler = SIG_IGN;
    sigemptyset(&action.sa_mask);
    action.sa_flags = 0;

    return sigaction(SIGPIPE, &action, NULL);
}

int write_all_bytes(int fd, const char *buffer, size_t length)
{
    size_t total_written = 0;
    ssize_t bytes_written = 0;

    while (total_written < length)
    {
        bytes_written = write(fd, buffer + total_written, length - total_written);
        if (bytes_written < 0)
        {
            if (errno == EINTR)
            {
                continue;
            }
            return -1;
        }
        if (bytes_written == 0)
        {
            return -1;
        }
        total_written += (size_t)bytes_written;
    }

    return 0;
}

int send_line_to_socket(int fd, const char *text)
{
    char line[MAX_LINE_LEN + 2];
    int length = 0;

    if (text == NULL)
    {
        return -1;
    }

    length = snprintf(line, sizeof(line), "%s\n", text);
    if (length < 0 || (size_t)length >= sizeof(line))
    {
        return -1;
    }

    return write_all_bytes(fd, line, (size_t)length);
}

int read_line_from_socket(int fd, char *buffer, size_t max_len)
{
    size_t index = 0;
    char ch = 0;
    ssize_t bytes_read = 0;

    if (buffer == NULL || max_len == 0)
    {
        return -1;
    }

    while (1)
    {
        bytes_read = read(fd, &ch, 1);
        if (bytes_read == 0)
        {
            if (index == 0)
            {
                return 0;
            }
            break;
        }
        if (bytes_read < 0)
        {
            return -1;
        }
        if (ch == '\n')
        {
            break;
        }
        if (ch != '\r' && index < max_len - 1)
        {
            buffer[index] = ch;
            index++;
        }
    }

    buffer[index] = '\0';
    return 1;
}
