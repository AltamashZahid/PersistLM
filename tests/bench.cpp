// STEP 16a: how much does the cache help? Real server, 4 visitors at the same time.
//   A) many questions about ONE long text: the case the cache is made for
//   B) every question about ANOTHER text: nothing to share, so here we see what the cache costs
//   C) 8 long answers at the same time: one model step for everybody (continuous batching) against one step each
//   D) a short question that comes while a very long one is being read, and a long one among many short ones
// Prints tables for the README.
// Run: .\bench.bat            Or: bench <server> [questions]
// .\bench.bat threads = only look for the best number of model threads on this computer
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

// Who reads first? The times until the first word.
static void readingOrder(const string& exe, const string& args) {
    const string longOne = shopText(3, 115) + "What does shop 7 sell? Answer in one short sentence.";
    auto shortOne = [](int k) { return shopText(100 + k, 8) + "What does shop 2 sell? Answer in one short sentence."; };
    Server s;
    startServer(s, exe, args);
    Reply big, small;
    {
        thread t([&] { big = askServer(longOne); });
        sleepMs(300);
        small = askServer(shortOne(0));
        t.join();
    }
    if (!big.complete || !small.complete) failed++;
    printf("| a short one comes during a long one | %6.2f s | %6.2f s |\n", small.firstMs / 1000, big.firstMs / 1000);
    fflush(stdout);

    // short questions without a break: does the long one ever get its turn?
    atomic<bool> stop{false};
    atomic<int> next{1};
    vector<vector<double>> times(3);
    vector<thread> t;
    for (int c = 0; c < 3; c++) t.push_back(thread([&, c] {
        while (!stop && next < 500) {
            Reply r = askServer(shortOne(next++));
            if (!r.complete) failed++;
            times[c].push_back(r.firstMs);
        }
    }));
    sleepMs(500);
    big = askServer(longOne);
    stop = true;
    for (auto& x : t) x.join();
    if (!big.complete) failed++;
    vector<double> all;
    for (auto& v : times) all.insert(all.end(), v.begin(), v.end());
    printf("| a long one among %3d short ones     | %6.2f s | %6.2f s |\n", (int)all.size(), at(all, 0.5) / 1000, big.firstMs / 1000);
    fflush(stdout);
    s.kill();
}

// More threads are not always faster: some cores are slower, and everybody waits for the slowest.
static void tryThreads(const string& exe, const string& args) {
    printf("| model threads | reading, tokens per second | writing for 8 people, words per second |\n|---|---|---|\n");
    for (int n : {2, 3, 4, 5, 6, 8, 10, 12}) {
        if (n > (int)thread::hardware_concurrency()) break;
        Server s;
        startServer(s, exe, args + " 0 " + to_string(n));
        Reply read = askServer(shopText(3, 60) + "What does shop 7 sell? Answer in one short sentence.");
        vector<Reply> replies(8);
        vector<thread> t;
        auto start = chrono::steady_clock::now();
        for (int i = 0; i < 8; i++) t.push_back(thread([&, i] { replies[i] = askServer("Write a very long story about the number " + to_string(i) + "."); }));
        for (auto& x : t) x.join();
        double seconds = chrono::duration<double>(chrono::steady_clock::now() - start).count();
        s.kill();
        int words = 0;
        for (auto& r : replies) { words += r.words; if (!r.complete) failed++; }
        printf("| %2d | %6.0f | %6.1f |\n", n, read.read / (read.firstMs / 1000), words / seconds);
        fflush(stdout);
    }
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

    if (argc > 2 && string(argv[2]) == "threads") {
        tryThreads(exe, noCache);
        return failed ? 1 : 0;
    }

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

    printf("\n| D) time to the first word | short question | long question |\n|---|---|---|\n");
    readingOrder(exe, noCache);

    // People who share a model step can get other words than without the cache: rounding, not wrong notes.
    // That the notes are exact is checked by the crash test, in exact mode.
    printf("\nanswers in A and B with other words than \"no cache\": %d\nfailed questions: %d   (must be 0)\n", different, failed);
    return failed ? 1 : 0;
}
