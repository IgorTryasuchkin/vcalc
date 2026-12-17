// Модульные тесты проекта vcalc (C++17, стандартная библиотека)
// Сборка и запуск: make test
// Тестируются модули: Calculator, sha256, Authenticator, ClientBase,
// DataSerializer, Logger, UserInterface.
// Сетевые модули (NetworkServer, SessionHandler) и main.cpp модульными тестами
// не покрываются: им требуются сокеты и клиент.
#include <algorithm>
#include <cassert>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <iostream>
#include <regex>
#include <sstream>
#include <stdexcept>
#include <utility>
#include <string>
#include <vector>

#include "Authenticator.h"
#include "Calculator.h"
#include "ClientBase.h"
#include "DataSerializer.h"
#include "Logger.h"
#include "UserInterface.h"
#include "sha256.h"

static int g_total = 0, g_passed = 0, g_failed = 0;

// Выполнить один тест; любое исключение, вышедшее из тела теста, считается провалом.
static void run(int id, const char* title, const std::function<bool()>& body) {
    ++g_total;
    std::cout << "T" << id << " RUN   " << title << std::endl;
    bool ok = false;
    try { ok = body(); } catch (const std::exception& e) {
        std::cout << "      исключение: " << e.what() << std::endl;
    } catch (...) {
        std::cout << "      неизвестное исключение" << std::endl;
    }
    if (ok) ++g_passed; else ++g_failed;
    std::cout << "T" << id << (ok ? " PASS" : " FAIL") << std::endl;
}

static std::string tmpPath(const std::string& name) { return "/tmp/vcalc_ut_" + name; }

static void writeFile(const std::string& path, const std::string& content) {
    std::ofstream o(path, std::ios::binary);
    o << content;
}

