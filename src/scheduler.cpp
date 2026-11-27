#include "common.h"
#include "logger.h"

#include <algorithm>
#include <climits>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <pthread.h>
#include <sstream>
#include <string>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <vector>

struct Job
{
    std::string id;
    int arrival;
    int burst;
    int remaining;
    int first_start;
    int completion;
};

struct GanttEntry
{
    int job_index;
    int start;
    int end;
};

struct ScheduleState
{
    std::vector<Job> jobs;
    std::vector<int> ready_queue;
    std::vector<GanttEntry> gantt;
    int current_time;
    int next_arrival;
    int completed_jobs;
    int context_switches;
    bool stop;
    Logger *logger;

    pthread_mutex_t mutex;
    sem_t run[MAX_JOBS];
    sem_t done;
    sem_t arrival_request;
    sem_t arrival_done;
};

struct JobThreadArgument
{
    ScheduleState *state;
    int job_index;
};

bool earlierJob(const Job &first, const Job &second)
{
    if (first.arrival != second.arrival)
    {
        return first.arrival < second.arrival;
    }

    return first.id < second.id;
}

bool parseInteger(const std::string &token, long long &value)
{
    std::istringstream input(token);
    char extra;

    if (!(input >> value) || (input >> extra))
    {
        return false;
    }

    return true;
}

bool readJobs(const std::string &filename, std::vector<Job> &jobs)
{
    std::ifstream input(filename);

    if (!input.is_open())
    {
        std::cerr << "Cannot open input file: " << filename << "\n";
        return false;
    }

    std::string line;
    int line_number = 0;
    long long total_burst = 0;
    long long latest_arrival = 0;

    while (std::getline(input, line))
    {
        line_number = line_number + 1;
        std::size_t first = line.find_first_not_of(" \t\r");

        if (first == std::string::npos || line[first] == '#')
        {
            continue;
        }

        std::istringstream row(line);
        Job job;
        long long arrival;
        long long burst;
        std::string arrival_token;
        std::string burst_token;
        std::string extra;

        if (!(row >> job.id >> arrival_token >> burst_token) || (row >> extra) ||
            !parseInteger(arrival_token, arrival) || !parseInteger(burst_token, burst))
        {
            std::cerr << "Invalid input on line " << line_number
                      << ": expected job_id arrival_time burst_time.\n";
            return false;
        }

        if (job.id.size() > MAX_ID_LENGTH || job.id == "IDLE")
        {
            std::cerr << "Invalid job ID on line " << line_number << ".\n";
            return false;
        }

        for (std::size_t i = 0; i < job.id.size(); i = i + 1)
        {
            if (job.id[i] < 33 || job.id[i] > 126)
            {
                std::cerr << "Invalid job ID on line " << line_number << ".\n";
                return false;
            }
        }

        if (arrival < 0 || arrival > INT_MAX || burst <= 0 || burst > INT_MAX)
        {
            std::cerr << "Invalid times on line " << line_number
                      << ": arrival must be nonnegative and burst positive.\n";
            return false;
        }

        for (std::size_t i = 0; i < jobs.size(); i = i + 1)
        {
            if (jobs[i].id == job.id)
            {
                std::cerr << "Duplicate job ID: " << job.id << "\n";
                return false;
            }
        }

        if (jobs.size() >= MAX_JOBS)
        {
            std::cerr << "Too many jobs. Maximum: " << MAX_JOBS << "\n";
            return false;
        }

        total_burst = total_burst + burst;
        if (arrival > latest_arrival)
        {
            latest_arrival = arrival;
        }

        if (latest_arrival + total_burst > INT_MAX)
        {
            std::cerr << "Total scheduling time is too large.\n";
            return false;
        }

        job.arrival = static_cast<int>(arrival);
        job.burst = static_cast<int>(burst);
        job.remaining = job.burst;
        job.first_start = -1;
        job.completion = -1;
        jobs.push_back(job);
    }

    if (input.bad())
    {
        std::cerr << "Error while reading the input file.\n";
        return false;
    }

    if (jobs.empty())
    {
        std::cerr << "Input file contains no jobs.\n";
        return false;
    }

    // Equal arrival times are ordered by job ID.
    std::sort(jobs.begin(), jobs.end(), earlierJob);
    return true;
}

bool readQuantum(const std::string &argument, int &quantum)
{
    long long value;

    if (!parseInteger(argument, value) || value <= 0 || value > INT_MAX)
    {
        return false;
    }

    quantum = static_cast<int>(value);
    return true;
}

