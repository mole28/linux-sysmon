#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <fcntl.h>
#include <mqueue.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <sysmon_ipc.h>

extern char **environ;

static volatile sig_atomic_t running = 1;

static void handle_shutdown_signal(int sig)
{
    (void)sig;
    running = 0;
}

static void setup_signals(void)
{
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handle_shutdown_signal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
}

static mqd_t create_queue(const char *name, long msgsize)
{
    struct mq_attr attr;
    memset(&attr, 0, sizeof(attr));
    attr.mq_flags = 0;
    attr.mq_maxmsg = MAX_MESSAGES;
    attr.mq_msgsize = msgsize;
    attr.mq_curmsgs = 0;

    if (mq_unlink(name) == -1 && errno != ENOENT)
    {
        perror("sysmond: mq_unlink (stale cleanup)");
    }

    mqd_t mq = mq_open(name, O_CREAT | O_RDONLY, 0666, &attr);
    if (mq == (mqd_t)-1)
    {
        perror("sysmond: mq_open");
    }
    return mq;
}

static int init_queues(mqd_t *mem_mq, mqd_t *cpu_mq, mqd_t *proc_mq)
{
    *mem_mq = create_queue(MEM_QUEUE_NAME, sizeof(MemData));
    *cpu_mq = create_queue(CPU_QUEUE_NAME, sizeof(CpuData));
    *proc_mq = create_queue(PROC_QUEUE_NAME, sizeof(ProcData));

    if (*mem_mq == (mqd_t)-1 || *cpu_mq == (mqd_t)-1 || *proc_mq == (mqd_t)-1)
    {
        return -1;
    }
    return 0;
}

static void close_inherited_queues(mqd_t mem_mq, mqd_t cpu_mq, mqd_t proc_mq)
{
    if (mem_mq != (mqd_t)-1)
    {
        mq_close(mem_mq);
    }
    if (cpu_mq != (mqd_t)-1)
    {
        mq_close(cpu_mq);
    }
    if (proc_mq != (mqd_t)-1)
    {
        mq_close(proc_mq);
    }
}

static pid_t spawn_sensor(const char *path,
                          mqd_t mem_mq, mqd_t cpu_mq, mqd_t proc_mq)
{
    pid_t pid = fork();
    if (pid < 0)
    {
        perror("sysmond: fork");
        return -1;
    }

    if (pid == 0)
    {
        close_inherited_queues(mem_mq, cpu_mq, proc_mq);
        char *argv[] = { (char *)path, NULL };
        execve(path, argv, environ);
        perror("sysmond: execve");
        _exit(EXIT_FAILURE);
    }

    return pid;
}

static int spawn_all_sensors(pid_t *mem_pid, pid_t *cpu_pid, pid_t *proc_pid,
                             mqd_t mem_mq, mqd_t cpu_mq, mqd_t proc_mq)
{
    *mem_pid = spawn_sensor("./bin/mem_sensor", mem_mq, cpu_mq, proc_mq);
    *cpu_pid = spawn_sensor("./bin/cpu_sensor", mem_mq, cpu_mq, proc_mq);
    *proc_pid = spawn_sensor("./bin/proc_sensor", mem_mq, cpu_mq, proc_mq);

    if (*mem_pid < 0 || *cpu_pid < 0 || *proc_pid < 0)
    {
        return -1;
    }
    return 0;
}

static void print_memory_section(const MemData *mem, unsigned int mem_prio)
{
    printf("------------------------------------------------------------\n");
    printf("[MEMORY]    (priority = %u)\n", mem_prio);
    printf("  Total: %ld kB | Free: %ld kB | Available: %ld kB\n",
           mem->mem_total, mem->mem_free, mem->mem_avail);
    printf("  Swap Total: %ld kB | Swap Free: %ld kB\n",
           mem->swap_total, mem->swap_free);
}

static void print_cpu_section(const CpuData *cpu, unsigned int cpu_prio)
{
    printf("------------------------------------------------------------\n");
    printf("[CPU LOAD]  (priority = %u)%s\n",
           cpu_prio, (cpu_prio >= 10) ? "  [HIGH LOAD]" : "");
    printf("  1m: %.2f | 5m: %.2f | 15m: %.2f\n",
           cpu->load1, cpu->load5, cpu->load15);
}

static void print_proc_section(const ProcData *proc, unsigned int proc_prio)
{
    printf("------------------------------------------------------------\n");
    printf("[PROCESSES] (priority = %u)\n", proc_prio);
    printf("  Active processes: %d\n", proc->total_procs);
}

