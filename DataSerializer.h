#pragma once
#include <cstdint>
#include <vector>

/// \brief Класс преобразования данных между байтами и целыми числами (little-endian).
/// \details Формат пакетов описан в SessionHandler.
class DataSerializer {
public:
    /// \brief Записывает 32-битное беззнаковое число в 4 байта.
    static std::vector<uint8_t> serializeU32(uint32_t v);
    /// \brief Читает 32-битное беззнаковое число из первых 4 байт.
    /// \return 0, если байт меньше 4.
    static uint32_t deserializeU32(const std::vector<uint8_t>& bytes);

    /// \brief Читает вектор int32 из байтов.
    /// \details Неполный хвост (байты, не кратные 4) отбрасывается.
    static std::vector<int32_t> deserializeVector(const std::vector<uint8_t>& bytes);

    /// \brief Записывает int32 в 4 байта.
    static std::vector<uint8_t> serializeInt32(int32_t v);
    /// \brief Формирует пакет результатов: счётчик u32 и значения int32.
    static std::vector<uint8_t> serializeResults(const std::vector<int32_t>& results);
};
