#ifndef COMMON_H
#define COMMON_H

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <semaphore.h>
#include <sys/types.h>
#include <sys/wait.h>

const int MAX_JOBS = 100;
const int MAX_ID_LENGTH = 31;
const int TIME_UNIT_MS = 50;

struct JobMetrics
{
    char id[MAX_ID_LENGTH + 1];
    int arrival;
    int burst;
    int completion;
    int turnaround;
    int waiting;
    int response;
};

struct ReportSummary
{
    char algorithm[32];
    int job_count;
    int context_switches;
    JobMetrics jobs[MAX_JOBS];
    double average_turnaround;
    double average_waiting;
    double average_response;
};

struct SharedReport
{
    sem_t ready;
    ReportSummary summary;
};

inline void waitSemaphore(sem_t *semaphore)
{
    int result;

    do
    {
        result = sem_wait(semaphore);
    }
    while (result == -1 && errno == EINTR);

    if (result == -1)
    {
        perror("sem_wait");
        std::abort();
    }
}

inline void postSemaphore(sem_t *semaphore)
{
    if (sem_post(semaphore) == -1)
    {
        perror("sem_post");
        std::abort();
    }
}

inline bool waitForChild(pid_t child)
{
    int status;
    pid_t result;

    do
    {
        result = waitpid(child, &status, 0);
    }
    while (result == -1 && errno == EINTR);

    if (result == -1)
    {
        perror("waitpid");
        return false;
    }

    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

#endif
