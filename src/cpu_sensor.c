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

static int read_loadavg(CpuData *data)
{
    FILE *fp = fopen("/proc/loadavg", "r");
    if (!fp)
    {
        perror("cpu_sensor: fopen /proc/loadavg");
        return -1;
    }

    int parsed = fscanf(fp, "%lf %lf %lf",
                        &data->load1, &data->load5, &data->load15);
    fclose(fp);
    return (parsed == 3) ? 0 : -1;
}

static unsigned int calc_priority(const CpuData *data)
{
    if (data->load1 > 1.50)
    {
        return 10;
    }
    return 1;
}

static int send_cpu_data(mqd_t mq, const CpuData *data)
{
    unsigned int prio = calc_priority(data);
    if (mq_send(mq, (const char *)data, sizeof(*data), prio) == -1)
    {
        if (errno == EINTR)
        {
            return 0;
        }
        perror("cpu_sensor: mq_send");
        return -1;
    }
    return 0;
}

static void run_sensor_loop(mqd_t mq)
{
    while (running)
    {
        CpuData data;
        if (read_loadavg(&data) == 0)
        {
            if (send_cpu_data(mq, &data) != 0)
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

    mqd_t mq = mq_open(CPU_QUEUE_NAME, O_WRONLY);
    if (mq == (mqd_t)-1)
    {
        perror("cpu_sensor: mq_open");
        return EXIT_FAILURE;
    }

    run_sensor_loop(mq);

    mq_close(mq);
    return EXIT_SUCCESS;
}
