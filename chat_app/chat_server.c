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

struct ClientSlot
{
    int fd;
    int is_active;
    int is_registered;
    char username[MAX_USERNAME_LEN];
};

static struct ClientSlot g_clients[MAX_CLIENTS];
static int g_active_threads = 0;
static pthread_mutex_t g_clients_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_no_threads_cond = PTHREAD_COND_INITIALIZER;
static volatile sig_atomic_t g_server_running = 1;

static void handle_shutdown_signal(int signum)
{
    (void)signum;
    g_server_running = 0;
}

static int install_server_signal_handlers(void)
{
    struct sigaction action;

    if (ignore_sigpipe_signal() == -1)
    {
        return -1;
    }

    memset(&action, 0, sizeof(action));
    action.sa_handler = handle_shutdown_signal;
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

    return 0;
}

static void initialize_client_table(void)
{
    int i = 0;

    for (i = 0; i < MAX_CLIENTS; i++)
    {
        g_clients[i].fd = -1;
        g_clients[i].is_active = 0;
        g_clients[i].is_registered = 0;
        g_clients[i].username[0] = '\0';
    }
}

static int remove_stale_socket_file(const char *path)
{
    if (unlink(path) == -1 && errno != ENOENT)
    {
        perror("unlink");
        return -1;
    }
    return 0;
}

static int create_listening_socket(const char *path)
{
    struct sockaddr_un address;
    int listen_fd = -1;

    if (remove_stale_socket_file(path) == -1)
    {
        return -1;
    }

    listen_fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (listen_fd == -1)
    {
        perror("socket");
        return -1;
    }

    if (build_unix_socket_address(&address, path) == -1)
    {
        close(listen_fd);
        return -1;
    }

    if (bind(listen_fd, (struct sockaddr *)&address, sizeof(address)) == -1)
    {
        perror("bind");
        close(listen_fd);
        return -1;
    }

    if (listen(listen_fd, SERVER_BACKLOG) == -1)
    {
        perror("listen");
        close(listen_fd);
        unlink(path);
        return -1;
    }

    return listen_fd;
}

static int reserve_client_slot(int client_fd)
{
    int i = 0;
    int slot_index = -1;

    pthread_mutex_lock(&g_clients_mutex);
    for (i = 0; i < MAX_CLIENTS; i++)
    {
        if (!g_clients[i].is_active)
        {
            g_clients[i].fd = client_fd;
            g_clients[i].is_active = 1;
            g_clients[i].is_registered = 0;
            g_clients[i].username[0] = '\0';
            g_active_threads++;
            slot_index = i;
            break;
        }
    }
    pthread_mutex_unlock(&g_clients_mutex);

    return slot_index;
}

static void release_client_slot(int slot_index, char *saved_name, size_t name_size, int *was_registered)
{
    int client_fd = -1;

    pthread_mutex_lock(&g_clients_mutex);
    client_fd = g_clients[slot_index].fd;
    *was_registered = g_clients[slot_index].is_registered;
    if (*was_registered && saved_name != NULL && name_size > 0)
    {
        snprintf(saved_name, name_size, "%s", g_clients[slot_index].username);
    }

    g_clients[slot_index].fd = -1;
    g_clients[slot_index].is_active = 0;
    g_clients[slot_index].is_registered = 0;
    g_clients[slot_index].username[0] = '\0';
    g_active_threads--;
    if (g_active_threads == 0)
    {
        pthread_cond_signal(&g_no_threads_cond);
    }
    pthread_mutex_unlock(&g_clients_mutex);

    if (client_fd >= 0)
    {
        close(client_fd);
    }
}

static void register_client_username(int slot_index, const char *username)
{
    pthread_mutex_lock(&g_clients_mutex);
    snprintf(g_clients[slot_index].username, sizeof(g_clients[slot_index].username), "%s", username);
    g_clients[slot_index].is_registered = 1;
    pthread_mutex_unlock(&g_clients_mutex);
}

static int get_client_fd(int slot_index)
{
    int fd = -1;

    pthread_mutex_lock(&g_clients_mutex);
    fd = g_clients[slot_index].fd;
    pthread_mutex_unlock(&g_clients_mutex);

    return fd;
}

static void broadcast_message_to_others(int sender_slot, const char *message)
{
    int i = 0;

    pthread_mutex_lock(&g_clients_mutex);
    for (i = 0; i < MAX_CLIENTS; i++)
    {
        if (i == sender_slot)
        {
            continue;
        }
        if (g_clients[i].is_active && g_clients[i].is_registered && g_clients[i].fd >= 0)
        {
            send_line_to_socket(g_clients[i].fd, message);
        }
    }
    pthread_mutex_unlock(&g_clients_mutex);
}

static void announce_client_event(int sender_slot, const char *username, const char *event_text)
{
    char announcement[MAX_LINE_LEN];

    snprintf(announcement, sizeof(announcement), "[SERVER] %s %s", username, event_text);
    printf("%s\n", announcement);
    fflush(stdout);
    broadcast_message_to_others(sender_slot, announcement);
}