std::string algorithmName(const std::string &algorithm, int quantum)
{
    if (algorithm == "fcfs")
    {
        return "FCFS";
    }

    if (algorithm == "sjf")
    {
        return "SJF";
    }

    if (algorithm == "srtf")
    {
        return "SRTF";
    }

    return "RR (q = " + std::to_string(quantum) + ")";
}

void sleepTimeUnit()
{
    struct timespec duration;
    duration.tv_sec = TIME_UNIT_MS / 1000;
    duration.tv_nsec = (TIME_UNIT_MS % 1000) * 1000000L;

    while (nanosleep(&duration, &duration) == -1 && errno == EINTR)
    {
        // Resume an interrupted simulated CPU interval.
    }
}

// The mutex must be held by the caller.
void logJobEvent(ScheduleState &state, int job_index, const std::string &event)
{
    std::string message = "[t=" + std::to_string(state.current_time) + "] "
                          + state.jobs[job_index].id + " " + event;
    logEvent(*state.logger, message);
}

void *arrivalThread(void *argument)
{
    ScheduleState *state = static_cast<ScheduleState *>(argument);

    while (true)
    {
        // The dispatcher announces every simulated time boundary.
        waitSemaphore(&state->arrival_request);
        pthread_mutex_lock(&state->mutex);

        if (state->stop)
        {
            pthread_mutex_unlock(&state->mutex);
            break;
        }

        int job_count = static_cast<int>(state->jobs.size());

        while (state->next_arrival < job_count)
        {
            int index = state->next_arrival;

            if (state->jobs[index].arrival > state->current_time)
            {
                break;
            }

            state->ready_queue.push_back(index);
            logJobEvent(*state, index, "arrived");
            state->next_arrival = state->next_arrival + 1;
        }

        pthread_mutex_unlock(&state->mutex);
        postSemaphore(&state->arrival_done);
    }

    return nullptr;
}

void *jobThread(void *argument)
{
    JobThreadArgument *job_argument = static_cast<JobThreadArgument *>(argument);
    ScheduleState *state = job_argument->state;
    int index = job_argument->job_index;

    while (true)
    {
        waitSemaphore(&state->run[index]);
        pthread_mutex_lock(&state->mutex);

        if (state->stop)
        {
            pthread_mutex_unlock(&state->mutex);
            break;
        }

        const Job &job = state->jobs[index];
        std::cout << "[t=" << state->current_time << "] " << job.id
                  << " running (remaining " << job.remaining << ")" << std::endl;
        pthread_mutex_unlock(&state->mutex);

        // Only this job thread simulates useful CPU work.
        sleepTimeUnit();

        // The dispatcher owns the clock and updates remaining time.
        postSemaphore(&state->done);
    }

    return nullptr;
}

void releaseArrivals(ScheduleState &state)
{
    postSemaphore(&state.arrival_request);
    waitSemaphore(&state.arrival_done);
}

// Return the position of the selected job in the ready queue.
// Caller holds the mutex. FCFS and RR use the front of the queue.
int bestReadyPosition(const ScheduleState &state, const std::string &algorithm)
{
    int best = 0;

    if (algorithm == "fcfs" || algorithm == "rr")
    {
        return best;
    }

    int size = static_cast<int>(state.ready_queue.size());

    for (int i = 1; i < size; i = i + 1)
    {
        const Job &candidate = state.jobs[state.ready_queue[i]];
        const Job &current_best = state.jobs[state.ready_queue[best]];
        int candidate_time;
        int best_time;

        if (algorithm == "sjf")
        {
            candidate_time = candidate.burst;
            best_time = current_best.burst;
        }
        else
        {
            candidate_time = candidate.remaining;
            best_time = current_best.remaining;
        }

        if (candidate_time < best_time ||
            (candidate_time == best_time && earlierJob(candidate, current_best)))
        {
            best = i;
        }
    }

    return best;
}

// The caller holds the mutex. Consecutive identical intervals are merged.
void addGanttUnit(ScheduleState &state, int index)
{
    if (!state.gantt.empty() && state.gantt.back().job_index == index)
    {
        state.gantt.back().end = state.current_time + 1;
    }
    else
    {
        GanttEntry entry;
        entry.job_index = index;
        entry.start = state.current_time;
        entry.end = state.current_time + 1;
        state.gantt.push_back(entry);
    }
}

