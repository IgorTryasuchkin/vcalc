#pragma once
#include <map>
#include <string>

/// \brief Класс для управления базой данных клиентов.
/// \details База хранится в текстовом файле, по одной записи login:password на строку.
class ClientBase {
public:

    /// \brief Загружает базу клиентов из файла.
    /// \param fileName путь к файлу в формате login:password.
    /// \throws std::runtime_error если файл не открыт или строка некорректна.
    void load(const std::string& fileName);

    /// \brief Проверяет, есть ли логин в базе.
    /// \param login логин клиента.
    /// \return true, если логин найден (регистр учитывается).
    bool checkLogin(const std::string& login) const;

    /// \brief Возвращает пароль, связанный с логином.
    /// \return пароль или пустая строка, если логин не найден.
    std::string getPasswordByLogin(const std::string& login) const;
    /// \brief Количество клиентов в базе.
    std::size_t size() const { return data_.size(); }

private:
    /// \brief Соответствие логин -> пароль.
    std::map<std::string, std::string> data_;
};
