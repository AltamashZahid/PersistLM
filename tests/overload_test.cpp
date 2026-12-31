// STEP 15d: too many visitors, visitors who leave, and bad questions. The server must stay alive and useful.
// Run: .\overload.bat
#include "server_process.h"
#include <atomic>
#include <cstdio>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>
using namespace std;

const int PLACES = 4 + 12;          // WORKERS + MAX_WAITING in server.cpp
int failed = 0;

#define CHECK(x) do { if (!(x)) { printf("  FAILED line %d: %s\n", __LINE__, #x); failed++; } } while (0)

int main(int argc, char** argv) {
    if (argc < 2) { fprintf(stderr, "usage: overload_test <server>\n"); return 2; }
    LOG = "build/overload_server.log";
    filesystem::create_directories("build");
    filesystem::remove(LOG);
    Server s;
    if (!s.start(argv[1], to_string(PORT) + " build/no/disk") || !waitReady(s)) {
        fprintf(stderr, "error: the server does not start, see %s\n", LOG.c_str());
        return 1;
    }

    // 1) bad questions
    CHECK(askServer("").status == 400);
    CHECK(askServer(string(100 * 1024, 'x')).status == 413);
    string tooLong;
    for (int i = 0; i < 3000; i++) tooLong += "word ";
    CHECK(askServer(tooLong).status == 500);
    CHECK(askServer("What is the capital of France? One word.").complete);
    printf("bad questions: refused, and the next good one is answered\n");
    fflush(stdout);

    // 2) 50 visitors at the same moment
    atomic<int> answered{0}, busy{0}, other{0};
    atomic<int> slowestBusy{0};
    vector<thread> t;
    for (int i = 0; i < 50; i++) t.push_back(thread([&, i] {
        Reply r = askServer("Say hello to visitor " + to_string(i) + ". Use at most three words.");
        if (r.complete) answered++;
        else if (r.status == 503) {
            busy++;
            int ms = (int)r.totalMs, old = slowestBusy;
            while (ms > old && !slowestBusy.compare_exchange_weak(old, ms)) {}
        } else other++;
    }));
    for (auto& x : t) x.join();
    printf("50 at once: %d answered, %d told \"busy\" (slowest after %d ms), %d other\n", (int)answered, (int)busy, (int)slowestBusy, (int)other);
    CHECK(answered >= PLACES);      // more, if some were answered before the last ones came
    CHECK(busy > 0);
    CHECK(other == 0);
    CHECK(slowestBusy < 3000);
    CHECK(askServer("What is the capital of Italy? One word.").complete);

    // 3) all places taken by visitors who leave after 1.5 seconds. Their places must become free
    t.clear();
    for (int i = 0; i < PLACES; i++) t.push_back(thread([&, i] {
        askServer("Write a very long story about the number " + to_string(i) + ".", 1500);
    }));
    for (auto& x : t) x.join();
    sleepMs(1000);
    Reply r = askServer("What is the capital of Spain? One word.");
    printf("all left: the next visitor gets status %d, first word after %.1f s\n", r.status, r.firstMs / 1000);
    CHECK(r.complete);
    CHECK(r.firstMs < 5000);
    CHECK(s.running());
    s.kill();
    printf("\n%s\n", failed ? "OVERLOAD TEST FAILED" : "OVERLOAD TEST PASSED");
    return failed ? 1 : 0;
}
