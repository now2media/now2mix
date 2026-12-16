#include "ProcessResourceMonitor.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <cwchar>
#elif defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <mach/mach.h>
#include <mach/task_info.h>
#include <sys/resource.h>
#include <unistd.h>
#elif defined(__linux__)
#include <dirent.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <unistd.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unordered_map>
#endif

namespace {

int logicalCoreCount() {
    const unsigned int n = std::thread::hardware_concurrency();
    return n > 0 ? static_cast<int>(n) : 1;
}

#if defined(_WIN32) || defined(__linux__)
struct NvmlProcessUtilizationSample {
    unsigned int pid;
    unsigned long long timeStamp;
    unsigned int smUtil;
    unsigned int memUtil;
    unsigned int encUtil;
    unsigned int decUtil;
};

using NvmlInitFn = int (*)();
using NvmlShutdownFn = int (*)();
using NvmlDeviceGetCountFn = int (*)(unsigned int *);
using NvmlDeviceGetHandleFn = int (*)(unsigned int, void **);
using NvmlDeviceGetProcUtilFn = int (*)(void *, NvmlProcessUtilizationSample *,
                                        unsigned int *, unsigned long long);

constexpr int kNvmlSuccess = 0;
constexpr int kNvmlErrorNotSupported = 3;
constexpr int kNvmlErrorNotFound = 6;
constexpr int kNvmlErrorInsufficientSize = 7;

class NvmlProcSampler {
public:
    ~NvmlProcSampler() { shutdown(); }

    void ensureLoaded() {
        if (m_attempted)
            return;
        m_attempted = true;
#if defined(_WIN32)
        m_lib = LoadLibraryA("nvml.dll");
        if (!m_lib)
            return;
        auto loadSym = [this](const char *name) -> void * {
            return reinterpret_cast<void *>(GetProcAddress(m_lib, name));
        };
#else
        m_lib = dlopen("libnvidia-ml.so.1", RTLD_LAZY | RTLD_LOCAL);
        if (!m_lib)
            m_lib = dlopen("libnvidia-ml.so", RTLD_LAZY | RTLD_LOCAL);
        if (!m_lib)
            return;
        auto loadSym = [this](const char *name) -> void * {
            return dlsym(m_lib, name);
        };
#endif
        m_init = reinterpret_cast<NvmlInitFn>(loadSym("nvmlInit_v2"));
        m_shutdown = reinterpret_cast<NvmlShutdownFn>(loadSym("nvmlShutdown"));
        m_getCount = reinterpret_cast<NvmlDeviceGetCountFn>(loadSym("nvmlDeviceGetCount_v2"));
        m_getHandle = reinterpret_cast<NvmlDeviceGetHandleFn>(loadSym("nvmlDeviceGetHandleByIndex_v2"));
        m_getProcUtil = reinterpret_cast<NvmlDeviceGetProcUtilFn>(loadSym("nvmlDeviceGetProcessUtilization"));

        if (!m_init || !m_getCount || !m_getHandle || !m_getProcUtil) {
            shutdown();
            return;
        }
        if (m_init() != kNvmlSuccess) {
            shutdown();
            return;
        }
        m_initialized = true;
        unsigned int count = 0;
        if (m_getCount(&count) == kNvmlSuccess && count > 0) {
            m_devices.resize(count, nullptr);
            for (unsigned int i = 0; i < count; ++i) {
                if (m_getHandle(i, &m_devices[i]) != kNvmlSuccess) {
                    m_devices[i] = nullptr;
                }
            }
            m_lastTsPerDev.assign(count, 0ULL);
        }
    }

