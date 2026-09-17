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
    Logger() : level_(LogLevel::INFO) {}
    LogLevel level_;
    std::mutex mtx_;
    std::ofstream file_;
};

#define LOG_ERROR(msg) Logger::instance().log(LogLevel::ERROR, msg)
#define LOG_WARN(msg)  Logger::instance().log(LogLevel::WARN, msg)
#define LOG_INFO(msg)  Logger::instance().log(LogLevel::INFO, msg)
#define LOG_DEBUG(msg) Logger::instance().log(LogLevel::DEBUG, msg)