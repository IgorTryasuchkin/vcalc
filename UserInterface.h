#pragma once
#include "ServerConfig.h"
#include <boost/program_options.hpp>

namespace po = boost::program_options;

/// \brief Класс разбора параметров командной строки.
/// \details Поддерживаются ключи -h/--help, -b/--base, -l/--log, -p/--port (библиотека Boost.Program_options).
class UserInterface {
public:
    /// \brief Описывает допустимые параметры и значения по умолчанию.
    UserInterface();

    /// \brief Разбирает аргументы командной строки.
    /// \return true, если сервер можно запускать; false для справки и ошибок.
    bool parseArgs(int argc, const char** argv);
    /// \brief Возвращает параметры запуска, полученные из командной строки.
    ServerConfig getConfig() const { return config_; }

private:
    /// \brief Описание параметров (для справки).
    po::options_description desc_;
    /// \brief Значения разобранных параметров.
    po::variables_map vm_;
    /// \brief Итоговые параметры запуска.
    ServerConfig config_;
};