    double sample(unsigned int selfPid) {
        ensureLoaded();
        if (!m_initialized || m_devices.empty())
            return -1.0;

        bool anySupported = false;
        unsigned int maxUtil = 0;
        for (size_t i = 0; i < m_devices.size(); ++i) {
            void *dev = m_devices[i];
            if (!dev)
                continue;
            const unsigned long long queryTs =
                (m_lastTsPerDev[i] > 2000000ULL) ? (m_lastTsPerDev[i] - 2000000ULL) : 0ULL;
            unsigned int count = static_cast<unsigned int>(m_samples.size());
            if (count < 64) {
                m_samples.resize(64);
                count = 64;
            }
            int rc = m_getProcUtil(dev, m_samples.data(), &count, queryTs);
            if (rc == kNvmlErrorInsufficientSize && count > 0 && count <= 4096) {
                m_samples.resize(count);
                rc = m_getProcUtil(dev, m_samples.data(), &count, queryTs);
            }
            if (rc == kNvmlSuccess) {
                anySupported = true;
                unsigned long long newestTs = m_lastTsPerDev[i];
                unsigned long long bestSelfTs = 0;
                unsigned int bestSelfUtil = 0;
                bool hasSelf = false;
                for (unsigned int s = 0; s < count; ++s) {
                    const auto &smp = m_samples[s];
                    if (smp.timeStamp > newestTs)
                        newestTs = smp.timeStamp;
                    if (smp.pid == selfPid && smp.timeStamp >= bestSelfTs) {
                        bestSelfTs = smp.timeStamp;
                        bestSelfUtil = std::max({smp.smUtil, smp.decUtil, smp.encUtil});
                        hasSelf = true;
                    }
                }
                m_lastTsPerDev[i] = std::max(m_lastTsPerDev[i], newestTs);
                if (hasSelf &&
                    (m_lastTsPerDev[i] <= bestSelfTs ||
                     (m_lastTsPerDev[i] - bestSelfTs) <= 2500000ULL)) {
                    maxUtil = std::max(maxUtil, bestSelfUtil);
                }
            } else if (rc == kNvmlErrorNotFound) {
                anySupported = true;
            } else if (rc == kNvmlErrorNotSupported) {
                continue;
            }
        }
        if (!anySupported)
            return -1.0;
        return std::clamp(static_cast<double>(maxUtil), 0.0, 100.0);
    }

    void shutdown() {
        if (m_initialized && m_shutdown) {
            m_shutdown();
        }
        m_initialized = false;
        m_devices.clear();
        m_lastTsPerDev.clear();
        if (m_lib) {
#if defined(_WIN32)
            FreeLibrary(m_lib);
#else
            dlclose(m_lib);
#endif
            m_lib = nullptr;
        }
    }

private:
    bool m_attempted = false;
    bool m_initialized = false;
#if defined(_WIN32)
    HMODULE m_lib = nullptr;
#else
    void *m_lib = nullptr;
#endif
    NvmlInitFn m_init = nullptr;
    NvmlShutdownFn m_shutdown = nullptr;
    NvmlDeviceGetCountFn m_getCount = nullptr;
    NvmlDeviceGetHandleFn m_getHandle = nullptr;
    NvmlDeviceGetProcUtilFn m_getProcUtil = nullptr;
    std::vector<void *> m_devices;
    std::vector<unsigned long long> m_lastTsPerDev;
    std::vector<NvmlProcessUtilizationSample> m_samples;
};
#endif

#if defined(_WIN32)
struct WinProcMemCounters {
    DWORD cb;
    DWORD PageFaultCount;
    SIZE_T PeakWorkingSetSize;
    SIZE_T WorkingSetSize;
    SIZE_T QuotaPeakPagedPoolUsage;
    SIZE_T QuotaPagedPoolUsage;
    SIZE_T QuotaPeakNonPagedPoolUsage;
    SIZE_T QuotaNonPagedPoolUsage;
    SIZE_T PagefileUsage;
    SIZE_T PeakPagefileUsage;
};

using K32GetProcessMemoryInfoFn = BOOL(WINAPI *)(HANDLE, WinProcMemCounters *, DWORD);
using PdhOpenQueryWFn = PDH_STATUS(WINAPI *)(LPCWSTR, DWORD_PTR, PDH_HQUERY *);
using PdhAddEnglishCounterWFn = PDH_STATUS(WINAPI *)(PDH_HQUERY, LPCWSTR, DWORD_PTR, PDH_HCOUNTER *);
using PdhCollectQueryDataFn = PDH_STATUS(WINAPI *)(PDH_HQUERY);
using PdhGetFormattedCounterArrayWFn = PDH_STATUS(WINAPI *)(PDH_HCOUNTER, DWORD, LPDWORD, LPDWORD,
                                                            PPDH_FMT_COUNTERVALUE_ITEM_W);
using PdhCloseQueryFn = PDH_STATUS(WINAPI *)(PDH_HQUERY);

class WinPdhGpuSampler {
public:
    ~WinPdhGpuSampler() { close(); }

