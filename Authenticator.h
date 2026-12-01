#pragma once
#include <cstdint>
#include <string>

/// \brief Класс аутентификации клиентов по схеме «соль + SHA-256».
/// \details Сервер выдаёт соль из 16 hex-символов; клиент отвечает SHA-256(соль + пароль).
class Authenticator {
public:

    /// \brief Генерирует случайную 64-битную соль.
    /// \return случайное значение (std::random_device).
    uint64_t generateSalt64();

    /// \brief Форматирует соль как 16 hex-символов в верхнем регистре.
    /// \param salt 64-битное значение соли.
    /// \return строка длиной 16.
    std::string formatSalt16(uint64_t salt) const;

    /// \brief Вычисляет SHA-256(соль + пароль).
    /// \return хеш в виде 64 hex-символов в верхнем регистре.
    std::string hashPassword(const std::string& salt, const std::string& password) const;

    /// \brief Проверяет хеш, присланный клиентом.
    /// \param password пароль из базы клиентов.
    /// \param salt соль, выданная сервером.
    /// \param clientHash хеш клиента (регистр не важен).
    /// \return true, если хеш совпадает.
    bool verifyHash(const std::string& password, const std::string& salt,
                    const std::string& clientHash) const;
};
