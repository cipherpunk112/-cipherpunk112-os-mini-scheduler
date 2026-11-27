#include "common.h"

#include <fcntl.h>
#include <iomanip>
#include <iostream>
#include <sys/mman.h>
#include <unistd.h>

int main(int argc, char *argv[])
{
    if (argc != 2)
    {
        std::cerr << "Usage: report <shared_memory_name>\n";
        return 1;
    }

    int fd = shm_open(argv[1], O_RDWR, 0);

    if (fd == -1)
    {
        perror("report shm_open");
        return 1;
    }

    void *address = mmap(nullptr, sizeof(SharedReport),
                         PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);

    if (address == MAP_FAILED)
    {
        perror("report mmap");
        return 1;
    }

    SharedReport *shared = static_cast<SharedReport *>(address);

    // Block until the scheduler has written the entire summary.
    waitSemaphore(&shared->ready);
    const ReportSummary &summary = shared->summary;

    std::cout << "\nFinal report: " << summary.algorithm << "\n";
    std::cout << std::left << std::setw(33) << "Job"
              << std::right << std::setw(9) << "Arrival"
              << std::setw(8) << "Burst"
              << std::setw(12) << "Completion"
              << std::setw(12) << "Turnaround"
              << std::setw(10) << "Waiting"
              << std::setw(10) << "Response" << "\n";

    for (int i = 0; i < summary.job_count; i = i + 1)
    {
        const JobMetrics &job = summary.jobs[i];

        std::cout << std::left << std::setw(33) << job.id
                  << std::right << std::setw(9) << job.arrival
                  << std::setw(8) << job.burst
                  << std::setw(12) << job.completion
                  << std::setw(12) << job.turnaround
                  << std::setw(10) << job.waiting
                  << std::setw(10) << job.response << "\n";
    }

    std::cout << std::fixed << std::setprecision(2);
    std::cout << "Average turnaround: " << summary.average_turnaround << "\n";
    std::cout << "Average waiting: " << summary.average_waiting << "\n";
    std::cout << "Average response: " << summary.average_response << "\n";
    std::cout << "Context switches: " << summary.context_switches << "\n";
    std::cout.flush();
    bool output_ok = static_cast<bool>(std::cout);

    if (munmap(address, sizeof(SharedReport)) == -1)
    {
        perror("report munmap");
        return 1;
    }

    if (!output_ok)
    {
        return 1;
    }

    return 0;
}