    void ensureInit(DWORD pid) {
        if (m_attempted)
            return;
        m_attempted = true;
        m_pdh = LoadLibraryA("pdh.dll");
        if (!m_pdh)
            return;
        m_openQuery = reinterpret_cast<PdhOpenQueryWFn>(GetProcAddress(m_pdh, "PdhOpenQueryW"));
        m_addCounter = reinterpret_cast<PdhAddEnglishCounterWFn>(GetProcAddress(m_pdh, "PdhAddEnglishCounterW"));
        m_collect = reinterpret_cast<PdhCollectQueryDataFn>(GetProcAddress(m_pdh, "PdhCollectQueryData"));
        m_getArray = reinterpret_cast<PdhGetFormattedCounterArrayWFn>(GetProcAddress(m_pdh, "PdhGetFormattedCounterArrayW"));
        m_closeQuery = reinterpret_cast<PdhCloseQueryFn>(GetProcAddress(m_pdh, "PdhCloseQuery"));
        if (!m_openQuery || !m_addCounter || !m_collect || !m_getArray || !m_closeQuery) {
            close();
            return;
        }
        if (m_openQuery(nullptr, 0, &m_query) != ERROR_SUCCESS || !m_query) {
            close();
            return;
        }
        const std::wstring path =
            L"\\GPU Engine(pid_" + std::to_wstring(pid) + L"_*)\\Utilization Percentage";
        if (m_addCounter(m_query, path.c_str(), 0, &m_counter) != ERROR_SUCCESS || !m_counter) {
            close();
            return;
        }
        m_collect(m_query);
        m_ready = true;
    }

    double sample(DWORD pid) {
        ensureInit(pid);
        if (!m_ready)
            return -1.0;
        if (m_collect(m_query) != ERROR_SUCCESS)
            return -1.0;

        DWORD bufSize = 0;
        DWORD itemCount = 0;
        PDH_STATUS st = m_getArray(m_counter, PDH_FMT_DOUBLE, &bufSize, &itemCount, nullptr);
        if (st == PDH_NO_DATA)
            return 0.0;
        if (st != static_cast<PDH_STATUS>(PDH_MORE_DATA) || bufSize == 0)
            return -1.0;

        m_buf.resize(bufSize);
        auto *items = reinterpret_cast<PPDH_FMT_COUNTERVALUE_ITEM_W>(m_buf.data());
        st = m_getArray(m_counter, PDH_FMT_DOUBLE, &bufSize, &itemCount, items);
        if (st != ERROR_SUCCESS)
            return -1.0;

        double engSums[8] = {};
        std::wstring engNames[8];
        int engCount = 0;
        double otherMax = 0.0;

        for (DWORD i = 0; i < itemCount; ++i) {
            if (items[i].FmtValue.CStatus != ERROR_SUCCESS)
                continue;
            const double val = items[i].FmtValue.doubleValue;
            if (val <= 0.0 || !items[i].szName)
                continue;
            const wchar_t *p = std::wcsstr(items[i].szName, L"engtype_");
            if (!p) {
                otherMax = std::max(otherMax, val);
                continue;
            }
            std::wstring eng(p + 8);
            bool matched = false;
            for (int e = 0; e < engCount; ++e) {
                if (engNames[e] == eng) {
                    engSums[e] += val;
                    matched = true;
                    break;
                }
            }
            if (!matched) {
                if (engCount < 8) {
                    engNames[engCount] = eng;
                    engSums[engCount] = val;
                    ++engCount;
                } else {
                    otherMax = std::max(otherMax, val);
                }
            }
        }
        double peak = otherMax;
        for (int e = 0; e < engCount; ++e) {
            peak = std::max(peak, engSums[e]);
        }
        return std::clamp(peak, 0.0, 100.0);
    }