static std::string readFile(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

static bool contains(const std::string& s, const std::string& sub) {
    return s.find(sub) != std::string::npos;
}

// Вызов UserInterface::parseArgs с подавлением вывода справки/ошибок.
struct Parsed { std::string base, log; int port = 0; };

static bool parseArgs(const std::vector<std::string>& args, Parsed* out) {
    std::vector<const char*> argv;
    argv.push_back("vcalc");
    for (const auto& a : args) argv.push_back(a.c_str());
    std::ostringstream sink;
    auto* oldOut = std::cout.rdbuf(sink.rdbuf());
    auto* oldErr = std::cerr.rdbuf(sink.rdbuf());
    UserInterface ui;
    bool r = ui.parseArgs((int)argv.size(), argv.data());
    std::cout.rdbuf(oldOut);
    std::cerr.rdbuf(oldErr);
    if (out) { out->base = ui.getBaseFile(); out->log = ui.getLogFile(); out->port = ui.getPort(); }
    return r;
}

int main() {
    auto t0 = std::chrono::steady_clock::now();
    std::cout << "=== МОДУЛЬНОЕ ТЕСТИРОВАНИЕ vcalc ===\n" << std::endl;
    std::cout << "\n[Класс Calculator]" << std::endl;
    run(1, "Пустой вектор", []() -> bool {
        Calculator c;
        return c.sumVector({}) == 0;
    });
    run(2, "Базовая сумма", []() -> bool {
        Calculator c;
        return c.sumVector({100, 200, 300, 400}) == 1000;
    });
    run(3, "Насыщение при переполнении вверх", []() -> bool {
        Calculator c;
        return c.sumVector({INT32_MAX, 10}) == INT32_MAX;
    });
    run(4, "Насыщение при переполнении вниз", []() -> bool {
        Calculator c;
        return c.sumVector({INT32_MIN, -10}) == INT32_MIN;
    });
    run(5, "Промежуточная сумма вне int32 (64-битный аккумулятор)", []() -> bool {
        Calculator c;
        return c.sumVector({INT32_MAX, INT32_MAX, INT32_MIN, INT32_MIN}) == -2;
    });
    std::cout << "\n[Модуль sha256]" << std::endl;
    run(6, "Хеш пустой строки", []() -> bool {
        return sha256Hex("") == "E3B0C44298FC1C149AFBF4C8996FB92427AE41E4649B934CA495991B7852B855";
    });
    run(7, "Эталонный вектор NIST «abc»", []() -> bool {
        return sha256Hex("abc") == "BA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9CB410FF61F20015AD";
    });
    std::cout << "\n[Класс Authenticator]" << std::endl;
    run(8, "formatSalt16: нулевая соль", []() -> bool {
        Authenticator a;
        return a.formatSalt16(0) == "0000000000000000";
    });
    run(9, "formatSalt16: дополнение нулями слева", []() -> bool {
        Authenticator a;
        return a.formatSalt16(0xABCDEFULL) == "0000000000ABCDEF";
    });
    run(10, "hashPassword: эталонное значение SHA-256(salt + password)", []() -> bool {
        Authenticator a;
        return a.hashPassword("A1B2C3D4E5F60789", "TestPass123") == "C7821BB369C931FB97EE4B47173160AF4B8BEB6956139705C6059D07E67F096E";
    });
    run(11, "verifyHash: верный пароль", []() -> bool {
        Authenticator a;
        std::string h = a.hashPassword("A1B2C3D4E5F60789", "TestPass123");
        return a.verifyHash("TestPass123", "A1B2C3D4E5F60789", h);
    });
    run(12, "verifyHash: неверный пароль", []() -> bool {
        Authenticator a;
        std::string h = a.hashPassword("A1B2C3D4E5F60789", "TestPass123");
        return !a.verifyHash("Wrong", "A1B2C3D4E5F60789", h);
    });
    std::cout << "\n[Класс ClientBase]" << std::endl;
    run(13, "Загрузка одного пользователя", []() -> bool {
        std::string p = tmpPath("b1.conf");
        writeFile(p, "user1:pass1\n");
        ClientBase b;
        b.load(p);
        return b.checkLogin("user1") && b.getPasswordByLogin("user1") == "pass1" && b.size() == 1;
    });
    run(14, "Несуществующий файл базы", []() -> bool {
        ClientBase b;
        try { b.load("/nonexistent_dir/no.conf"); } catch (const std::runtime_error&) { return true; }
        return false;
    });
    run(15, "Окончания строк CRLF", []() -> bool {
        std::string p = tmpPath("b6.conf");
        writeFile(p, "u1:p1\r\nu2:p2\r\n");
        ClientBase b;
        b.load(p);
        return b.getPasswordByLogin("u1") == "p1" && b.getPasswordByLogin("u2") == "p2";
    });
    run(16, "Строка без разделителя", []() -> bool {
        std::string p = tmpPath("b8.conf");
        writeFile(p, "justtext\n");
        ClientBase b;
        try { b.load(p); } catch (const std::runtime_error&) { return true; }
        return false;
    });
    std::cout << "\n[Класс DataSerializer]" << std::endl;
    run(17, "serializeU32: размер и обратное преобразование", []() -> bool {
        auto b = DataSerializer::serializeU32(0x12345678u);
        return b.size() == 4 && DataSerializer::deserializeU32(b) == 0x12345678u;
    });
    run(18, "deserializeVector: 12 байт", []() -> bool {
        std::vector<int32_t> src{1, -2, 3};
        std::vector<uint8_t> raw(12);
        std::memcpy(raw.data(), src.data(), 12);
        return DataSerializer::deserializeVector(raw) == src;
    });
    run(19, "serializeResults: непустой вектор", []() -> bool {
        auto b = DataSerializer::serializeResults({1, 2, 3});
        if (b.size() != 16) return false;
        if (DataSerializer::deserializeU32(b) != 3u) return false;
        std::vector<uint8_t> tail(b.begin() + 4, b.end());
        return DataSerializer::deserializeVector(tail) == std::vector<int32_t>({1, 2, 3});
    });
    std::cout << "\n[Класс Logger]" << std::endl;
    run(20, "Запись критического сообщения", []() -> bool {
        std::string p = tmpPath("l1.log");
        std::remove(p.c_str());
        { Logger l(p); l.logCritical("msg1"); }
        std::string s = readFile(p);
        return contains(s, "[CRITICAL]") && contains(s, "msg1");
    });
    run(21, "Запись некритического сообщения", []() -> bool {
        std::string p = tmpPath("l2.log");
        std::remove(p.c_str());
        { Logger l(p); l.logNonCritical("msg2"); }
        std::string s = readFile(p);
        return contains(s, "[NONCRITICAL]") && contains(s, "msg2") && !contains(s, "[CRITICAL]");
    });
    run(22, "Недоступный файл журнала", []() -> bool {
        try { Logger l("/nonexistent_dir/x.log"); } catch (const std::runtime_error&) { return true; }
        return false;
    });
    std::cout << "\n[Класс UserInterface]" << std::endl;
    run(23, "UserInterface: пользовательские значения после разбора", []() -> bool {
        Parsed c;
        bool ok = parseArgs({"-b", "b.conf", "-l", "l.log", "-p", "4000"}, &c);
        return ok && c.base == "b.conf" && c.log == "l.log" && c.port == 4000;
    });
    run(24, "Короткий флаг справки", []() -> bool {
        return !parseArgs({"-h"}, nullptr);
    });
    run(25, "Порт 0 вне диапазона", []() -> bool {
        return !parseArgs({"-p", "0"}, nullptr);
    });

    auto t1 = std::chrono::steady_clock::now();
    double sec = std::chrono::duration<double>(t1 - t0).count();

    // очистка временных файлов
    for (const char* n : {"b1.conf","b2.conf","b3.conf","b4.conf","b5.conf","b6.conf","b7.conf","b8.conf",
                          "b9.conf","b10.conf","b11.conf","b12a.conf","b12b.conf","b13.conf","b14.conf",
                          "l1.log","l2.log","l3.log","l4.log","l5.log","l6.log","l7.log","l8.log","l10.log"})
        std::remove(tmpPath(n).c_str());

    std::printf("\n========================================\n");
    std::printf("РЕЗУЛЬТАТЫ ТЕСТИРОВАНИЯ\n");
    std::printf("========================================\n");
    std::printf("Количество выполненных тестов: %d\n", g_total);
    std::printf("Успешно пройдено:              %d\n", g_passed);
    std::printf("Завершено с ошибкой:           %d\n", g_failed);
    std::printf("Затраченное время:             %.3f сек\n", sec);
    std::printf("========================================\n");
    return g_failed == 0 ? 0 : 1;
}
