// Функциональные тесты сервера vcalc.
//
// Запускают настоящий бинарник ./vcalc и общаются с ним по TCP
// в соответствии с протоколом из SessionHandler.cpp:
//
//   аутентификация (challenge): клиент -> логин (текст)
//                               сервер -> соль (16 hex) или ERR
//                               клиент -> SHA-256(соль + пароль), 64 hex-символа
//                               сервер -> OK или ERR
//   аутентификация (одно сообщение): логин + соль(16) + хеш(64) -> OK / ERR
//   вычисления: клиент -> u32 count; для каждого вектора u32 size + size * int32
//               сервер -> int32 суммы на каждый вектор (little-endian)
//
// Сборка и запуск из каталога проекта:  make functional

#include "sha256.h"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {

const char* BIN = "./vcalc";
const char* CLIENTS = "clients.conf";
const char* WORK = "/tmp/vcalc_ft";
const std::string LOGIN = "user";
const std::string PASSWORD = "P@ssW0rd";
const int32_t INT32_MAX_V = 2147483647;
const int32_t INT32_MIN_V = -2147483647 - 1;
const uint32_t MAX_VECTOR_SIZE = 1u << 26;

int g_port = 34100;
int nextPort() { return ++g_port; }

struct Result {
    std::string id, name, actual;
    bool passed;
};
std::vector<Result> g_results;

void record(const std::string& id, const std::string& name, bool passed, const std::string& actual) {
    g_results.push_back({id, name, actual, passed});
    std::cout << id << (passed ? " PASS  " : " FAIL  ") << name << "  -> " << actual << std::endl;
}

std::string workPath(const std::string& name) { return std::string(WORK) + "/" + name; }

std::string readFile(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

size_t countLines(const std::string& s) {
    size_t n = 0;
    for (char c : s) if (c == '\n') ++n;
    return n;
}

bool contains(const std::string& hay, const std::string& needle) {
    return hay.find(needle) != std::string::npos;
}

std::string toLower(std::string s) {
    for (auto& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

bool isHexUpper16(const std::string& s) {
    if (s.size() != 16) return false;
    for (char c : s) if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'F'))) return false;
    return true;
}

// ------------------------------------------------------------ процессы