// Main thread: dispatcher. Exactly one worker receives a run permit at a time.
void dispatch(ScheduleState &state, const std::string &algorithm, int quantum)
{
    int running = -1;
    int previous = -1;
    int slice_used = 0;
    int job_count = static_cast<int>(state.jobs.size());

    releaseArrivals(state);

    while (true)
    {
        pthread_mutex_lock(&state.mutex);

        if (state.completed_jobs == job_count)
        {
            pthread_mutex_unlock(&state.mutex);
            break;
        }

        // Newly arrived jobs are already in the queue at this boundary.
        if (running != -1 && !state.ready_queue.empty())
        {
            bool preempt = false;

            if (algorithm == "rr" && slice_used == quantum)
            {
                preempt = true;
            }
            else if (algorithm == "srtf")
            {
                int best = bestReadyPosition(state, algorithm);
                int contender = state.ready_queue[best];

                // Equal remaining time does not preempt the running job.
                if (state.jobs[contender].remaining < state.jobs[running].remaining)
                {
                    preempt = true;
                }
            }

            if (preempt)
            {
                logJobEvent(state, running, "preempted");
                state.ready_queue.push_back(running);
                running = -1;
                slice_used = 0;
            }
        }

        if (algorithm == "rr" && slice_used == quantum && running != -1)
        {
            // No other job was ready: start a fresh quantum on the same job.
            slice_used = 0;
        }

        if (running == -1 && !state.ready_queue.empty())
        {
            int position = bestReadyPosition(state, algorithm);
            running = state.ready_queue[position];
            state.ready_queue.erase(state.ready_queue.begin() + position);
            slice_used = 0;

            Job &job = state.jobs[running];

            if (job.first_start == -1)
            {
                job.first_start = state.current_time;
                logJobEvent(state, running, "started");
            }
            else
            {
                logJobEvent(state, running, "resumed");
            }
        }

        if (running == -1)
        {
            std::cout << "[t=" << state.current_time << "] IDLE" << std::endl;
            addGanttUnit(state, -1);
            previous = -1;
            pthread_mutex_unlock(&state.mutex);

            // Simulate the passage of time when the CPU is idle.
            sleepTimeUnit();

            pthread_mutex_lock(&state.mutex);
            state.current_time = state.current_time + 1;
            pthread_mutex_unlock(&state.mutex);
            releaseArrivals(state);
            continue;
        }

        if (previous != -1 && previous != running)
        {
            state.context_switches = state.context_switches + 1;
            std::cout << "[t=" << state.current_time << "] ---- context switch: "
                      << state.jobs[previous].id << " -> " << state.jobs[running].id
                      << " ----" << std::endl;
        }

        pthread_mutex_unlock(&state.mutex);

        // Never hold the mutex while waiting for another thread.
        postSemaphore(&state.run[running]);
        waitSemaphore(&state.done);

        pthread_mutex_lock(&state.mutex);

        addGanttUnit(state, running);
        state.jobs[running].remaining = state.jobs[running].remaining - 1;
        state.current_time = state.current_time + 1;
        slice_used = slice_used + 1;
        previous = running;

        if (state.jobs[running].remaining == 0)
        {
            state.jobs[running].completion = state.current_time;
            state.completed_jobs = state.completed_jobs + 1;
            logJobEvent(state, running, "finished");
            running = -1;
            slice_used = 0;
        }

        pthread_mutex_unlock(&state.mutex);

        // For RR, arrivals are released BEFORE a quantum-expired job is requeued.
        releaseArrivals(state);
    }
}

void printGantt(const ScheduleState &state)
{
    std::cout << "\nGantt chart:\n";

    for (std::size_t i = 0; i < state.gantt.size(); i = i + 1)
    {
        const GanttEntry &entry = state.gantt[i];
        std::string id = "IDLE";

        if (entry.job_index != -1)
        {
            id = state.jobs[entry.job_index].id;
        }

        std::cout << "[" << entry.start << "-" << entry.end << "] "
                  << id << "\n";
    }
}

void calculateMetrics(const ScheduleState &state, const std::string &name,
                      ReportSummary &summary)
{
    std::memset(&summary, 0, sizeof(summary));
    std::strcpy(summary.algorithm, name.c_str());
    summary.job_count = static_cast<int>(state.jobs.size());
    summary.context_switches = state.context_switches;

    long long total_turnaround = 0;
    long long total_waiting = 0;
    long long total_response = 0;

    for (int i = 0; i < summary.job_count; i = i + 1)
    {
        const Job &job = state.jobs[i];
        JobMetrics &metric = summary.jobs[i];
        std::strcpy(metric.id, job.id.c_str());
        metric.arrival = job.arrival;
        metric.burst = job.burst;
        metric.completion = job.completion;
        metric.turnaround = metric.completion - metric.arrival;
        metric.waiting = metric.turnaround - metric.burst;
        metric.response = job.first_start - metric.arrival;

        total_turnaround = total_turnaround + metric.turnaround;
        total_waiting = total_waiting + metric.waiting;
        total_response = total_response + metric.response;
    }

    summary.average_turnaround = static_cast<double>(total_turnaround) / summary.job_count;
    summary.average_waiting = static_cast<double>(total_waiting) / summary.job_count;
    summary.average_response = static_cast<double>(total_response) / summary.job_count;
}

