#pragma once
#include <string>
#include <fstream>
#include <stdexcept>

/// \brief Уровень важности записи журнала.
enum class LogLevel { NONCRITICAL, CRITICAL };

/// \brief Класс для ведения журнала событий.
/// \details Записи дописываются в конец файла в формате «ГГГГ-ММ-ДД чч:мм:сс [УРОВЕНЬ] текст».
class Logger {
public:

    /// \brief Открывает файл журнала на дозапись.
    /// \throws std::runtime_error если файл нельзя открыть.
    explicit Logger(const std::string& logFile);

    /// \brief Записывает сообщение с заданным уровнем.
    void log(LogLevel level, const std::string& msg);
    /// \brief Записывает критическое сообщение.
    void logCritical(const std::string& msg) { log(LogLevel::CRITICAL, msg); }
    /// \brief Записывает некритическое сообщение.
    void logNonCritical(const std::string& msg) { log(LogLevel::NONCRITICAL, msg); }

private:
    /// \brief Путь к файлу журнала.
    std::string logFile_;
    /// \brief Выходной поток журнала.
    std::ofstream out_;
};