static void display_dashboard(pid_t mem_pid, pid_t cpu_pid, pid_t proc_pid,
                              const MemData *mem, unsigned int mem_prio,
                              const CpuData *cpu, unsigned int cpu_prio,
                              const ProcData *proc, unsigned int proc_prio)
{
    printf("\033[H\033[J");
    printf("============================================================\n");
    printf("   SYSMOND - Phase 4 (POSIX Message Queues Supervisor)      \n");
    printf("============================================================\n");
    printf("Supervisor PID: %d\n", getpid());
    printf("Child PIDs    : mem=%d | cpu=%d | proc=%d\n",
           mem_pid, cpu_pid, proc_pid);
    print_memory_section(mem, mem_prio);
    print_cpu_section(cpu, cpu_prio);
    print_proc_section(proc, proc_prio);
    printf("============================================================\n");
    printf("Press Ctrl+C to terminate cleanly...\n");
    fflush(stdout);
}

static int receive_one(mqd_t mq, void *buf, size_t size,
                       unsigned int *prio, const char *label)
{
    if (mq_receive(mq, (char *)buf, size, prio) == -1)
    {
        if (errno == EINTR)
        {
            return 0;
        }
        perror(label);
        return -1;
    }
    return 1;
}

static void run_supervisor_loop(mqd_t mem_mq, mqd_t cpu_mq, mqd_t proc_mq,
                                pid_t mem_pid, pid_t cpu_pid, pid_t proc_pid)
{
    MemData mem_data;
    CpuData cpu_data;
    ProcData proc_data;
    unsigned int mem_prio = 0;
    unsigned int cpu_prio = 0;
    unsigned int proc_prio = 0;

    while (running)
    {
        if (receive_one(mem_mq, &mem_data, sizeof(mem_data),
                        &mem_prio, "sysmond: mq_receive(mem)") <= 0)
        {
            break;
        }
        if (receive_one(cpu_mq, &cpu_data, sizeof(cpu_data),
                        &cpu_prio, "sysmond: mq_receive(cpu)") <= 0)
        {
            break;
        }
        if (receive_one(proc_mq, &proc_data, sizeof(proc_data),
                        &proc_prio, "sysmond: mq_receive(proc)") <= 0)
        {
            break;
        }

        display_dashboard(mem_pid, cpu_pid, proc_pid,
                          &mem_data, mem_prio,
                          &cpu_data, cpu_prio,
                          &proc_data, proc_prio);
    }
}

static void stop_and_reap_sensors(pid_t mem_pid, pid_t cpu_pid, pid_t proc_pid)
{
    pid_t pids[3] = { mem_pid, cpu_pid, proc_pid };
    for (int i = 0; i < 3; i++)
    {
        if (pids[i] > 0)
        {
            kill(pids[i], SIGTERM);
        }
    }
    for (int i = 0; i < 3; i++)
    {
        if (pids[i] > 0)
        {
            while (waitpid(pids[i], NULL, 0) == -1 && errno == EINTR)
            {
            }
        }
    }
}

static void cleanup_all(mqd_t mem_mq, mqd_t cpu_mq, mqd_t proc_mq,
                        pid_t mem_pid, pid_t cpu_pid, pid_t proc_pid)
{
    printf("\nShutting down sysmond cleanly...\n");
    stop_and_reap_sensors(mem_pid, cpu_pid, proc_pid);
    close_inherited_queues(mem_mq, cpu_mq, proc_mq);
    mq_unlink(MEM_QUEUE_NAME);
    mq_unlink(CPU_QUEUE_NAME);
    mq_unlink(PROC_QUEUE_NAME);
    printf("Shutdown complete: all sensors reaped and queues unlinked.\n");
}

int main(void)
{
    setup_signals();

    mqd_t mem_mq = (mqd_t)-1;
    mqd_t cpu_mq = (mqd_t)-1;
    mqd_t proc_mq = (mqd_t)-1;
    pid_t mem_pid = -1;
    pid_t cpu_pid = -1;
    pid_t proc_pid = -1;

    if (init_queues(&mem_mq, &cpu_mq, &proc_mq) == 0 &&
        spawn_all_sensors(&mem_pid, &cpu_pid, &proc_pid,
                          mem_mq, cpu_mq, proc_mq) == 0)
    {
        run_supervisor_loop(mem_mq, cpu_mq, proc_mq,
                            mem_pid, cpu_pid, proc_pid);
    }

    cleanup_all(mem_mq, cpu_mq, proc_mq, mem_pid, cpu_pid, proc_pid);
    return EXIT_SUCCESS;
}