bool startReport(const ReportSummary &summary, int logger_write_end)
{
    std::string name = "/mini_cpu_scheduler_" + std::to_string(getpid());
    int fd = shm_open(name.c_str(), O_CREAT | O_EXCL | O_RDWR, 0600);

    if (fd == -1)
    {
        perror("scheduler shm_open");
        return false;
    }

    if (ftruncate(fd, sizeof(SharedReport)) == -1)
    {
        perror("ftruncate");
        close(fd);
        shm_unlink(name.c_str());
        return false;
    }

    void *address = mmap(nullptr, sizeof(SharedReport), PROT_READ | PROT_WRITE,
                         MAP_SHARED, fd, 0);
    close(fd);

    if (address == MAP_FAILED)
    {
        perror("scheduler mmap");
        shm_unlink(name.c_str());
        return false;
    }

    SharedReport *shared = static_cast<SharedReport *>(address);

    // pshared = 1: this semaphore is shared between two processes.
    if (sem_init(&shared->ready, 1, 0) == -1)
    {
        perror("report sem_init");
        munmap(address, sizeof(SharedReport));
        shm_unlink(name.c_str());
        return false;
    }

    std::cout.flush();

    // All job and arrival threads have been joined before calling fork.
    pid_t child = fork();
    bool success = true;

    if (child == -1)
    {
        perror("report fork");
        success = false;
    }
    else if (child == 0)
    {
        close(logger_write_end);
        execl("./report", "report", name.c_str(), static_cast<char *>(nullptr));
        perror("report exec");
        _exit(1);
    }
    else
    {
        shared->summary = summary;
        postSemaphore(&shared->ready);
        success = waitForChild(child);

        if (!success)
        {
            std::cerr << "Report process did not finish successfully.\n";
        }
    }

    // The report child has exited; the shared semaphore can now be destroyed.
    if (sem_destroy(&shared->ready) == -1)
    {
        perror("report sem_destroy");
        success = false;
    }

    if (munmap(address, sizeof(SharedReport)) == -1)
    {
        perror("scheduler munmap");
        success = false;
    }

    if (shm_unlink(name.c_str()) == -1)
    {
        perror("shm_unlink");
        success = false;
    }

    return success;
}

bool runSchedule(const std::vector<Job> &jobs, const std::string &algorithm,
                 int quantum, Logger &logger, ReportSummary &summary)
{
    ScheduleState state;
    state.jobs = jobs;
    state.current_time = 0;
    state.next_arrival = 0;
    state.completed_jobs = 0;
    state.context_switches = 0;
    state.stop = false;
    state.logger = &logger;

    int result = pthread_mutex_init(&state.mutex, nullptr);

    if (result != 0)
    {
        std::cerr << "pthread_mutex_init: " << std::strerror(result) << "\n";
        return false;
    }

    int job_count = static_cast<int>(jobs.size());

    // Store pointers so partial initialization can also be cleaned up.
    sem_t *semaphores[MAX_JOBS + 3];
    semaphores[0] = &state.done;
    semaphores[1] = &state.arrival_request;
    semaphores[2] = &state.arrival_done;

    for (int i = 0; i < job_count; i = i + 1)
    {
        semaphores[i + 3] = &state.run[i];
    }

    int initialized = 0;

    while (initialized < job_count + 3)
    {
        if (sem_init(semaphores[initialized], 0, 0) == -1)
        {
            perror("sem_init");
            break;
        }

        initialized = initialized + 1;
    }

    bool success = initialized == job_count + 3;
    pthread_t job_threads[MAX_JOBS];
    JobThreadArgument arguments[MAX_JOBS];
    pthread_t arrival_thread;
    int created = 0;
    bool arrival_created = false;

    if (success)
    {
        while (created < job_count)
        {
            arguments[created].state = &state;
            arguments[created].job_index = created;
            result = pthread_create(&job_threads[created], nullptr, jobThread,
                                    &arguments[created]);

            if (result != 0)
            {
                std::cerr << "pthread_create (job): " << std::strerror(result) << "\n";
                success = false;
                break;
            }

            created = created + 1;
        }
    }

    if (success)
    {
        result = pthread_create(&arrival_thread, nullptr, arrivalThread, &state);

        if (result == 0)
        {
            arrival_created = true;
        }
        else
        {
            std::cerr << "pthread_create (arrival): " << std::strerror(result) << "\n";
            success = false;
        }
    }

    std::string name = algorithmName(algorithm, quantum);

    if (success)
    {
        std::cout << "\n=== " << name << " ===\n";
        logEvent(logger, "=== " + name + " ===");
        dispatch(state, algorithm, quantum);
    }

    // Wake workers and arrival thread so they can leave their semaphore waits.
    pthread_mutex_lock(&state.mutex);
    state.stop = true;
    pthread_mutex_unlock(&state.mutex);

    for (int i = 0; i < created; i = i + 1)
    {
        postSemaphore(&state.run[i]);
    }

    if (arrival_created)
    {
        postSemaphore(&state.arrival_request);
        pthread_join(arrival_thread, nullptr);
    }

    for (int i = 0; i < created; i = i + 1)
    {
        pthread_join(job_threads[i], nullptr);
    }

    // Only the dispatcher remains, so no mutex is needed for final reads.
    if (success)
    {
        printGantt(state);
        calculateMetrics(state, name, summary);
        logEvent(logger, "=== End of " + name + " ===");
    }

    for (int i = 0; i < initialized; i = i + 1)
    {
        if (sem_destroy(semaphores[i]) == -1)
        {
            perror("sem_destroy");
            success = false;
        }
    }

    result = pthread_mutex_destroy(&state.mutex);

    if (result != 0)
    {
        std::cerr << "pthread_mutex_destroy: " << std::strerror(result) << "\n";
        success = false;
    }

    if (success)
    {
        success = startReport(summary, logger.write_end);
    }

    return success;
}

