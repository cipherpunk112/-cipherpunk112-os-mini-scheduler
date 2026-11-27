# Mini CPU Scheduler

A multithreaded CPU scheduling simulator for Linux, written in C++17. It demonstrates CPU scheduling algorithms, thread synchronization, inter-process communication, and performance measurement using the C++ standard library and POSIX APIs.

## Features

- FCFS (First-Come, First-Served)
- SJF (Shortest Job First)
- SRTF (Shortest Remaining Time First)
- Round Robin with a configurable time quantum
- Live execution using one worker thread per job and a separate arrival thread
- Gantt chart, context-switch count, and per-job scheduling metrics
- Event logging through a pipe and a separate logger process
- Shared-memory reporting through a separate report executable
- Comparison of all four algorithms on the same input

## Requirements

- Linux
- A C++17-compatible compiler (GCC / g++)
- GNU Make
- POSIX threads, semaphores, and shared memory

No external C++ libraries are required.

## Build and run

From the project directory, build both executables:

```bash
make
```

Run an individual algorithm:

```bash
./scheduler inputs/jobs1.txt fcfs
./scheduler inputs/jobs1.txt sjf
./scheduler inputs/jobs1.txt srtf
./scheduler inputs/jobs1.txt rr 2
```

Compare every algorithm:

```bash
./scheduler inputs/jobs1.txt all 2
./scheduler inputs/jobs2.txt all 2
./scheduler inputs/jobs3.txt all 2
```

Command format:

```text
./scheduler <input_file> <algorithm> [quantum]
```

Valid algorithm names are `fcfs`, `sjf`, `srtf`, `rr`, and `all`. The optional quantum is a positive integer for Round Robin or all mode and defaults to 2. All mode runs each algorithm on a fresh copy of the input.

View the event log:

```bash
cat schedule.log
```

Clean generated files:

```bash
make clean
```

## Input format

Each line contains a job ID, arrival time, and burst time:

```text
# job_id arrival_time burst_time
P1 0 5
P2 1 3
P3 2 8
```

Blank lines and comments beginning with `#` are ignored. Input may be unsorted. The program rejects missing or empty files, malformed fields, duplicate job IDs, negative arrivals, and nonpositive bursts.

| Input file | Scenario |
| --- | --- |
| `inputs/jobs1.txt` | Staggered arrivals and a Round Robin example |
| `inputs/jobs2.txt` | Simultaneous arrivals with different burst lengths |
| `inputs/jobs3.txt` | Unsorted arrivals and CPU idle gaps |

## Project structure

```text
os-mini-scheduler/
├── src/
│   ├── common.h
│   ├── logger.cpp
│   ├── logger.h
│   ├── report.cpp
│   └── scheduler.cpp
├── inputs/
│   ├── jobs1.txt
│   ├── jobs2.txt
│   └── jobs3.txt
├── Makefile
├── README.md
├── results.txt
└── .gitignore
```

## Implementation

- **Scheduler:** parses and validates jobs, creates worker and arrival threads, dispatches jobs, and calculates the Gantt chart and metrics.
- **Logger:** runs in a forked child process. The scheduler sends events through a pipe, and the child uses `dup2()` to read them from standard input and append them to `schedule.log`.
- **Report:** runs as a separate executable started with `fork()` and `exec()`. It attaches to POSIX shared memory using `shm_open()` and `mmap()`, waits until report data is ready, and prints the final metrics.
- **Common header:** defines shared reporting structures, constants, and semaphore and child-process helpers.

### Synchronization

The shared mutex protects the mutable job table, clock, ready queue, arrival and completion counters, Gantt log, context-switch count, stop flag, and logger access. Console output is serialized under the same mutex. The mutex is not held during semaphore waits or simulated delays.

| Semaphore | Initial value | Purpose |
| --- | ---: | --- |
| `run[i]` | 0 | Allows the selected job thread to execute |
| `done` | 0 | Job signals completion of one simulated unit |
| `arrival_request` | 0 | Dispatcher requests arrivals for the current time |
| `arrival_done` | 0 | Arrival thread confirms due jobs have been queued |
| `shared->ready` | 0 | Process-shared notification that report data is ready |

At time zero and after every simulated time unit, the arrival thread enqueues jobs that are due. The dispatcher waits for this operation, selects a job, posts its run semaphore, and waits for that job to complete one unit before updating the simulated clock and metrics.

FCFS and SJF retain the chosen job until completion. SRTF reevaluates the shortest remaining time at each time-unit boundary, while Round Robin enforces the configured quantum. When the ready queue is empty, the CPU advances through an idle unit.

Threads are joined and synchronization objects destroyed when execution finishes. The parent waits for its child processes, closes pipe descriptors, and releases shared memory.

## Scheduling conventions

- One simulated time unit is 50 ms, configurable through `TIME_UNIT_MS` in `src/common.h`.
- Ties prefer earlier arrivals, then lexicographically smaller job IDs.
- SRTF does not preempt a running job when remaining times are equal.
- Round Robin enqueues newly arrived jobs before requeuing a quantum-expired job.
- If no other job is ready at quantum expiry, the running job receives a fresh quantum.
- Adjacent Gantt intervals for the same job are combined. Idle time is represented by `IDLE`.
- Context switches count direct transitions between different jobs, excluding the first dispatch and transitions involving idle time.
- Turnaround time = completion time − arrival time.
- Waiting time = turnaround time − burst time.
- Response time = first start time − arrival time.

## Example result

For `inputs/jobs1.txt` using Round Robin with quantum 2:

| Job | Completion | Turnaround | Waiting | Response |
| --- | ---: | ---: | ---: | ---: |
| P1 | 12 | 12 | 7 | 0 |
| P2 | 9 | 8 | 5 | 1 |
| P3 | 16 | 14 | 6 | 2 |

Average turnaround: **11.33**, average waiting: **6.00**, average response: **1.00**, context switches: **7**.

See `results.txt` for comparison results across all three sample inputs.

## Limitations

- Supports up to 100 jobs with unique printable IDs of 1–31 characters; `IDLE` is reserved.
- Arrival times must be nonnegative, burst times must be positive, and total simulated time must fit within a signed integer.
- Large simulated times take longer because the simulation uses a fixed delay for every time unit.
- Run from the project directory so the scheduler can locate the report executable.
- Run one invocation at a time to avoid mixing events in the appended log.
