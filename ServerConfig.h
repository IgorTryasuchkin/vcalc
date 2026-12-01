#pragma once
#include <string>

/// \brief Класс параметров запуска сервера.
class ServerConfig {
public:
    /// \brief Создаёт набор параметров.
    /// \param baseFile путь к базе клиентов.
    /// \param logFile путь к журналу.
    /// \param port номер TCP-порта.
    ServerConfig(std::string baseFile = "/etc/vcalc.conf",
                 std::string logFile = "/var/log/vcalc.log",
                 int port = 33333)
        : baseFile_(std::move(baseFile)), logFile_(std::move(logFile)), port_(port) {}

    /// \brief Путь к базе клиентов.
    std::string getBaseFile() const { return baseFile_; }
    /// \brief Путь к журналу.
    std::string getLogFile() const { return logFile_; }
    /// \brief Номер порта.
    int getPort() const { return port_; }

private:
    std::string baseFile_;
    std::string logFile_;
    int port_;
};
