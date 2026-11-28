#pragma once
#include <string>
#include <fstream>
#include <mutex>
#include <chrono>
#include <iomanip>
#include <iostream>
#include <ctime>
#include <sstream>

enum class LogLevel { ERROR, WARN, INFO, DEBUG };

// Глобальный уровень логирования. Сообщения с уровнем ниже (более подробным),
// чем указанный здесь, не выводятся.
constexpr LogLevel LOG_LEVEL = LogLevel::INFO;

// Групповые флаги для DEBUG-логов. Работают как дополнительный фильтр поверх
// LOG_LEVEL: даже при LOG_LEVEL == DEBUG сообщение выведется только если
// соответствующий флаг выставлен в true. Позволяет точечно включать нужный
// поток отладки, не засоряя лог остальными.

// Пошаговый трейс обработки каждого кадра через конвейер
// (capture → encoder → sender). Очень шумный — по строке на каждый шаг,
// ~150 строк/сек при 30 fps. Включать только для трассировки конкретного кадра.
constexpr bool ENABLE_DEBUG_LOG_PIPELINE_FRAMES = false;

// Диагностика поведения при плохой сети: размеры кадров, признак keyframe,
// потери, таймауты сборки, результат декодирования. Помогает понять, почему
// при потерях клиент не может восстановиться.
constexpr bool ENABLE_DEBUG_LOG_KEYFRAME_CONGESTION = false;

// Периодические агрегаты (fps камеры, среднее время кодирования, отсутствие
// отчётов статистики). Одна строка на компонент раз в 2 секунды.
constexpr bool ENABLE_DEBUG_LOG_PERIODIC_STATS = false;

// расширенная информация о записи видео в файл
constexpr bool ENABLE_DEBUG_LOG_RECORDER = false;

std::string to_timestamp_ms(std::chrono::system_clock::time_point tp);


class Logger {
public:
    static Logger& instance() {
        static Logger inst;
        return inst;
    }

    void setLevel(LogLevel level) { level_ = level; }
    void setFile(const std::string& filename) {
        std::lock_guard<std::mutex> lock(mtx_);
        if (file_.is_open()) file_.close();
        file_.open(filename, std::ios::app);
    }

    void log(LogLevel level, const std::string& msg) {
        if (level > level_) return;
        std::lock_guard<std::mutex> lock(mtx_);
        auto now = std::chrono::system_clock::now();
        std::string levelStr;
        switch (level) {
            case LogLevel::ERROR: levelStr = "ERROR"; break;
            case LogLevel::WARN:  levelStr = "WARN"; break;
            case LogLevel::INFO:  levelStr = "INFO"; break;
            case LogLevel::DEBUG: levelStr = "DEBUG"; break;
        }
        
        std::string line = to_timestamp_ms(now);
        line = "[" + line + "] [" + levelStr + "] " + msg;
        if (file_.is_open()) file_ << line << std::endl;
        std::cout << line << std::endl;
    }

    ~Logger() { if (file_.is_open()) file_.close(); }

private:
    Logger() : level_(LOG_LEVEL) {}
    LogLevel level_;
    std::mutex mtx_;
    std::ofstream file_;
};

#define LOG_ERROR(msg) Logger::instance().log(LogLevel::ERROR, msg)
#define LOG_WARN(msg)  Logger::instance().log(LogLevel::WARN, msg)
#define LOG_INFO(msg)  Logger::instance().log(LogLevel::INFO, msg)
#define LOG_DEBUG(msg) Logger::instance().log(LogLevel::DEBUG, msg)
