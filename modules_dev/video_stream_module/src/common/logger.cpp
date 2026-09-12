#include "common/logger.hpp"

namespace {
    // Потокобезопасный localtime: POSIX vs Windows
    std::tm localtime_safe(std::time_t t) {
        std::tm tm{};
#if defined(_WIN32)
        localtime_s(&tm, &t);
#else
        localtime_r(&t, &tm);
#endif
        return tm;
    }
}

std::string to_timestamp_ms(std::chrono::system_clock::time_point tp) {
    using namespace std::chrono;

    auto ms = duration_cast<milliseconds>(tp.time_since_epoch()) % 1000;

    std::time_t t = system_clock::to_time_t(tp);
    std::tm tm = localtime_safe(t);

    std::ostringstream os;
    os << std::put_time(&tm, "%Y-%m-%d %H:%M:%S")
       << '.' << std::setfill('0') << std::setw(3) << ms.count();
    return os.str();
}
