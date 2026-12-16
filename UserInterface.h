#pragma once
#include <string>
#include <boost/program_options.hpp>

namespace po = boost::program_options;

/// \brief Класс разбора параметров командной строки.
/// \details Поддерживаются ключи -h/--help, -b/--base, -l/--log, -p/--port (библиотека Boost.Program_options).
/// Разобранные параметры запуска хранятся в самом классе и доступны через методы getBaseFile(), getLogFile() и getPort().
class UserInterface {
public:
    /// \brief Описывает допустимые параметры и значения по умолчанию.
    UserInterface();

    /// \brief Разбирает аргументы командной строки.
    /// \return true, если сервер можно запускать; false для справки и ошибок.
    bool parseArgs(int argc, const char** argv);

    /// \brief Путь к базе клиентов (по умолчанию /etc/vcalc.conf).
    std::string getBaseFile() const { return baseFile_; }
    /// \brief Путь к файлу журнала (по умолчанию /var/log/vcalc.log).
    std::string getLogFile() const { return logFile_; }
    /// \brief Номер TCP-порта (по умолчанию 33333).
    int getPort() const { return port_; }

private:
    /// \brief Описание параметров (для справки).
    po::options_description desc_;
    /// \brief Значения разобранных параметров.
    po::variables_map vm_;
    /// \brief Путь к базе клиентов.
    std::string baseFile_ = "/etc/vcalc.conf";
    /// \brief Путь к файлу журнала.
    std::string logFile_ = "/var/log/vcalc.log";
    /// \brief Номер TCP-порта.
    int port_ = 33333;
};
