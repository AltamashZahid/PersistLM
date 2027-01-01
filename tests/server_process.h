#pragma once
// For the tests that need the real server: start it, kill it, ask it. Used by crash_test, overload_test and bench.
#include "httplib.h"
#include <chrono>
#include <cstdlib>
#include <string>
#include <thread>
#ifndef _WIN32
#include <csignal>
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

const int PORT = 8099;              // not 8080: your own server may be running
inline std::string LOG;             // where the server's output goes. Set it before the first start

// ---- start and kill a program ----
#ifdef _WIN32
struct Server {
    PROCESS_INFORMATION p{};
    bool start(const std::string& exe, const std::string& args) {
        SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
        HANDLE log = CreateFileA(LOG.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        STARTUPINFOA si{};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdOutput = si.hStdError = log;
        std::string cmd = "\"" + exe + "\" " + args;
        bool ok = CreateProcessA(nullptr, &cmd[0], nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &p);
        CloseHandle(log);
        return ok;
    }
    bool running() { return WaitForSingleObject(p.hProcess, 0) == WAIT_TIMEOUT; }
    void kill() {
        TerminateProcess(p.hProcess, 1);            // at once: the server cannot clean up
        WaitForSingleObject(p.hProcess, INFINITE);
        CloseHandle(p.hProcess);
        CloseHandle(p.hThread);
    }
};
#else
struct Server {
    pid_t pid = -1;
    bool start(const std::string& exe, const std::string& args) {
        pid = fork();
        if (pid == 0) {
            int log = open(LOG.c_str(), O_WRONLY | O_CREAT | O_APPEND, 0644);
            dup2(log, 1);
            dup2(log, 2);
            execl("/bin/sh", "sh", "-c", ("exec " + exe + " " + args).c_str(), (char*)nullptr);
            _exit(127);
        }
        return pid > 0;
    }
    bool running() { return waitpid(pid, nullptr, WNOHANG) == 0; }
    void kill() { ::kill(pid, SIGKILL); waitpid(pid, nullptr, 0); }
};
#endif

static void sleepMs(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

// Waits until the model is loaded and the server answers
static bool waitReady(Server& s) {
    for (int i = 0; i < 600 && s.running(); i++) {
        httplib::Client c("127.0.0.1", PORT);
        c.set_read_timeout(60);
        auto r = c.Get("/");
        if (r && r->status == 200) return true;
        sleepMs(100);
    }
    return false;
}

struct Reply {
    int status = 0;                 // 0 = no complete reply
    bool complete = false;          // 200, and nothing is missing
    int reused = 0, fromDisk = 0, read = 0;     // tokens
    double firstMs = 0, totalMs = 0;            // until the first word, until the last
    int words = 0;                  // pieces that arrived, about one per word of the model
    std::string text;
};

static Reply askServer(const std::string& question, int timeoutMs = 300000) {
    Reply out;
    auto start = std::chrono::steady_clock::now();
    auto ms = [&] { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count(); };
    httplib::Client c("127.0.0.1", PORT);
    c.set_read_timeout(std::chrono::milliseconds(timeoutMs));
    auto r = c.Post("/ask", httplib::Headers{}, question, "text/plain", [&](const char* data, size_t n) {
        if (out.text.empty()) out.firstMs = ms();
        out.text.append(data, n);
        out.words++;
        return true;
    });
    out.totalMs = ms();
    if (!r) return out;             // killed, cut off or timed out
    out.status = r->status;
    out.complete = r->status == 200;
    out.reused = atoi(r->get_header_value("X-Reused").c_str());
    out.fromDisk = atoi(r->get_header_value("X-From-Disk").c_str());
    out.read = atoi(r->get_header_value("X-Read").c_str());
    return out;
}
