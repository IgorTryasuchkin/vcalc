#pragma once
#include <string>

/// \brief Вычисляет SHA-256 строки.
/// \param data входная строка.
/// \return хеш в виде 64 hex-символов в верхнем регистре.
std::string sha256Hex(const std::string& data);
