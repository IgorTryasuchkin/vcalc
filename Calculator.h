#pragma once
#include <cstdint>
#include <vector>

/// \brief Класс вычисления суммы векторов целых чисел с насыщением.
class Calculator {
public:

    /// \brief Считает сумму элементов вектора.
    /// \details Промежуточная сумма накапливается в 64 битах, итог ограничивается диапазоном int32.
    /// \param data вектор значений int32.
    /// \return сумма, ограниченная INT32_MIN..INT32_MAX.
    int32_t sumVector(const std::vector<int32_t>& data) const;

    /// \brief Ограничивает 64-битное значение диапазоном int32 (насыщение).
    /// \param sum значение, которое может выйти за пределы int32.
    /// \return sum, если он в диапазоне, иначе ближайшая граница INT32_MIN или INT32_MAX.
    int32_t checkOverflow(int64_t sum) const;
};