void printComparison(const std::vector<ReportSummary> &summaries)
{
    std::cout << "\nAlgorithm comparison:\n";
    std::cout << std::left << std::setw(24) << "Algorithm"
              << std::right << std::setw(15) << "Avg waiting"
              << std::setw(17) << "Avg turnaround"
              << std::setw(15) << "Avg response"
              << std::setw(19) << "Context switches" << "\n";
    std::cout << std::fixed << std::setprecision(2);

    for (std::size_t i = 0; i < summaries.size(); i = i + 1)
    {
        const ReportSummary &summary = summaries[i];
        std::cout << std::left << std::setw(24) << summary.algorithm
                  << std::right << std::setw(15) << summary.average_waiting
                  << std::setw(17) << summary.average_turnaround
                  << std::setw(15) << summary.average_response
                  << std::setw(19) << summary.context_switches << "\n";
    }
}

void printUsage()
{
    std::cerr << "Usage: ./scheduler <input_file> <fcfs|sjf|srtf|rr|all> [quantum]\n"
              << "The default quantum for rr and all is 2.\n";
}

int main(int argc, char *argv[])
{
    if (argc != 3 && argc != 4)
    {
        printUsage();
        return 1;
    }

    std::string algorithm = argv[2];

    if (algorithm != "fcfs" && algorithm != "sjf" && algorithm != "srtf" &&
        algorithm != "rr" && algorithm != "all")
    {
        printUsage();
        return 1;
    }

    int quantum = 2;

    if (argc == 4)
    {
        if ((algorithm != "rr" && algorithm != "all") ||
            !readQuantum(argv[3], quantum))
        {
            std::cerr << "Quantum must be a positive integer for rr or all.\n";
            return 1;
        }
    }

    std::vector<Job> jobs;

    if (!readJobs(argv[1], jobs))
    {
        return 1;
    }

    // Handle a failed logger pipe as an error instead of terminating on SIGPIPE.
    if (std::signal(SIGPIPE, SIG_IGN) == SIG_ERR)
    {
        perror("signal");
        return 1;
    }

    Logger logger;

    if (!startLogger(logger))
    {
        return 1;
    }

    std::vector<std::string> algorithms;

    if (algorithm == "all")
    {
        algorithms.push_back("fcfs");
        algorithms.push_back("sjf");
        algorithms.push_back("srtf");
        algorithms.push_back("rr");
    }
    else
    {
        algorithms.push_back(algorithm);
    }

    std::vector<ReportSummary> summaries;
    bool success = true;

    for (std::size_t i = 0; i < algorithms.size(); i = i + 1)
    {
        ReportSummary summary;

        // runSchedule copies the original job table for every algorithm.
        if (!runSchedule(jobs, algorithms[i], quantum, logger, summary))
        {
            success = false;
            break;
        }

        summaries.push_back(summary);
    }

    if (success && algorithm == "all")
    {
        printComparison(summaries);
    }

    if (!finishLogger(logger))
    {
        success = false;
    }

    if (success)
    {
        return 0;
    }

    return 1;
}
