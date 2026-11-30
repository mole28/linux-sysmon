#define _POSIX_C_SOURCE 200809L

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <mqueue.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sysmon_ipc.h>

static volatile sig_atomic_t running = 1;

static void handle_sigterm(int sig)
{
    (void)sig;
    running = 0;
}

static void setup_signals(void)
{
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handle_sigterm;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
}

static int is_numeric_name(const char *name)
{
    if (!name || *name == '\0')
    {
        return 0;
    }
    for (size_t i = 0; name[i] != '\0'; i++)
    {
        if (!isdigit((unsigned char)name[i]))
        {
            return 0;
        }
    }
    return 1;
}

static int count_processes(ProcData *data)
{
    DIR *dir = opendir("/proc");
    if (!dir)
    {
        perror("proc_sensor: opendir /proc");
        return -1;
    }

    int count = 0;
    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL)
    {
        if (is_numeric_name(entry->d_name))
        {
            count++;
        }
    }

    closedir(dir);
    data->total_procs = count;
    return 0;
}

static int send_proc_data(mqd_t mq, const ProcData *data)
{
    if (mq_send(mq, (const char *)data, sizeof(*data), 1) == -1)
    {
        if (errno == EINTR)
        {
            return 0;
        }
        perror("proc_sensor: mq_send");
        return -1;
    }
    return 0;
}

static void run_sensor_loop(mqd_t mq)
{
    while (running)
    {
        ProcData data;
        if (count_processes(&data) == 0)
        {
            if (send_proc_data(mq, &data) != 0)
            {
                break;
            }
        }
        sleep(1);
    }
}

int main(void)
{
    setup_signals();

    mqd_t mq = mq_open(PROC_QUEUE_NAME, O_WRONLY);
    if (mq == (mqd_t)-1)
    {
        perror("proc_sensor: mq_open");
        return EXIT_FAILURE;
    }

    run_sensor_loop(mq);

    mq_close(mq);
    return EXIT_SUCCESS;
}
