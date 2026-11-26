#include "Logger.h"
#include <iostream>
#include <chrono>
#include <iomanip>
#include <sstream>
#include <mutex>

Logger& Logger::Instance() {
    static Logger instance;
    return instance;
}

Logger::Logger() = default;

Logger::~Logger() {
    if (m_fileStream.is_open()) {
        m_fileStream.close();
    }
}

void Logger::SetLevel(LogLevel level) {
    m_level = level;
}

void Logger::SetOutputFile(const std::string& filepath) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_fileStream.is_open()) {
        m_fileStream.close();
    }
    m_outputFile = filepath;
    m_fileStream.open(filepath, std::ios::app);
}

void Logger::Debug(const std::string& msg) { Log(LogLevel::DEBUG, msg); }
void Logger::Info(const std::string& msg) { Log(LogLevel::INFO, msg); }
void Logger::Warn(const std::string& msg) { Log(LogLevel::WARN, msg); }
void Logger::Error(const std::string& msg) { Log(LogLevel::ERROR, msg); }

void Logger::Log(LogLevel level, const std::string& msg) {
    if (level < m_level) return;

    std::lock_guard<std::mutex> lock(m_mutex);

    std::ostringstream oss;
    oss << "[" << GetTimestamp() << "] "
        << "[" << LevelToString(level) << "] "
        << msg;

    std::string logEntry = oss.str();
    m_logs.push_back(logEntry);

    std::cout << logEntry << std::endl;

    if (m_fileStream.is_open()) {
        m_fileStream << logEntry << std::endl;
        m_fileStream.flush();
    }
}

std::string Logger::LevelToString(LogLevel level) {
    switch (level) {
        case LogLevel::DEBUG: return "DEBUG";
        case LogLevel::INFO:  return "INFO ";
        case LogLevel::WARN:  return "WARN ";
        case LogLevel::ERROR: return "ERROR";
    }
    return "UNKNOWN";
}

std::string Logger::GetTimestamp() {
    auto now = std::chrono::system_clock::now();
    auto time_t = std::chrono::system_clock::to_time_t(now);
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        now.time_since_epoch()) % 1000;

    std::ostringstream oss;
    oss << std::put_time(std::localtime(&time_t), "%Y-%m-%d %H:%M:%S");
    oss << "." << std::setfill('0') << std::setw(3) << ms.count();
    return oss.str();
}

const std::vector<std::string>& Logger::GetLogs() const {
    return m_logs;
}
