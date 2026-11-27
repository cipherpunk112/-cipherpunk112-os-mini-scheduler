#include "logger.h"
#include "common.h"

#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <unistd.h>

// The logger is a child process, not a thread.
static int runLogger(int read_end)
{
    if (dup2(read_end, STDIN_FILENO) == -1)
    {
        perror("logger dup2");
        close(read_end);
        return 1;
    }

    if (read_end != STDIN_FILENO)
    {
        close(read_end);
    }

    FILE *file = fopen("schedule.log", "a");
    if (file == nullptr)
    {
        perror("schedule.log");
        return 1;
    }

    char line[512];
    bool success = true;

    while (fgets(line, sizeof(line), stdin) != nullptr)
    {
        if (fputs(line, file) == EOF)
        {
            success = false;
            break;
        }
    }

    if (ferror(stdin) != 0)
    {
        success = false;
    }

    if (fclose(file) == EOF)
    {
        success = false;
    }

    if (!success)
    {
        perror("logger I/O");
        return 1;
    }

    return 0;
}

bool startLogger(Logger &logger)
{
    logger.write_end = -1;
    logger.process_id = -1;
    logger.failed = false;

    int ends[2];

    if (pipe(ends) == -1)
    {
        perror("pipe");
        return false;
    }

    // Do not let the exec'ed report program inherit the pipe writer.
    if (fcntl(ends[1], F_SETFD, FD_CLOEXEC) == -1)
    {
        perror("fcntl");
        close(ends[0]);
        close(ends[1]);
        return false;
    }

    pid_t child = fork();

    if (child == -1)
    {
        perror("logger fork");
        close(ends[0]);
        close(ends[1]);
        return false;
    }

    if (child == 0)
    {
        close(ends[1]);
        int result = runLogger(ends[0]);
        _exit(result);
    }

    close(ends[0]);
    logger.write_end = ends[1];
    logger.process_id = child;
    return true;
}

// The caller holds the scheduler mutex when threads can access the logger.
void logEvent(Logger &logger, const std::string &event)
{
    if (logger.failed)
    {
        return;
    }

    std::string line = event + "\n";
    std::size_t written = 0;

    while (written < line.size())
    {
        ssize_t count = write(logger.write_end, line.c_str() + written,
                              line.size() - written);

        if (count == -1 && errno == EINTR)
        {
            continue;
        }

        if (count <= 0)
        {
            perror("logger pipe");
            logger.failed = true;
            return;
        }

        written = written + static_cast<std::size_t>(count);
    }
}

bool finishLogger(Logger &logger)
{
    close(logger.write_end);
    bool child_ok = waitForChild(logger.process_id);

    if (!child_ok)
    {
        std::fprintf(stderr, "Logger process did not finish successfully.\n");
    }

    return child_ok && !logger.failed;
}