    void close() {
        if (m_query && m_closeQuery) {
            m_closeQuery(m_query);
        }
        m_query = nullptr;
        m_counter = nullptr;
        m_ready = false;
        if (m_pdh) {
            FreeLibrary(m_pdh);
            m_pdh = nullptr;
        }
    }

private:
    bool m_attempted = false;
    bool m_ready = false;
    HMODULE m_pdh = nullptr;
    PDH_HQUERY m_query = nullptr;
    PDH_HCOUNTER m_counter = nullptr;
    PdhOpenQueryWFn m_openQuery = nullptr;
    PdhAddEnglishCounterWFn m_addCounter = nullptr;
    PdhCollectQueryDataFn m_collect = nullptr;
    PdhGetFormattedCounterArrayWFn m_getArray = nullptr;
    PdhCloseQueryFn m_closeQuery = nullptr;
    std::vector<uint8_t> m_buf;
};

static uint64_t fileTimeToU64(const FILETIME &ft) {
    return (static_cast<uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
}

class PlatformSampler {
public:
    PlatformSampler() {
        m_pid = GetCurrentProcessId();
        m_memFn = reinterpret_cast<K32GetProcessMemoryInfoFn>(
            GetProcAddress(GetModuleHandleA("kernel32.dll"), "K32GetProcessMemoryInfo"));
    }

    ProcessResourceStats sample(double wallDeltaSec) {
        ProcessResourceStats out;

        FILETIME cTime{}, eTime{}, kTime{}, uTime{};
        if (GetProcessTimes(GetCurrentProcess(), &cTime, &eTime, &kTime, &uTime)) {
            const uint64_t curTicks = fileTimeToU64(kTime) + fileTimeToU64(uTime);
            if (m_hasPrevCpu && wallDeltaSec > 0.05) {
                const double procSec = static_cast<double>(curTicks - m_prevCpuTicks) * 1e-7;
                out.cpuPercent = std::clamp(
                    (procSec / (wallDeltaSec * logicalCoreCount())) * 100.0, 0.0, 100.0);
            }
            m_prevCpuTicks = curTicks;
            m_hasPrevCpu = true;
        }

        if (m_memFn) {
            WinProcMemCounters pmc{};
            pmc.cb = sizeof(pmc);
            if (m_memFn(GetCurrentProcess(), &pmc, sizeof(pmc))) {
                out.ramMB = static_cast<double>(pmc.WorkingSetSize) / (1024.0 * 1024.0);
            }
        }

        double gpu = m_pdh.sample(m_pid);
        if (gpu < 0.0) {
            gpu = m_nvml.sample(static_cast<unsigned int>(m_pid));
        }
        out.gpuPercent = gpu;
        return out;
    }

private:
    DWORD m_pid = 0;
    K32GetProcessMemoryInfoFn m_memFn = nullptr;
    uint64_t m_prevCpuTicks = 0;
    bool m_hasPrevCpu = false;
    WinPdhGpuSampler m_pdh;
    NvmlProcSampler m_nvml;
};

#elif defined(__APPLE__)

static int64_t cfNumberToI64(CFTypeRef ref) {
    if (!ref || CFGetTypeID(ref) != CFNumberGetTypeID())
        return -1;
    int64_t v = -1;
    if (CFNumberGetValue(static_cast<CFNumberRef>(ref), kCFNumberSInt64Type, &v))
        return v;
    return -1;
}

class PlatformSampler {
public:
    PlatformSampler() {
        m_pidTag = "pid " + std::to_string(static_cast<long>(getpid())) + ",";
    }

    ProcessResourceStats sample(double wallDeltaSec) {
        ProcessResourceStats out;

        struct rusage ru{};
        if (getrusage(RUSAGE_SELF, &ru) == 0) {
            const double curSec =
                (static_cast<double>(ru.ru_utime.tv_sec) +
                 static_cast<double>(ru.ru_utime.tv_usec) * 1e-6) +
                (static_cast<double>(ru.ru_stime.tv_sec) +
                 static_cast<double>(ru.ru_stime.tv_usec) * 1e-6);
            if (m_hasPrevCpu && wallDeltaSec > 0.05) {
                const double delta = std::max(0.0, curSec - m_prevCpuSec);
                out.cpuPercent = std::clamp(
                    (delta / (wallDeltaSec * logicalCoreCount())) * 100.0, 0.0, 100.0);
            }
            m_prevCpuSec = curSec;
            m_hasPrevCpu = true;
        }

        task_vm_info_data_t vmInfo{};
        mach_msg_type_number_t count = TASK_VM_INFO_COUNT;
        if (task_info(mach_task_self(), TASK_VM_INFO,
                      reinterpret_cast<task_info_t>(&vmInfo), &count) == KERN_SUCCESS) {
            out.ramMB = static_cast<double>(vmInfo.phys_footprint) / (1024.0 * 1024.0);
        }

        out.gpuPercent = sampleGpu(wallDeltaSec);
        return out;
    }

private:
    double sampleGpu(double wallDeltaSec) {
        io_iterator_t accelIter = IO_OBJECT_NULL;
        CFMutableDictionaryRef match = IOServiceMatching("IOAccelerator");
        if (!match)
            return -1.0;
        if (IOServiceGetMatchingServices(MACH_PORT_NULL, match, &accelIter) != KERN_SUCCESS) {
            return -1.0;
        }

        bool foundSelfProcessUsage = false;
        uint64_t totalGpuNs = 0;
        double deviceFallbackPct = -1.0;

        io_service_t accel = IO_OBJECT_NULL;
        while ((accel = IOIteratorNext(accelIter)) != IO_OBJECT_NULL) {
            io_iterator_t childIter = IO_OBJECT_NULL;
            if (IORegistryEntryGetChildIterator(accel, kIOServicePlane, &childIter) == KERN_SUCCESS) {
                io_registry_entry_t child = IO_OBJECT_NULL;
                while ((child = IOIteratorNext(childIter)) != IO_OBJECT_NULL) {
                    CFMutableDictionaryRef props = nullptr;
                    if (IORegistryEntryCreateCFProperties(child, &props, kCFAllocatorDefault, 0) == KERN_SUCCESS && props) {
                        bool isSelf = false;
                        CFTypeRef creatorRef = CFDictionaryGetValue(props, CFSTR("IOUserClientCreator"));
                        if (creatorRef && CFGetTypeID(creatorRef) == CFStringGetTypeID()) {
                            char creatorBuf[256];
                            if (CFStringGetCString(static_cast<CFStringRef>(creatorRef),
                                                   creatorBuf, sizeof(creatorBuf),
                                                   kCFStringEncodingUTF8)) {
                                if (std::string(creatorBuf).find(m_pidTag) != std::string::npos) {
                                    isSelf = true;
                                }
                            }
                        }
                        if (isSelf) {
                            CFTypeRef usageRef = CFDictionaryGetValue(props, CFSTR("AppUsage"));
                            if (usageRef && CFGetTypeID(usageRef) == CFArrayGetTypeID()) {
                                CFArrayRef arr = static_cast<CFArrayRef>(usageRef);
                                const CFIndex cnt = CFArrayGetCount(arr);
                                for (CFIndex i = 0; i < cnt; ++i) {
                                    CFTypeRef item = CFArrayGetValueAtIndex(arr, i);
                                    if (!item || CFGetTypeID(item) != CFDictionaryGetTypeID())
                                        continue;
                                    const int64_t ns = cfNumberToI64(
                                        CFDictionaryGetValue(static_cast<CFDictionaryRef>(item),
                                                             CFSTR("accumulatedGPUTime")));
                                    if (ns >= 0) {
                                        foundSelfProcessUsage = true;
                                        totalGpuNs += static_cast<uint64_t>(ns);
                                    }
                                }
                            }
                        }
                        CFRelease(props);
                    }
                    IOObjectRelease(child);
                }
                IOObjectRelease(childIter);
            }

            if (!foundSelfProcessUsage && deviceFallbackPct < 0.0) {
                CFTypeRef perfRef = IORegistryEntryCreateCFProperty(
                    accel, CFSTR("PerformanceStatistics"), kCFAllocatorDefault, 0);
                if (perfRef) {
                    if (CFGetTypeID(perfRef) == CFDictionaryGetTypeID()) {
                        CFDictionaryRef dict = static_cast<CFDictionaryRef>(perfRef);
                        int64_t util = cfNumberToI64(
                            CFDictionaryGetValue(dict, CFSTR("Device Utilization %")));
                        if (util < 0) {
                            util = cfNumberToI64(
                                CFDictionaryGetValue(dict, CFSTR("GPU Activity(%)")));
                        }
                        if (util >= 0) {
                            deviceFallbackPct = std::clamp(static_cast<double>(util), 0.0, 100.0);
                        }
                    }
                    CFRelease(perfRef);
                }
            }
            IOObjectRelease(accel);
        }
        IOObjectRelease(accelIter);

        if (foundSelfProcessUsage) {
            double pct = 0.0;
            if (m_hasPrevGpuNs && wallDeltaSec > 0.05 && totalGpuNs >= m_prevGpuNs) {
                const double deltaNs = static_cast<double>(totalGpuNs - m_prevGpuNs);
                pct = std::clamp((deltaNs / (wallDeltaSec * 1e9)) * 100.0, 0.0, 100.0);
            }
            m_prevGpuNs = totalGpuNs;
            m_hasPrevGpuNs = true;
            return pct;
        }
        return deviceFallbackPct;
    }

    std::string m_pidTag;
    double m_prevCpuSec = 0.0;
    bool m_hasPrevCpu = false;
    uint64_t m_prevGpuNs = 0;
    bool m_hasPrevGpuNs = false;
};

#elif defined(__linux__)

static bool readFileSmall(const char *path, char *buf, size_t cap) {
    const int fd = open(path, O_RDONLY);
    if (fd < 0)
        return false;
    size_t total = 0;
    while (total + 1 < cap) {
        const ssize_t n = read(fd, buf + total, cap - 1 - total);
        if (n <= 0)
            break;
        total += static_cast<size_t>(n);
    }
    close(fd);
    buf[total] = '\0';
    return total > 0;
}

class PlatformSampler {
public:
    PlatformSampler() {
        m_pid = static_cast<unsigned int>(getpid());
        const long clk = sysconf(_SC_CLK_TCK);
        m_clkTck = clk > 0 ? static_cast<double>(clk) : 100.0;
        const long pg = sysconf(_SC_PAGESIZE);
        m_pageSize = pg > 0 ? static_cast<double>(pg) : 4096.0;
    }

    ProcessResourceStats sample(double wallDeltaSec) {
        ProcessResourceStats out;

        char buf[4096];
        if (readFileSmall("/proc/self/stat", buf, sizeof(buf))) {
            const char *rparen = std::strrchr(buf, ')');
            if (rparen) {
                const char *p = rparen + 1;
                int fieldIdx = 2; // field 3 is state, fields 14 & 15 are utime & stime
                unsigned long long utime = 0;
                unsigned long long stime = 0;
                while (*p) {
                    while (*p == ' ')
                        ++p;
                    if (!*p)
                        break;
                    ++fieldIdx;
                    char *endPtr = nullptr;
                    if (fieldIdx == 14) {
                        utime = std::strtoull(p, &endPtr, 10);
                        p = endPtr;
                    } else if (fieldIdx == 15) {
                        stime = std::strtoull(p, &endPtr, 10);
                        break;
                    } else {
                        while (*p && *p != ' ')
                            ++p;
                    }
                }
                const uint64_t curTicks = utime + stime;
                if (m_hasPrevCpu && wallDeltaSec > 0.05) {
                    const double procSec = static_cast<double>(curTicks - m_prevCpuTicks) / m_clkTck;
                    out.cpuPercent = std::clamp(
                        (procSec / (wallDeltaSec * logicalCoreCount())) * 100.0, 0.0, 100.0);
                }
                m_prevCpuTicks = curTicks;
                m_hasPrevCpu = true;
            }
        }

        if (readFileSmall("/proc/self/statm", buf, sizeof(buf))) {
            unsigned long long sizePages = 0;
            unsigned long long rssPages = 0;
            if (std::sscanf(buf, "%llu %llu", &sizePages, &rssPages) >= 2) {
                out.ramMB = (static_cast<double>(rssPages) * m_pageSize) / (1024.0 * 1024.0);
            }
        }

        double gpu = m_nvml.sample(m_pid);
        if (gpu < 0.0) {
            gpu = sampleDrmFdinfo(wallDeltaSec);
        }
        if (gpu < 0.0) {
            gpu = sampleDrmSysfsBusy();
        }
        out.gpuPercent = gpu;
        return out;
    }

private:
    double sampleDrmFdinfo(double wallDeltaSec) {
        DIR *dir = opendir("/proc/self/fdinfo");
        if (!dir)
            return -1.0;

        bool foundDrm = false;
        std::unordered_map<uint64_t, uint64_t> clientRenderNs;
        char path[256];
        char buf[4096];

        while (struct dirent *ent = readdir(dir)) {
            if (ent->d_name[0] == '.')
                continue;
            std::snprintf(path, sizeof(path), "/proc/self/fdinfo/%s", ent->d_name);
            if (!readFileSmall(path, buf, sizeof(buf)))
                continue;
            if (!std::strstr(buf, "drm-driver:"))
                continue;

            foundDrm = true;
            uint64_t clientId = 0;
            uint64_t renderNs = 0;
            bool hasClient = false;

            const char *line = buf;
            while (line && *line) {
                const char *nl = std::strchr(line, '\n');
                const size_t len = nl ? static_cast<size_t>(nl - line) : std::strlen(line);
                if (len > 14 && std::strncmp(line, "drm-client-id:", 14) == 0) {
                    clientId = std::strtoull(line + 14, nullptr, 10);
                    hasClient = true;
                } else if (len > 15 &&
                           (std::strncmp(line, "drm-engine-gfx:", 15) == 0 ||
                            std::strncmp(line, "drm-engine-render:", 18) == 0 ||
                            std::strncmp(line, "drm-engine-3d:", 14) == 0)) {
                    const char *colon = std::strchr(line, ':');
                    if (colon) {
                        renderNs = std::max(renderNs, static_cast<uint64_t>(std::strtoull(colon + 1, nullptr, 10)));
                    }
                }
                line = nl ? (nl + 1) : nullptr;
            }
            if (hasClient) {
                auto it = clientRenderNs.find(clientId);
                if (it == clientRenderNs.end() || renderNs > it->second) {
                    clientRenderNs[clientId] = renderNs;
                }
            }
        }
        closedir(dir);

        if (!foundDrm)
            return -1.0;

        uint64_t totalNs = 0;
        for (const auto &kv : clientRenderNs) {
            totalNs += kv.second;
        }
        double pct = 0.0;
        if (m_hasPrevDrmNs && wallDeltaSec > 0.05 && totalNs >= m_prevDrmNs) {
            const double deltaNs = static_cast<double>(totalNs - m_prevDrmNs);
            pct = std::clamp((deltaNs / (wallDeltaSec * 1e9)) * 100.0, 0.0, 100.0);
        }
        m_prevDrmNs = totalNs;
        m_hasPrevDrmNs = true;
        return pct;
    }

    double sampleDrmSysfsBusy() {
        for (int card = 0; card < 8; ++card) {
            char path[128];
            char buf[64];
            std::snprintf(path, sizeof(path),
                          "/sys/class/drm/card%d/device/gpu_busy_percent", card);
            if (readFileSmall(path, buf, sizeof(buf))) {
                const int pct = std::atoi(buf);
                return std::clamp(static_cast<double>(pct), 0.0, 100.0);
            }
        }
        return -1.0;
    }

    unsigned int m_pid = 0;
    double m_clkTck = 100.0;
    double m_pageSize = 4096.0;
    uint64_t m_prevCpuTicks = 0;
    bool m_hasPrevCpu = false;
    uint64_t m_prevDrmNs = 0;
    bool m_hasPrevDrmNs = false;
    NvmlProcSampler m_nvml;
};

#else

class PlatformSampler {
public:
    ProcessResourceStats sample(double) { return {}; }
};

#endif

} // namespace

ProcessResourceMonitor::ProcessResourceMonitor() {
    m_thread = std::thread(&ProcessResourceMonitor::sampleLoop, this);
}

ProcessResourceMonitor::~ProcessResourceMonitor() {
    stop();
}

void ProcessResourceMonitor::stop() {
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        if (m_stop && !m_thread.joinable())
            return;
        m_stop = true;
    }
    m_cv.notify_all();
    if (m_thread.joinable()) {
        m_thread.join();
    }
}

ProcessResourceStats ProcessResourceMonitor::latest() const {
    std::lock_guard<std::mutex> lk(m_mutex);
    return m_latest;
}

void ProcessResourceMonitor::sampleLoop() {
    PlatformSampler sampler;
    auto prevTime = std::chrono::steady_clock::now();
    {
        const ProcessResourceStats initial = sampler.sample(0.0);
        std::lock_guard<std::mutex> lk(m_mutex);
        m_latest = initial;
    }

    std::unique_lock<std::mutex> lk(m_mutex);
    while (!m_stop) {
        m_cv.wait_for(lk, std::chrono::milliseconds(1000), [this]() { return m_stop; });
        if (m_stop)
            break;
        lk.unlock();

        const auto now = std::chrono::steady_clock::now();
        const double wallDeltaSec = std::chrono::duration<double>(now - prevTime).count();
        prevTime = now;
        const ProcessResourceStats next = sampler.sample(wallDeltaSec);

        lk.lock();
        m_latest = next;
    }
}
