// STEP 16a: how much does the cache help? Real server, 4 visitors at the same time.
//   A) many questions about ONE long text: the case the cache is made for
//   B) every question about ANOTHER text: nothing to share, so here we see what the cache costs
//   C) 8 long answers at the same time: one model step for everybody (continuous batching) against one step each
// Prints tables for the README.
// Run: .\bench.bat            Or: bench <server> [questions]
#include "server_process.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>
using namespace std;

const string CACHE = "build/bench_cache";
const int CLIENTS = 4;
int different = 0, failed = 0;

static string shopText(int seed, int shops) {
    const char* things[] = {"tea", "milk", "rice", "soap", "salt", "bread", "sugar", "oil", "eggs", "flour", "honey"};
    string text;
    for (int i = 1; i <= shops; i++)
        text += "Shop " + to_string(i) + " sells " + things[(i * (seed % 10 + 1) + seed) % 11] + " for " + to_string(i * 3 + seed) + " rupees. ";
    return text;
}

static double at(vector<double> v, double part) {       // 0.5 = the middle one, 0.95 = almost the slowest
    if (v.empty()) return 0;
    sort(v.begin(), v.end());
    return v[min(v.size() - 1, (size_t)(part * v.size()))];
}

// 4 clients ask all questions. right = the answers without a cache (filled the first time)
static void run(const char* name, const vector<string>& questions, vector<string>& right) {
    vector<Reply> replies(questions.size());
    atomic<int> next{0};
    vector<thread> clients;
    auto start = chrono::steady_clock::now();
    for (int c = 0; c < CLIENTS; c++) clients.push_back(thread([&] {
        for (int i = next++; i < (int)questions.size(); i = next++) replies[i] = askServer(questions[i]);
    }));
    for (auto& c : clients) c.join();
    double seconds = chrono::duration<double>(chrono::steady_clock::now() - start).count();

    vector<double> first;
    double read = 0, ram = 0, ssd = 0;
    for (auto& r : replies) {
        if (!r.complete) { failed++; continue; }
        first.push_back(r.firstMs);
        read += r.read;
        ssd += r.fromDisk;
        ram += r.reused - r.fromDisk;
    }
    if (right.empty()) for (auto& r : replies) right.push_back(r.text);
    for (size_t i = 0; i < replies.size(); i++) if (replies[i].text != right[i]) different++;
    double all = max(1.0, read + ram + ssd);
    printf("| %-34s | %7.2f s | %7.2f s | %6.1f s | %6.1f | %3.0f%% | %3.0f%% | %3.0f%% |\n", name, at(first, 0.5) / 1000,
           at(first, 0.95) / 1000, seconds, questions.size() * 60 / seconds, 100 * read / all, 100 * ram / all, 100 * ssd / all);
    fflush(stdout);
}

static void startServer(Server& s, const string& exe, const string& args) {
    if (s.start(exe, to_string(PORT) + " " + args) && waitReady(s)) {
        askServer("Hello!");                        // warm up: the very first question is slower
        return;
    }
    fprintf(stderr, "error: the server does not start, see %s\n", LOG.c_str());
    exit(1);
}

// 8 people want long answers. A 9th one comes a moment later: how long until their first word?
static void longAnswers(const char* name, const string& exe, const string& args) {
    const char* about[] = {"a dog", "the sea", "a robot", "a king", "the moon", "a train", "a river", "a teacher"};
    Server s;
    startServer(s, exe, args);
    vector<Reply> replies(8);
    vector<thread> t;
    auto start = chrono::steady_clock::now();
    for (int i = 0; i < 8; i++) t.push_back(thread([&, i] { replies[i] = askServer(string("Write a very long story about ") + about[i] + "."); }));
    sleepMs(1500);
    Reply late = askServer("What is the capital of France? One word.");
    for (auto& x : t) x.join();
    double seconds = chrono::duration<double>(chrono::steady_clock::now() - start).count();
    s.kill();
    int words = 0;
    for (auto& r : replies) {
        if (!r.complete) failed++;
        words += r.words;
    }
    if (!late.complete) failed++;
    printf("| %-34s | %6.1f s | %6.1f | %6.2f s |\n", name, seconds, words / seconds, late.firstMs / 1000);
    fflush(stdout);
}

int main(int argc, char** argv) {
    if (argc < 2) { fprintf(stderr, "usage: bench <server> [questions]\n"); return 2; }
    const string exe = argv[1];
    const int n = argc > 2 ? atoi(argv[2]) : 20;
    LOG = "build/bench_server.log";
    filesystem::create_directories("build");
    filesystem::remove(LOG);
    filesystem::remove_all(CACHE);
    const string noCache = "build/no/disk 0 0", cache = CACHE;

    vector<string> same, own;
    for (int i = 0; i < n; i++) {
        string ask = "What does shop " + to_string(i % 20 + 1) + " sell? Answer in one short sentence.";
        same.push_back(shopText(1, 60) + ask);
        own.push_back(shopText(i + 2, 20) + ask);
    }
    const char* head = "| %-34s | first word (middle) | first word (95%%) | all done | questions per minute | read by the model | from RAM | from SSD |\n"
                       "|---|---|---|---|---|---|---|---|\n";
    vector<string> rightSame, rightOwn;

    printf("%d questions, %d visitors at the same time\n\n", n, CLIENTS);
    printf(head, "A) one long text, many questions");
    { Server s; startServer(s, exe, noCache); run("no cache", same, rightSame); s.kill(); }
    { Server s; startServer(s, exe, cache);   run("cache, empty at the start", same, rightSame); s.kill(); }
    {
        Server s;
        startServer(s, exe, cache);
        run("cache, after killing the server", same, rightSame);
        run("cache, everything in RAM", same, rightSame);
        s.kill();
    }
    filesystem::remove_all(CACHE);
    printf("\n");
    printf(head, "B) every question another text");
    { Server s; startServer(s, exe, noCache); run("no cache", own, rightOwn); s.kill(); }
    { Server s; startServer(s, exe, cache);   run("cache, empty at the start", own, rightOwn); s.kill(); }
    filesystem::remove_all(CACHE);

    printf("\n| C) 8 long answers at the same time | all done | words per second, together | a new visitor's first word |\n|---|---|---|---|\n");
    longAnswers("one model step per person", exe, noCache + " 1");
    longAnswers("one model step for everybody", exe, noCache + " 0");

    // People who share a model step can get other words than without the cache: rounding, not wrong notes.
    // That the notes are exact is checked by the crash test, in exact mode.
    printf("\nanswers in A and B with other words than \"no cache\": %d\nfailed questions: %d   (must be 0)\n", different, failed);
    return failed ? 1 : 0;
}
