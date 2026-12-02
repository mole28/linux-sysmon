#define _POSIX_C_SOURCE 200809L

#include "chat_common.h"

#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static int g_socket_fd = -1;
static pthread_t g_main_thread;
static pthread_mutex_t g_console_mutex = PTHREAD_MUTEX_INITIALIZER;
static volatile sig_atomic_t g_client_running = 1;

static void handle_client_signal(int signum)
{
    (void)signum;
    g_client_running = 0;
}

static int install_client_signal_handlers(void)
{
    struct sigaction action;

    if (ignore_sigpipe_signal() == -1)
    {
        return -1;
    }

    memset(&action, 0, sizeof(action));
    action.sa_handler = handle_client_signal;
    sigemptyset(&action.sa_mask);
    action.sa_flags = 0;

    if (sigaction(SIGINT, &action, NULL) == -1)
    {
        return -1;
    }
    if (sigaction(SIGTERM, &action, NULL) == -1)
    {
        return -1;
    }
    if (sigaction(SIGUSR1, &action, NULL) == -1)
    {
        return -1;
    }

    return 0;
}

static int validate_username(int argc, char *argv[])
{
    size_t length = 0;

    if (argc != 2)
    {
        fprintf(stderr, "Usage: %s <username>\n", argv[0]);
        return -1;
    }

    length = strlen(argv[1]);
    if (length == 0 || length >= MAX_USERNAME_LEN)
    {
        fprintf(stderr, "Username must be 1 to %d characters.\n", MAX_USERNAME_LEN - 1);
        return -1;
    }

    if (strchr(argv[1], '\n') != NULL || strchr(argv[1], '\r') != NULL)
    {
        fprintf(stderr, "Username cannot contain newline characters.\n");
        return -1;
    }

    return 0;
}

static int connect_to_chat_server(const char *path)
{
    struct sockaddr_un address;
    int sock_fd = -1;

    sock_fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (sock_fd == -1)
    {
        perror("socket");
        return -1;
    }

    if (build_unix_socket_address(&address, path) == -1)
    {
        close(sock_fd);
        return -1;
    }

    if (connect(sock_fd, (struct sockaddr *)&address, sizeof(address)) == -1)
    {
        perror("connect");
        close(sock_fd);
        return -1;
    }

    return sock_fd;
}

static void print_prompt_locked(void)
{
    fputs("> ", stdout);
    fflush(stdout);
}

static void print_prompt(void)
{
    pthread_mutex_lock(&g_console_mutex);
    if (g_client_running)
    {
        print_prompt_locked();
    }
    pthread_mutex_unlock(&g_console_mutex);
}

static void print_incoming_message(const char *message)
{
    pthread_mutex_lock(&g_console_mutex);
    printf("\r\033[K%s\n", message);
    if (g_client_running)
    {
        print_prompt_locked();
    }
    pthread_mutex_unlock(&g_console_mutex);
}

static void print_status_message(const char *message)
{
    pthread_mutex_lock(&g_console_mutex);
    printf("\r\033[K%s\n", message);
    fflush(stdout);
    pthread_mutex_unlock(&g_console_mutex);
}

static void strip_trailing_newlines(char *text)
{
    size_t length = strlen(text);

    while (length > 0 && (text[length - 1] == '\n' || text[length - 1] == '\r'))
    {
        text[length - 1] = '\0';
        length--;
    }
}

static void *receive_thread_entry(void *arg)
{
    char buffer[MAX_LINE_LEN];
    int status = 0;

    (void)arg;

    while (g_client_running)
    {
        status = read_line_from_socket(g_socket_fd, buffer, sizeof(buffer));
        if (status > 0)
        {
            print_incoming_message(buffer);
            continue;
        }
        if (g_client_running)
        {
            g_client_running = 0;
            print_status_message("[CLIENT] Server disconnected.");
            pthread_kill(g_main_thread, SIGUSR1);
        }
        break;
    }

    return NULL;
}

static void run_input_loop(void)
{
    char input[MAX_MESSAGE_LEN];

    print_prompt();

    while (g_client_running)
    {
        if (fgets(input, sizeof(input), stdin) == NULL)
        {
            if (g_client_running)
            {
                print_status_message("[CLIENT] Input closed. Exiting...");
            }
            g_client_running = 0;
            break;
        }

        if (!g_client_running)
        {
            break;
        }

        strip_trailing_newlines(input);

        if (strcmp(input, "/quit") == 0)
        {
            send_line_to_socket(g_socket_fd, "/quit");
            g_client_running = 0;
            break;
        }

        if (input[0] != '\0')
        {
            if (send_line_to_socket(g_socket_fd, input) == -1)
            {
                g_client_running = 0;
                print_status_message("[CLIENT] Failed to send message.");
                break;
            }
        }

        print_prompt();
    }
}

static void shutdown_client(pthread_t receiver_thread)
{
    g_client_running = 0;
    if (g_socket_fd >= 0)
    {
        shutdown(g_socket_fd, SHUT_RDWR);
    }
    pthread_join(receiver_thread, NULL);
    if (g_socket_fd >= 0)
    {
        close(g_socket_fd);
        g_socket_fd = -1;
    }
    pthread_mutex_destroy(&g_console_mutex);
}

int main(int argc, char *argv[])
{
    pthread_t receiver_thread;
    char banner[MAX_LINE_LEN];

    if (validate_username(argc, argv) == -1)
    {
        return EXIT_FAILURE;
    }

    if (install_client_signal_handlers() == -1)
    {
        perror("sigaction");
        return EXIT_FAILURE;
    }

    g_socket_fd = connect_to_chat_server(CHAT_SOCKET_PATH);
    if (g_socket_fd == -1)
    {
        return EXIT_FAILURE;
    }

    if (send_line_to_socket(g_socket_fd, argv[1]) == -1)
    {
        perror("write");
        close(g_socket_fd);
        return EXIT_FAILURE;
    }

    g_main_thread = pthread_self();
    if (pthread_create(&receiver_thread, NULL, receive_thread_entry, NULL) != 0)
    {
        perror("pthread_create");
        close(g_socket_fd);
        return EXIT_FAILURE;
    }

    snprintf(banner, sizeof(banner), "[CLIENT] Connected as %s. Type /quit to exit.", argv[1]);
    print_status_message(banner);

    run_input_loop();
    shutdown_client(receiver_thread);

    return EXIT_SUCCESS;
}