pid_t spawnServer(const std::vector<std::string>& args, const std::string& outFile, const std::string& errFile) {
    pid_t pid = fork();
    if (pid == 0) {
        int fo = open(outFile.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
        int fe = open(errFile.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
        dup2(fo, 1);
        dup2(fe, 2);
        close(fo);
        close(fe);
        std::vector<char*> argv;
        argv.push_back(const_cast<char*>(BIN));
        for (const auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
        argv.push_back(nullptr);
        execv(BIN, argv.data());
        _exit(127);
    }
    return pid;
}

// Код возврата процесса, -1 если он не завершился за timeoutSec.
int waitExit(pid_t pid, int timeoutSec) {
    for (int i = 0; i < timeoutSec * 10; ++i) {
        int st = 0;
        pid_t r = waitpid(pid, &st, WNOHANG);
        if (r == pid) return WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    return -1;
}

void killServer(pid_t pid) {
    kill(pid, SIGTERM);
    if (waitExit(pid, 5) == -1) {
        kill(pid, SIGKILL);
        waitpid(pid, nullptr, 0);
    }
}

struct RunOut {
    int code;
    std::string out, err;
};

// Запуск vcalc с аргументами до завершения (для ошибок запуска и справки).
RunOut runToExit(const std::vector<std::string>& args) {
    std::string o = workPath("run_out.txt"), e = workPath("run_err.txt");
    pid_t p = spawnServer(args, o, e);
    int code = waitExit(p, 10);
    if (code == -1) {
        killServer(p);
        code = -2;
    }
    return {code, readFile(o), readFile(e)};
}

// Управляемый сервер: запускается в конструкторе, гасится в деструкторе.
class Srv {
public:
    Srv(int port, const std::string& logName, bool keepLog = false) : port_(port), log_(workPath(logName)) {
        if (!keepLog) std::remove(log_.c_str());
        pid_ = spawnServer({"-b", CLIENTS, "-l", log_, "-p", std::to_string(port)},
                           workPath(logName + ".out"), workPath(logName + ".err"));
        waitReady();
    }
    ~Srv() { stop(); }
    void stop() {
        if (pid_ > 0) killServer(pid_);
        pid_ = -1;
    }
    int port() const { return port_; }
    const std::string& log() const { return log_; }
    pid_t pid() const { return pid_; }

private:
    void waitReady() {
        for (int i = 0; i < 60; ++i) {
            int fd = connectRaw();
            if (fd >= 0) {
                close(fd);
                return;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
    }
    int connectRaw() const {
        int fd = socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_port = htons((uint16_t)port_);
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (connect(fd, (sockaddr*)&a, sizeof(a)) < 0) {
            close(fd);
            return -1;
        }
        return fd;
    }
    int port_;
    std::string log_;
    pid_t pid_ = -1;
};

// ------------------------------------------------------------ сеть

void setRecvTimeout(int fd, int sec);

int connectTo(int port) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t)port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(fd, (sockaddr*)&a, sizeof(a)) < 0) {
        close(fd);
        return -1;
    }
    setRecvTimeout(fd, 5);
    return fd;
}

void setRecvTimeout(int fd, int sec) {
    timeval tv{sec, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
}

bool sendAll(int fd, const std::string& d) {
    size_t off = 0;
    while (off < d.size()) {
        ssize_t n = send(fd, d.data() + off, d.size() - off, MSG_NOSIGNAL);
        if (n <= 0) return false;
        off += (size_t)n;
    }
    return true;
}

// До n байт. Пустая строка означает закрытие (timedOut=false) или таймаут (timedOut=true).
std::string recvSome(int fd, size_t n, bool* timedOut = nullptr) {
    std::string buf(n, '\0');
    ssize_t r;
    do {
        r = recv(fd, &buf[0], n, 0);
    } while (r < 0 && errno == EINTR);
    if (timedOut) *timedOut = (r < 0 && (errno == EAGAIN || errno == EWOULDBLOCK));
    if (r <= 0) return "";
    buf.resize((size_t)r);
    return buf;
}

std::string recvExact(int fd, size_t n) {
    std::string buf;
    while (buf.size() < n) {
        std::string chunk = recvSome(fd, n - buf.size());
        if (chunk.empty()) break;
        buf += chunk;
    }
    return buf;
}

void putU32(std::string& s, uint32_t v) {
    for (int i = 0; i < 4; ++i) s.push_back((char)((v >> (8 * i)) & 0xFF));
}

uint32_t getU32(const std::string& s) {
    uint32_t v = 0;
    for (int i = 0; i < 4; ++i) v |= (uint32_t)(uint8_t)s[i] << (8 * i);
    return v;
}

// Пакет вычислений: count, затем для каждого вектора size и значения int32.
std::string buildPacket(const std::vector<std::vector<int32_t>>& vecs) {
    std::string d;
    putU32(d, (uint32_t)vecs.size());
    for (const auto& v : vecs) {
        putU32(d, (uint32_t)v.size());
        for (int32_t x : v) putU32(d, (uint32_t)x);
    }
    return d;
}

std::vector<int32_t> readInts(int fd, size_t count) {
    std::vector<int32_t> out;
    for (size_t i = 0; i < count; ++i) {
        std::string raw = recvExact(fd, 4);
        if (raw.size() < 4) break;
        out.push_back((int32_t)getU32(raw));
    }
    return out;
}

// ------------------------------------------------------------ протокол входа

std::string saltedHash(const std::string& salt, const std::string& pw) {
    return sha256Hex(salt + pw);
}

// Полный challenge-вход. Возвращает ответ сервера: "OK", "ERR" или то, что пришло.
std::string challengeLogin(int fd, const std::string& login, const std::string& pw, std::string* saltOut = nullptr) {
    sendAll(fd, login);
    std::string salt = recvExact(fd, 16);
    if (saltOut) *saltOut = salt;
    if (salt.size() < 16) return salt;  // ERR или обрыв: соль не выдана
    sendAll(fd, saltedHash(salt, pw));
    return recvSome(fd, 16);
}

// Соединение, уже прошедшее вход; -1 если вход не удался.
int authedSession(int port) {
    int fd = connectTo(port);
    if (fd < 0) return -1;
    if (challengeLogin(fd, LOGIN, PASSWORD) != "OK") {
        close(fd);
        return -1;
    }
    return fd;
}

// Отправить векторы в сессии и получить ответы.
std::vector<int32_t> compute(int port, const std::vector<std::vector<int32_t>>& vecs) {
    int fd = authedSession(port);
    if (fd < 0) return {};
    sendAll(fd, buildPacket(vecs));
    auto res = readInts(fd, vecs.size());
    close(fd);
    return res;
}

std::string vecStr(const std::vector<int32_t>& v) {
    std::string s = "[";
    for (size_t i = 0; i < v.size(); ++i) s += (i ? ", " : "") + std::to_string(v[i]);
    return s + "]";
}

// ------------------------------------------------------------ запуск и конфигурация

void test_fs01() {
    int port = nextPort();
    Srv s(port, "fs01.log");
    int fd = connectTo(port);
    bool ok = fd >= 0;
    if (fd >= 0) close(fd);
    record("FS01", "Запуск с параметрами и приём подключения", ok,
           ok ? "сервер слушает порт" : "сервер не отвечает");
}

void test_fs02() {
    RunOut r = runToExit({"--help"});
    bool passed = contains(r.out, "show this help") && contains(r.out, "--port") && r.code == 1;
    record("FS02", "Флаг --help выводит справку и не запускает сервер", passed,
           "код возврата " + std::to_string(r.code) + ", справка выведена=" + (passed ? "true" : "false"));
}

void test_fs03() {
    RunOut r = runToExit({});
    bool passed = r.code == 0 && contains(r.out, "Usage: vcalc");
    record("FS03", "Запуск без аргументов выводит справку", passed,
           "код возврата " + std::to_string(r.code));
}

void test_fs04() {
    std::string log = workPath("x.log");
    RunOut r1 = runToExit({"-p", "0", "-b", CLIENTS, "-l", log});
    RunOut r2 = runToExit({"-p", "65536", "-b", CLIENTS, "-l", log});
    bool passed = r1.code != 0 && r2.code != 0 && contains(r1.err, "range 1-65535") &&
                  contains(r2.err, "range 1-65535");
    record("FS04", "Порт 0 и 65536 отклоняются", passed,
           "коды " + std::to_string(r1.code) + "/" + std::to_string(r2.code) +
           ", сообщение «port must be in range 1-65535»");
}

void test_fs05() {
    int port = nextPort();
    std::string log = workPath("fs05.log");
    std::remove(log.c_str());
    RunOut r = runToExit({"-b", "/nonexistent/clients.conf", "-l", log, "-p", std::to_string(port)});
    std::string text = readFile(log);
    bool passed = r.code == 3 && contains(text, "[CRITICAL]") && contains(text, "Cannot open clients database");
    record("FS05", "Отсутствует файл клиентов: сервер не запускается", passed,
           "код " + std::to_string(r.code) + ", в журнале CRITICAL-запись=" + (passed ? "да" : "нет"));
}

void test_fs06() {
    int port = nextPort();
    Srv first(port, "fs06_first.log");
    std::string log2 = workPath("fs06_second.log");
    std::remove(log2.c_str());
    RunOut r = runToExit({"-b", CLIENTS, "-l", log2, "-p", std::to_string(port)});
    std::string text = readFile(log2);
    bool passed = r.code == 4 && contains(text, "bind: Address already in use");
    record("FS06", "Занятый порт: второй экземпляр завершается с ошибкой", passed,
           "код " + std::to_string(r.code) + ", запись о bind в журнале=" + (passed ? "да" : "нет"));
}

void test_fs07() {
    int port = nextPort();
    RunOut r = runToExit({"-b", CLIENTS, "-l", "/nonexistent_dir/x.log", "-p", std::to_string(port)});
    bool passed = r.code == 2 && contains(r.err, "Cannot open log file");
    record("FS07", "Недоступный файл журнала: сервер не запускается", passed,
           "код " + std::to_string(r.code));
}

void test_fs08() {
    int port = nextPort();
    Srv s(port, "fs08.log");
    pid_t pid = s.pid();
    kill(pid, SIGTERM);
    int code = waitExit(pid, 5);
    bool passed = code == 0;
    std::string actual = code == -1 ? "не завершился за 5 с"
                                    : "завершён за время ожидания, код " + std::to_string(code);
    s.stop();
    record("FS08", "SIGTERM: сервер корректно завершается", passed, actual);
}

// ------------------------------------------------------------ аутентификация

void test_fa01() {
    int port = nextPort();
    Srv s(port, "fa01.log");
    int fd = connectTo(port);
    std::string res = challengeLogin(fd, LOGIN, PASSWORD);
    close(fd);
    record("FA01", "Вход с верным логином и паролем из clients.conf", res == "OK", "ответ " + res);
}

void test_fa02() {
    int port = nextPort();
    Srv s(port, "fa02.log");
    int fd = connectTo(port);
    std::string res = challengeLogin(fd, LOGIN, "WrongPass");
    close(fd);
    s.stop();
    bool logged = contains(readFile(s.log()), "wrong password for login 'user'");
    bool passed = res == "ERR" && logged;
    record("FA02", "Неверный пароль: отказ и запись в журнал", passed, "ответ " + res);
}

void test_fa03() {
    int port = nextPort();
    Srv s(port, "fa03.log");
    int fd = connectTo(port);
    sendAll(fd, "ghost");
    std::string reply = recvExact(fd, 3);
    close(fd);
    s.stop();
    bool logged = contains(readFile(s.log()), "unknown login 'ghost'");
    bool passed = reply == "ERR" && logged;
    record("FA03", "Несуществующий логин: ERR сразу, без выдачи соли", passed, "ответ '" + reply + "'");
}

void test_fa04() {
    int port = nextPort();
    Srv s(port, "fa04.log");
    int fd = connectTo(port);
    sendAll(fd, "USER");
    std::string reply = recvExact(fd, 3);
    close(fd);
    record("FA04", "Логин чувствителен к регистру (USER не совпадает с user)", reply == "ERR",
           "ответ '" + reply + "'");
}

void test_fa05() {
    int port = nextPort();
    Srv s(port, "fa05.log");
    std::string salt = "0123456789ABCDEF";
    int fd = connectTo(port);
    sendAll(fd, LOGIN + salt + saltedHash(salt, PASSWORD));
    std::string reply = recvSome(fd, 16);
    close(fd);
    record("FA05", "Вход одним сообщением (логин + соль + хеш)", reply == "OK", "ответ '" + reply + "'");
}

void test_fa06() {
    int port = nextPort();
    Srv s(port, "fa06.log");
    int fd = connectTo(port);
    sendAll(fd, LOGIN);
    std::string salt = recvExact(fd, 16);
    sendAll(fd, toLower(saltedHash(salt, PASSWORD)));
    std::string reply = recvSome(fd, 16);
    close(fd);
    record("FA06", "Хеш в нижнем регистре принимается", reply == "OK", "ответ '" + reply + "'");
}

void test_fa07() {
    int port = nextPort();
    Srv s(port, "fa07.log");
    int fd = connectTo(port);
    sendAll(fd, LOGIN);
    std::string salt = recvExact(fd, 16);
    std::string other = salt == "FFFFFFFFFFFFFFFF" ? "0000000000000000" : "FFFFFFFFFFFFFFFF";
    sendAll(fd, saltedHash(other, PASSWORD));
    std::string reply = recvSome(fd, 16);
    close(fd);
    record("FA07", "Хеш, посчитанный с чужой солью, отклоняется", reply == "ERR", "ответ '" + reply + "'");
}

void test_fa08() {
    int port = nextPort();
    Srv s(port, "fa08.log");
    std::vector<std::string> salts;
    for (int i = 0; i < 2; ++i) {
        int fd = connectTo(port);
        sendAll(fd, LOGIN);
        salts.push_back(recvExact(fd, 16));
        close(fd);
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    bool ok = isHexUpper16(salts[0]) && isHexUpper16(salts[1]) && salts[0] != salts[1];
    record("FA08", "Соль 16 hex-символов и новая в каждой сессии", ok,
           "соли " + salts[0] + ", " + salts[1]);
}

void test_fa09() {
    int port = nextPort();
    Srv s(port, "fa09.log");
    int a = authedSession(port);            // первый клиент держит сессию
    int b = connectTo(port);
    setRecvTimeout(b, 2);
    sendAll(b, LOGIN);                      // второй клиент уже в очереди
    bool timedOut = false;
    std::string early = recvSome(b, 16, &timedOut);
    close(a);                               // первый уходит
    setRecvTimeout(b, 5);
    std::string later = recvExact(b, 16);
    close(b);
    bool passed = early.empty() && timedOut && later.size() == 16;
    record("FA09", "Клиенты обслуживаются по очереди", passed,
           std::string("пока первый в сессии: ") + (timedOut ? "нет ответа" : "ответ получен") +
           "; после его выхода: соль получена=" + (later.size() == 16 ? "true" : "false"));
}

// ------------------------------------------------------------ вычисления

void test_fc_group() {
    int port = nextPort();
    Srv s(port, "fc.log");

    struct Case { std::string id, name; std::vector<std::vector<int32_t>> vecs; std::vector<int32_t> expected; };
    std::vector<Case> cases = {
        {"FC01", "Сумма обычного вектора", {{100, 200, 300, 400}}, {1000}},
        {"FC02", "Насыщение сверху (INT32_MAX)", {{INT32_MAX_V, 10}}, {INT32_MAX_V}},
        {"FC03", "Насыщение снизу (INT32_MIN)", {{INT32_MIN_V, -10}}, {INT32_MIN_V}},
        {"FC04", "Промежуточная сумма вне int32", {{INT32_MAX_V, INT32_MAX_V, INT32_MIN_V, INT32_MIN_V}}, {-2}},
        {"FC05", "Пустой вектор", {{}}, {0}},
        {"FC06", "Несколько векторов в одном запросе", {{1, 2, 3}, {-5, 5}, {7}}, {6, 0, 7}},
    };
    for (const auto& c : cases) {
        auto got = compute(port, c.vecs);
        record(c.id, c.name, got == c.expected, "ответ " + vecStr(got));
    }

    // FC07: count = 0 -> ответа нет, сессия закрыта
    {
        int fd = authedSession(port);
        sendAll(fd, std::string(4, '\0'));
        bool to = false;
        std::string data = recvSome(fd, 4, &to);
        close(fd);
        record("FC07", "Запрос с count = 0: ответа нет, сессия закрыта", data.empty() && !to,
               std::string("получено ") + (data.empty() ? "ничего" : "данные"));
    }

    // FC08: размер вектора больше MAX_VECTOR_SIZE -> сессия закрыта без ответа
    {
        int fd = authedSession(port);
        std::string d;
        putU32(d, 1);
        putU32(d, MAX_VECTOR_SIZE + 1);
        sendAll(fd, d);
        bool to = false;
        std::string data = recvSome(fd, 4, &to);
        close(fd);
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        record("FC08", "Вектор больше 2^26 элементов: сессия закрыта без ответа", data.empty() && !to,
               std::string("получено ") + (data.empty() ? "ничего" : "данные"));
    }

    // FC09: обрыв пакета -> сервер продолжает работу
    {
        int fd = authedSession(port);
        std::string d;
        putU32(d, 1);
        putU32(d, 3);
        putU32(d, 1);
        putU32(d, 2);
        sendAll(fd, d);
        close(fd);
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        auto after = compute(port, {{1, 2, 3}});
        record("FC09", "Обрыв пакета не останавливает сервер, следующий клиент обслужен",
               after == std::vector<int32_t>{6}, "ответ следующему клиенту " + vecStr(after));
    }
}

void test_fc10() {
    int port = nextPort();
    Srv s(port, "fc10.log");
    int fd = authedSession(port);
    // SessionHandler::RECV_TIMEOUT_SEC = 30; таймаут сокета клиента больше
    setRecvTimeout(fd, 40);
    auto t0 = std::chrono::steady_clock::now();
    bool to = false;
    std::string data = recvSome(fd, 4, &to);
    double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    close(fd);
    bool passed = data.empty() && !to && elapsed >= 25 && elapsed <= 35;
    char buf[64];
    std::snprintf(buf, sizeof(buf), "закрыто через %.1f с", elapsed);
    record("FC10", "Простой сессии более 30 с: сервер закрывает соединение", passed, buf);
}

// ------------------------------------------------------------ журнал

void test_fl_group() {
    int port = nextPort();
    std::string log = workPath("fl.log");
    std::remove(log.c_str());
    {
        Srv s(port, "fl.log", true);
        int fd = authedSession(port);
        sendAll(fd, buildPacket({{1, 2}}));
        readInts(fd, 1);
        close(fd);
        int bad = connectTo(port);
        challengeLogin(bad, LOGIN, "bad");
        close(bad);
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
    }
    std::string text = readFile(log);

    // FL01: каждая строка вида «ГГГГ-ММ-ДД чч:мм:сс [УРОВЕНЬ] текст»
    bool fmtOk = !text.empty();
    std::istringstream in(text);
    std::string line;
    size_t lines = 0;
    while (std::getline(in, line)) {
        if (line.empty()) continue;
        ++lines;
        bool ok = line.size() > 21 && std::isdigit((unsigned char)line[0]) && line[4] == '-' && line[7] == '-' &&
                  line[10] == ' ' && line[13] == ':' && line[16] == ':' && line[19] == ' ' && line[20] == '[';
        ok = ok && (contains(line, "[NONCRITICAL] ") || contains(line, "[CRITICAL] "));
        if (!ok) fmtOk = false;
    }
    record("FL01", "Записи журнала в формате «ГГГГ-ММ-ДД чч:мм:сс [УРОВЕНЬ] текст»", fmtOk,
           "строк: " + std::to_string(lines));

    // FL02: неверный пароль попадает в журнал
    bool hasWrong = contains(text, "wrong password for login 'user'");
    record("FL02", "Журнал фиксирует неверный пароль", hasWrong,
           hasWrong ? "запись найдена" : "нет записи");

    // FL03: дозапись при перезапуске
    std::string before = text;
    {
        Srv s(port, "fl.log", true);
    }
    std::string after = readFile(log);
    bool appended = after.compare(0, before.size(), before) == 0 && after.size() > before.size();
    record("FL03", "Перезапуск сервера не стирает журнал (режим дозаписи)", appended,
           "строк до " + std::to_string(countLines(before)) + ", после " + std::to_string(countLines(after)));
}

void test_fl04() {
    int port = nextPort();
    std::string log = workPath("fl04.log");
    std::remove(log.c_str());
    runToExit({"-b", "/nonexistent/c.conf", "-l", log, "-p", std::to_string(port)});
    bool passed = contains(readFile(log), "[CRITICAL]");
    record("FL04", "Ошибка запуска (нет базы) пишется в журнал как CRITICAL", passed,
           passed ? "CRITICAL-запись найдена" : "нет");
}

} // namespace

int main() {
    mkdir(WORK, 0755);
    if (access(BIN, X_OK) != 0 || access(CLIENTS, R_OK) != 0) {
        std::cerr << "Запускайте из каталога проекта (нужны ./vcalc и clients.conf)\n";
        return 2;
    }
    signal(SIGPIPE, SIG_IGN);

    test_fs01(); test_fs02(); test_fs03(); test_fs04();
    test_fs05(); test_fs06(); test_fs07(); test_fs08();
    test_fa01(); test_fa02(); test_fa03(); test_fa04(); test_fa05();
    test_fa06(); test_fa07(); test_fa08(); test_fa09();
    test_fc_group(); test_fc10();
    test_fl_group(); test_fl04();

    size_t passed = 0;
    for (const auto& r : g_results) passed += r.passed;
    std::cout << "\nИтого: " << passed << " из " << g_results.size() << " пройдено" << std::endl;
    return passed == g_results.size() ? 0 : 1;
}
