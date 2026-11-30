#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <fcntl.h>
#include <mqueue.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sysmon_ipc.h>

#define MEM_SAMPLE_PRIORITY 1u
#define POLL_INTERVAL_SEC   1u
#define PROC_MEMINFO_PATH   "/proc/meminfo"
#define MEMINFO_LINE_MAX    256

static volatile sig_atomic_t keep_running = 1;

static void on_shutdown_signal_received(int signum)
{
    (void)signum;
    keep_running = 0;
}

static int setup_shutdown_signal_handlers(void)
{
    struct sigaction action;

    memset(&action, 0, sizeof(action));
    action.sa_handler = on_shutdown_signal_received;
    sigemptyset(&action.sa_mask);
    action.sa_flags = 0;

    if (sigaction(SIGTERM, &action, NULL) == -1)
    {
        perror("mem_sensor: sigaction(SIGTERM)");
        return -1;
    }
    if (sigaction(SIGINT, &action, NULL) == -1)
    {
        perror("mem_sensor: sigaction(SIGINT)");
        return -1;
    }
    return 0;
}

static void parse_meminfo_line(const char *line, MemData *metrics)
{
    long value_kb = 0;

    if (sscanf(line, "MemTotal: %ld", &value_kb) == 1)
    {
        metrics->mem_total = value_kb;
    }
    else if (sscanf(line, "MemFree: %ld", &value_kb) == 1)
    {
        metrics->mem_free = value_kb;
    }
    else if (sscanf(line, "MemAvailable: %ld", &value_kb) == 1)
    {
        metrics->mem_avail = value_kb;
    }
    else if (sscanf(line, "SwapTotal: %ld", &value_kb) == 1)
    {
        metrics->swap_total = value_kb;
    }
    else if (sscanf(line, "SwapFree: %ld", &value_kb) == 1)
    {
        metrics->swap_free = value_kb;
    }
}

static int collect_memory_metrics(MemData *metrics)
{
    FILE *fp = fopen(PROC_MEMINFO_PATH, "r");
    if (!fp)
    {
        perror("mem_sensor: fopen /proc/meminfo");
        return -1;
    }

    memset(metrics, 0, sizeof(*metrics));

    char line[MEMINFO_LINE_MAX];
    while (fgets(line, sizeof(line), fp) != NULL)
    {
        parse_meminfo_line(line, metrics);
    }

    if (fclose(fp) != 0)
    {
        perror("mem_sensor: fclose /proc/meminfo");
        return -1;
    }
    return 0;
}

static int send_memory_sample(mqd_t queue_fd, const MemData *metrics)
{
    if (mq_send(queue_fd, (const char *)metrics, sizeof(*metrics),
                MEM_SAMPLE_PRIORITY) == -1)
    {
        if (errno == EINTR)
        {
            return 1;
        }
        perror("mem_sensor: mq_send");
        return -1;
    }
    return 0;
}

static int run_memory_sensor_loop(mqd_t queue_fd)
{
    while (keep_running)
    {
        MemData metrics;
        if (collect_memory_metrics(&metrics) == 0)
        {
            int send_status = send_memory_sample(queue_fd, &metrics);
            if (send_status != 0)
            {
                return (send_status > 0) ? 0 : -1;
            }
        }
        if (!keep_running)
        {
            break;
        }
        sleep(POLL_INTERVAL_SEC);
    }
    return 0;
}

int main(void)
{
    if (setup_shutdown_signal_handlers() != 0)
    {
        return EXIT_FAILURE;
    }

    mqd_t queue_fd = mq_open(MEM_QUEUE_NAME, O_WRONLY);
    if (queue_fd == (mqd_t)-1)
    {
        perror("mem_sensor: mq_open");
        return EXIT_FAILURE;
    }

    int loop_status = run_memory_sensor_loop(queue_fd);

    if (mq_close(queue_fd) == -1)
    {
        perror("mem_sensor: mq_close");
        return EXIT_FAILURE;
    }

    return (loop_status == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}

