#pragma once

/// \brief Класс TCP-сервера, принимающего подключения клиентов.
/// \details Сокет слушает все интерфейсы (INADDR_ANY) на заданном порту.
class NetworkServer {
public:
    /// \brief Создаёт сервер для заданного порта.
    /// \param port номер порта (1–65535).
    explicit NetworkServer(int port) : port_(port) {}
    ~NetworkServer() { close(); }
    NetworkServer(const NetworkServer&) = delete;
    NetworkServer& operator=(const NetworkServer&) = delete;

    /// \brief Создаёт сокет, привязывает его к порту и начинает слушать.
    /// \throws std::runtime_error при ошибке socket/bind/listen.
    void start();

    /// \brief Принимает очередное подключение.
    /// \return дескриптор клиентского сокета или -1 при ошибке.
    int acceptClient();
    /// \brief Закрывает серверный сокет.
    void close();

private:
    /// \brief Номер порта.
    int port_;
    /// \brief Дескриптор серверного сокета (-1, если закрыт).
    int serverSocket_ = -1;
};
