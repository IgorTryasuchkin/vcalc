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

// FS01: запуск, приём подключения и корректное завершение по SIGTERM.
void test_fs01() {
    int port = nextPort();
    Srv s(port, "fs01.log");
    int fd = connectTo(port);
    bool listening = fd >= 0;
    if (fd >= 0) close(fd);
    pid_t pid = s.pid();
    kill(pid, SIGTERM);
    int code = waitExit(pid, 5);
    s.stop();
    bool passed = listening && code == 0;
    record("FS01", "Запуск, приём подключения и завершение по SIGTERM", passed,
           std::string(listening ? "сервер слушает порт" : "сервер не отвечает") +
           ", код завершения " + std::to_string(code));
}

// FS02: справка по --help и при запуске без аргументов.
void test_fs02() {
    RunOut h = runToExit({"--help"});
    RunOut n = runToExit({});
    bool passed = h.code == 1 && contains(h.out, "show this help") && contains(h.out, "--port") &&
                  n.code == 0 && contains(n.out, "Usage: vcalc");
    record("FS02", "Справка: --help и запуск без аргументов", passed,
           "--help: код " + std::to_string(h.code) + ", без аргументов: код " + std::to_string(n.code));
}

// FS03: порт вне диапазона 1-65535.
void test_fs03() {
    std::string log = workPath("x.log");
    RunOut r1 = runToExit({"-p", "0", "-b", CLIENTS, "-l", log});
    RunOut r2 = runToExit({"-p", "65536", "-b", CLIENTS, "-l", log});
    bool passed = r1.code != 0 && r2.code != 0 && contains(r1.err, "range 1-65535") &&
                  contains(r2.err, "range 1-65535");
    record("FS03", "Порт 0 и 65536 отклоняются", passed,
           "коды " + std::to_string(r1.code) + "/" + std::to_string(r2.code) +
           ", сообщение «port must be in range 1-65535»");
}

// FS04: нет файла клиентов -> код 3 и запись CRITICAL в журнале.
void test_fs04() {
    int port = nextPort();
    std::string log = workPath("fs04.log");
    std::remove(log.c_str());
    RunOut r = runToExit({"-b", "/nonexistent/clients.conf", "-l", log, "-p", std::to_string(port)});
    std::string text = readFile(log);
    bool passed = r.code == 3 && contains(text, "[CRITICAL]") && contains(text, "Cannot open clients database");
    record("FS04", "Нет файла клиентов: сервер не запускается, CRITICAL в журнале", passed,
           "код " + std::to_string(r.code) + ", CRITICAL-запись=" + (passed ? "да" : "нет"));
}

// FS05: порт уже занят -> второй экземпляр завершается с кодом 4.
void test_fs05() {
    int port = nextPort();
    Srv first(port, "fs05_first.log");
    std::string log2 = workPath("fs05_second.log");
    std::remove(log2.c_str());
    RunOut r = runToExit({"-b", CLIENTS, "-l", log2, "-p", std::to_string(port)});
    bool passed = r.code == 4 && contains(readFile(log2), "bind: Address already in use");
    record("FS05", "Занятый порт: второй экземпляр завершается с ошибкой", passed,
           "код " + std::to_string(r.code) + ", запись о bind в журнале=" + (passed ? "да" : "нет"));
}

// ------------------------------------------------------------ аутентификация

