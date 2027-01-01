// STEP 15c: kill the real server at random moments, again and again.
//   1) every answer that arrived completely must be the right one
//   2) the server must always start again, and a kill must never damage the cache
//   3) pages must really come back from the SSD, or this test would prove nothing
// Run: .\crash.bat            Or: crash_test <server> [rounds] [seed]
// A kill is not a power cut: the system still writes what it already has in RAM.
#include "server_process.h"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>
using namespace std;

const string CACHE = "build/crash_cache";
const int DISK_PAGES = 12;          // all questions together need 20, so the server keeps erasing and saving
const int CLIENTS = 4;
const string EXACT = " 300 1";      // pages in RAM, and exact mode: when people share a model step, other words can be right too

// 4 texts, 2 questions about each, so questions also share pages
static vector<string> makeQuestions() {
    const char* things[] = {"tea", "milk", "rice", "soap", "salt", "bread", "sugar"};
    vector<string> q;
    for (int k = 0; k < 4; k++) {
        string text;
        for (int i = 1; i <= 12; i++)
            text += "Shop " + to_string(i) + " sells " + things[(i * (k + 1) + k) % 7] + " for " + to_string(i * 3 + k) + " rupees. ";
        q.push_back(text + "What does shop 2 sell? Answer in one short sentence.");
        q.push_back(text + "What does shop 9 sell? Answer in one short sentence.");
    }
    return q;
}

static int countInLog(const string& what) {
    ifstream f(LOG);
    string line;
    int n = 0;
    while (getline(f, line)) if (line.find(what) != string::npos) n++;
    return n;
}

int main(int argc, char** argv) {
    LOG = "build/crash_server.log";
    if (argc < 2) { fprintf(stderr, "usage: crash_test <server> [rounds] [seed]\n"); return 2; }
    const string exe = argv[1];
    const int rounds = argc > 2 ? atoi(argv[2]) : 50;
    const unsigned seed = argc > 3 ? (unsigned)atoi(argv[3]) : 1;
    const string port = to_string(PORT);
    filesystem::create_directories("build");
    filesystem::remove_all(CACHE);
    filesystem::remove(LOG);

    // 1) the right answers: a new server for every question, without a disk, so nothing is reused
    const vector<string> questions = makeQuestions();
    vector<string> right;
    printf("finding the right answers...\n");
    fflush(stdout);
    for (const string& q : questions) {
        Server s;
        if (!s.start(exe, port + " build/no/disk 0" + EXACT) || !waitReady(s)) { fprintf(stderr, "error: the server does not start, see %s\n", LOG.c_str()); return 1; }
        Reply r = askServer(q);
        s.kill();
        if (!r.complete) { fprintf(stderr, "error: no answer\n"); return 1; }
        right.push_back(r.text);
    }

    // 2) ask, kill, start again
    atomic<int> complete{0}, wrong{0}, cut{0}, fromDisk{0};
    int noStart = 0;
    mt19937 rnd(seed);
    for (int k = 1; k <= rounds; k++) {
        Server s;
        if (!s.start(exe, port + " " + CACHE + " " + to_string(DISK_PAGES) + EXACT)) { noStart++; break; }
        if (k % 5 == 0) {                           // sometimes: kill it while it is still starting
            sleepMs(rnd() % 1500);
            s.kill();
            continue;
        }
        if (!waitReady(s)) { noStart++; s.kill(); break; }
        atomic<bool> stop{false};
        vector<thread> clients;
        for (int c = 0; c < CLIENTS; c++) clients.push_back(thread([&, mySeed = rnd()] {
            mt19937 my(mySeed);
            while (!stop) {
                int i = my() % questions.size();
                Reply r = askServer(questions[i]);
                if (!r.complete) { cut++; break; }
                complete++;
                fromDisk += r.fromDisk;
                if (r.text != right[i]) {
                    wrong++;
                    printf("WRONG in round %d, question %d\n  right: %s\n  got:   %s\n", k, i, right[i].c_str(), r.text.c_str());
                }
            }
        }));
        sleepMs(rnd() % 4000);
        stop = true;
        s.kill();
        for (auto& t : clients) t.join();
        if (k % 10 == 0) { printf("%d kills, %d answers, %d wrong\n", k, (int)complete, (int)wrong); fflush(stdout); }
    }

    // 3) one last normal start
    Server last;
    bool ok = last.start(exe, port + " " + CACHE + " " + to_string(DISK_PAGES) + EXACT) && waitReady(last);
    if (!ok) noStart++;
    for (size_t i = 0; ok && i < questions.size(); i++) {
        Reply r = askServer(questions[i]);
        if (!r.complete || r.text != right[i]) wrong++;
        fromDisk += r.fromDisk;
    }
    last.kill();

    int damaged = countInLog("damaged") + countInLog("not saved") + countInLog("not read") + countInLog("older version");
    printf("\nkills while running:       %d\n", rounds);
    printf("answers complete:          %d\n", (int)complete);
    printf("answers cut off by a kill: %d\n", (int)cut);
    printf("tokens from the SSD:       %d\n", (int)fromDisk);
    printf("wrong answers:             %d   (must be 0)\n", (int)wrong);
    printf("could not start again:     %d   (must be 0)\n", noStart);
    printf("cache problems in the log: %d   (must be 0)\n", damaged);
    bool good = wrong == 0 && noStart == 0 && damaged == 0 && fromDisk > 0 && complete > 0 && cut > 0;
    printf("\n%s\n", good ? "CRASH TEST PASSED" : "CRASH TEST FAILED");
    return good ? 0 : 1;
}