static void forward_chat_message(int sender_slot, const char *username, const char *message)
{
    char formatted[MAX_LINE_LEN];

    snprintf(formatted, sizeof(formatted), "[%s] %s", username, message);
    printf("%s\n", formatted);
    fflush(stdout);
    broadcast_message_to_others(sender_slot, formatted);
}

static int perform_client_registration(int slot_index, int client_fd, char *username, size_t size)
{
    int status = read_line_from_socket(client_fd, username, size);

    if (status <= 0 || username[0] == '\0')
    {
        return -1;
    }

    register_client_username(slot_index, username);
    announce_client_event(slot_index, username, "joined the chat.");
    return 0;
}

static void run_client_message_loop(int slot_index, int client_fd, const char *username)
{
    char message[MAX_MESSAGE_LEN];
    int status = 0;

    while (g_server_running)
    {
        status = read_line_from_socket(client_fd, message, sizeof(message));
        if (status <= 0)
        {
            break;
        }
        if (message[0] == '\0')
        {
            continue;
        }
        if (strcmp(message, "/quit") == 0)
        {
            break;
        }
        forward_chat_message(slot_index, username, message);
    }
}

static void *client_thread_entry(void *arg)
{
    int slot_index = *(int *)arg;
    int client_fd = -1;
    int was_registered = 0;
    char username[MAX_USERNAME_LEN];
    char saved_name[MAX_USERNAME_LEN];

    free(arg);
    username[0] = '\0';
    saved_name[0] = '\0';
    client_fd = get_client_fd(slot_index);

    if (perform_client_registration(slot_index, client_fd, username, sizeof(username)) == 0)
    {
        run_client_message_loop(slot_index, client_fd, username);
    }

    release_client_slot(slot_index, saved_name, sizeof(saved_name), &was_registered);
    if (was_registered && g_server_running)
    {
        announce_client_event(-1, saved_name, "left the chat.");
    }

    return NULL;
}

static int spawn_client_thread(int slot_index)
{
    pthread_t thread_id;
    pthread_attr_t attr;
    int *slot_arg = NULL;
    int create_status = 0;

    slot_arg = malloc(sizeof(*slot_arg));
    if (slot_arg == NULL)
    {
        return -1;
    }
    *slot_arg = slot_index;

    if (pthread_attr_init(&attr) != 0)
    {
        free(slot_arg);
        return -1;
    }

    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    create_status = pthread_create(&thread_id, &attr, client_thread_entry, slot_arg);
    pthread_attr_destroy(&attr);

    if (create_status != 0)
    {
        free(slot_arg);
        return -1;
    }

    return 0;
}

static void reject_excess_client(int client_fd)
{
    send_line_to_socket(client_fd, "[SERVER] Server is full. Try again later.");
    close(client_fd);
}

static void handle_incoming_connection(int client_fd)
{
    int slot_index = reserve_client_slot(client_fd);
    int dummy_registered = 0;

    if (slot_index == -1)
    {
        reject_excess_client(client_fd);
        return;
    }

    if (spawn_client_thread(slot_index) == -1)
    {
        release_client_slot(slot_index, NULL, 0, &dummy_registered);
    }
}

static void run_accept_loop(int listen_fd)
{
    int client_fd = -1;

    while (g_server_running)
    {
        client_fd = accept(listen_fd, NULL, NULL);
        if (client_fd == -1)
        {
            if (errno == EINTR)
            {
                continue;
            }
            perror("accept");
            break;
        }
        handle_incoming_connection(client_fd);
    }
}

static void shutdown_all_clients_and_wait(void)
{
    int i = 0;

    pthread_mutex_lock(&g_clients_mutex);
    for (i = 0; i < MAX_CLIENTS; i++)
    {
        if (g_clients[i].is_active && g_clients[i].fd >= 0)
        {
            shutdown(g_clients[i].fd, SHUT_RDWR);
        }
    }
    while (g_active_threads > 0)
    {
        pthread_cond_wait(&g_no_threads_cond, &g_clients_mutex);
    }
    pthread_mutex_unlock(&g_clients_mutex);
}

static void cleanup_server_resources(int listen_fd, const char *socket_path)
{
    if (listen_fd >= 0)
    {
        close(listen_fd);
    }
    shutdown_all_clients_and_wait();
    unlink(socket_path);
    pthread_cond_destroy(&g_no_threads_cond);
    pthread_mutex_destroy(&g_clients_mutex);
}

int main(void)
{
    int listen_fd = -1;

    if (install_server_signal_handlers() == -1)
    {
        perror("sigaction");
        return EXIT_FAILURE;
    }

    initialize_client_table();
    listen_fd = create_listening_socket(CHAT_SOCKET_PATH);
    if (listen_fd == -1)
    {
        return EXIT_FAILURE;
    }

    printf("[SERVER] Listening on %s\n", CHAT_SOCKET_PATH);
    fflush(stdout);

    run_accept_loop(listen_fd);

    printf("\n[SERVER] Shutting down cleanly...\n");
    cleanup_server_resources(listen_fd, CHAT_SOCKET_PATH);
    return EXIT_SUCCESS;
}