// FA01: успешный вход тремя способами.
void test_fa01() {
    int port = nextPort();
    Srv s(port, "fa01.log");
    int fd = connectTo(port);
    std::string r1 = challengeLogin(fd, LOGIN, PASSWORD);
    close(fd);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    fd = connectTo(port);
    sendAll(fd, LOGIN);
    std::string salt = recvExact(fd, 16);
    bool saltOk = isHexUpper16(salt);
    sendAll(fd, toLower(saltedHash(salt, PASSWORD)));
    std::string r2 = recvSome(fd, 16);
    close(fd);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    std::string ownSalt = "0123456789ABCDEF";
    fd = connectTo(port);
    sendAll(fd, LOGIN + ownSalt + saltedHash(ownSalt, PASSWORD));
    std::string r3 = recvSome(fd, 16);
    close(fd);

    bool passed = r1 == "OK" && r2 == "OK" && r3 == "OK" && saltOk;
    record("FA01", "Успешный вход: challenge, хеш в нижнем регистре, одним сообщением", passed,
           "ответы '" + r1 + "', '" + r2 + "', '" + r3 + "', соль 16 hex=" + (saltOk ? "да" : "нет"));
}

// FA02: неверный пароль и хеш с чужой солью -> ERR, запись в журнале.
void test_fa02() {
    int port = nextPort();
    Srv s(port, "fa02.log");
    int fd = connectTo(port);
    std::string r1 = challengeLogin(fd, LOGIN, "WrongPass");
    close(fd);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    fd = connectTo(port);
    sendAll(fd, LOGIN);
    std::string salt = recvExact(fd, 16);
    std::string other = salt == "FFFFFFFFFFFFFFFF" ? "0000000000000000" : "FFFFFFFFFFFFFFFF";
    sendAll(fd, saltedHash(other, PASSWORD));
    std::string r2 = recvSome(fd, 16);
    close(fd);

    s.stop();
    bool logged = contains(readFile(s.log()), "wrong password for login 'user'");
    bool passed = r1 == "ERR" && r2 == "ERR" && logged;
    record("FA02", "Неверный пароль и чужая соль: отказ и запись в журнал", passed,
           "ответы '" + r1 + "', '" + r2 + "', запись в журнале=" + (logged ? "да" : "нет"));
}

// FA03: неизвестный логин и логин в другом регистре -> ERR без выдачи соли.
void test_fa03() {
    int port = nextPort();
    Srv s(port, "fa03.log");
    int fd = connectTo(port);
    sendAll(fd, "ghost");
    std::string r1 = recvExact(fd, 3);
    close(fd);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    fd = connectTo(port);
    sendAll(fd, "USER");
    std::string r2 = recvExact(fd, 3);
    close(fd);

    s.stop();
    bool logged = contains(readFile(s.log()), "unknown login 'ghost'");
    bool passed = r1 == "ERR" && r2 == "ERR" && logged;
    record("FA03", "Неизвестный логин и другой регистр: ERR без выдачи соли", passed,
           "ответы '" + r1 + "', '" + r2 + "'");
}

// ------------------------------------------------------------ вычисления

// FC01: сумма векторов: обычный, несколько в запросе, пустой.
void test_fc01() {
    int port = nextPort();
    Srv s(port, "fc01.log");
    auto a = compute(port, {{100, 200, 300, 400}});
    auto b = compute(port, {{1, 2, 3}, {-5, 5}, {7}});
    auto c = compute(port, {{}});
    bool passed = a == std::vector<int32_t>{1000} && b == std::vector<int32_t>{6, 0, 7} &&
                  c == std::vector<int32_t>{0};
    record("FC01", "Сумма векторов: обычный, несколько в запросе, пустой", passed,
           "ответы " + vecStr(a) + ", " + vecStr(b) + ", " + vecStr(c));
}

// FC02: насыщение по int32 и 64-битное накопление.
void test_fc02() {
    int port = nextPort();
    Srv s(port, "fc02.log");
    auto hi = compute(port, {{INT32_MAX_V, 10}});
    auto lo = compute(port, {{INT32_MIN_V, -10}});
    auto mid = compute(port, {{INT32_MAX_V, INT32_MAX_V, INT32_MIN_V, INT32_MIN_V}});
    bool passed = hi == std::vector<int32_t>{INT32_MAX_V} && lo == std::vector<int32_t>{INT32_MIN_V} &&
                  mid == std::vector<int32_t>{-2};
    record("FC02", "Насыщение сверху и снизу, промежуточная сумма вне int32", passed,
           "ответы " + vecStr(hi) + ", " + vecStr(lo) + ", " + vecStr(mid));
}

