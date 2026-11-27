#ifndef LOGGER_H
#define LOGGER_H

#include <string>
#include <sys/types.h>

struct Logger
{
    int write_end;
    pid_t process_id;
    bool failed;
};

bool startLogger(Logger &logger);
void logEvent(Logger &logger, const std::string &event);
bool finishLogger(Logger &logger);

#endif
