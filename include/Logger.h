#pragma once

#include <string>
#include <vector>
#include <fstream>
#include <mutex>

enum class LogLevel {
    DEBUG,
    INFO,
    WARN,
    ERROR
};

class Logger {
public:
    static Logger& Instance();

    void SetLevel(LogLevel level);
    void SetOutputFile(const std::string& filepath);

    void Debug(const std::string& msg);
    void Info(const std::string& msg);
    void Warn(const std::string& msg);
    void Error(const std::string& msg);

    std::string LevelToString(LogLevel level);
    std::string GetTimestamp();
    const std::vector<std::string>& GetLogs() const;

private:
    Logger();
    ~Logger();
    Logger(const Logger&) = delete;
    Logger& operator=(const Logger&) = delete;

    void Log(LogLevel level, const std::string& msg);
    std::string m_outputFile;
    LogLevel m_level = LogLevel::INFO;
    std::vector<std::string> m_logs;
    std::ofstream m_fileStream;
    std::mutex m_mutex;
};