// FC03: некорректные запросы закрывают сессию, но не останавливают сервер.
void test_fc03() {
    int port = nextPort();
    Srv s(port, "fc03.log");

    // count = 0 -> ответа нет, сессия закрыта
    int fd = authedSession(port);
    sendAll(fd, std::string(4, '\0'));
    bool to1 = false;
    std::string d1 = recvSome(fd, 4, &to1);
    close(fd);
    bool zeroOk = d1.empty() && !to1;

    // размер вектора больше MAX_VECTOR_SIZE -> сессия закрыта без ответа
    fd = authedSession(port);
    std::string big;
    putU32(big, 1);
    putU32(big, MAX_VECTOR_SIZE + 1);
    sendAll(fd, big);
    bool to2 = false;
    std::string d2 = recvSome(fd, 4, &to2);
    close(fd);
    bool bigOk = d2.empty() && !to2;
    std::this_thread::sleep_for(std::chrono::milliseconds(200));

    // обрыв пакета: заявлено 3 элемента, передано 2
    fd = authedSession(port);
    std::string cut;
    putU32(cut, 1);
    putU32(cut, 3);
    putU32(cut, 1);
    putU32(cut, 2);
    sendAll(fd, cut);
    close(fd);
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    auto after = compute(port, {{1, 2, 3}});
    bool cutOk = after == std::vector<int32_t>{6};

    record("FC03", "Некорректные запросы: count=0, размер > 2^26, обрыв пакета", zeroOk && bigOk && cutOk,
           std::string("count=0 закрыт=") + (zeroOk ? "да" : "нет") +
           ", размер>2^26 закрыт=" + (bigOk ? "да" : "нет") +
           ", после обрыва ответ " + vecStr(after));
}

// FC04: простой сессии дольше RECV_TIMEOUT_SEC = 30 с.
void test_fc04() {
    int port = nextPort();
    Srv s(port, "fc04.log");
    int fd = authedSession(port);
    setRecvTimeout(fd, 40);  // таймаут клиента больше серверного
    auto t0 = std::chrono::steady_clock::now();
    bool to = false;
    std::string data = recvSome(fd, 4, &to);
    double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    close(fd);
    bool passed = data.empty() && !to && elapsed >= 25 && elapsed <= 35;
    char buf[64];
    std::snprintf(buf, sizeof(buf), "закрыто через %.1f с", elapsed);
    record("FC04", "Простой сессии более 30 с: сервер закрывает соединение", passed, buf);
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

    // FL02: дозапись при перезапуске
    std::string before = text;
    {
        Srv s(port, "fl.log", true);
    }
    std::string after = readFile(log);
    bool appended = after.compare(0, before.size(), before) == 0 && after.size() > before.size();
    record("FL02", "Перезапуск сервера не стирает журнал (режим дозаписи)", appended,
           "строк до " + std::to_string(countLines(before)) + ", после " + std::to_string(countLines(after)));
}

} // namespace

int main() {
    mkdir(WORK, 0755);
    if (access(BIN, X_OK) != 0 || access(CLIENTS, R_OK) != 0) {
        std::cerr << "Запускайте из каталога проекта (нужны ./vcalc и clients.conf)\n";
        return 2;
    }
    signal(SIGPIPE, SIG_IGN);

    test_fs01(); test_fs02(); test_fs03(); test_fs04(); test_fs05();
    test_fa01(); test_fa02(); test_fa03();
    test_fc01(); test_fc02(); test_fc03(); test_fc04();
    test_fl_group();

    size_t passed = 0;
    for (const auto& r : g_results) passed += r.passed;
    std::cout << "\nИтого: " << passed << " из " << g_results.size() << " пройдено" << std::endl;
    return passed == g_results.size() ? 0 : 1;
}
