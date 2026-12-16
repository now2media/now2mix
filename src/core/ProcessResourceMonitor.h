#ifndef PROCESSRESOURCEMONITOR_H
#define PROCESSRESOURCEMONITOR_H

#include <condition_variable>
#include <mutex>
#include <thread>

struct ProcessResourceStats {
    double cpuPercent = 0.0;
    double ramMB = 0.0;
    double gpuPercent = -1.0;
};

class ProcessResourceMonitor {
public:
    ProcessResourceMonitor();
    ~ProcessResourceMonitor();

    ProcessResourceMonitor(const ProcessResourceMonitor &) = delete;
    ProcessResourceMonitor &operator=(const ProcessResourceMonitor &) = delete;

    void stop();
    ProcessResourceStats latest() const;

private:
    void sampleLoop();

    mutable std::mutex m_mutex;
    std::condition_variable m_cv;
    bool m_stop = false;
    ProcessResourceStats m_latest;
    std::thread m_thread;
};

#endif // PROCESSRESOURCEMONITOR_H
