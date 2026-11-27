CXX = g++
CXXFLAGS = -std=c++17 -Wall -Wextra -pthread
LDLIBS = -lrt

all: scheduler report

scheduler: src/scheduler.cpp src/logger.cpp src/logger.h src/common.h
	$(CXX) $(CXXFLAGS) src/scheduler.cpp src/logger.cpp -o scheduler $(LDLIBS)

report: src/report.cpp src/common.h
	$(CXX) $(CXXFLAGS) src/report.cpp -o report $(LDLIBS)

clean:
	rm -f scheduler report schedule.log

.PHONY: all clean
