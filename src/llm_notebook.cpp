// STEP 11 test: correct answers, and how fast each setup is.
// ask() and the desks are in engine.cpp, so the server can use the same code.
#include "engine.h"
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <queue>
#include <string>
#include <thread>
#include <vector>
using namespace std;
using Clock = chrono::steady_clock;

static double msSince(Clock::time_point t) {
    return chrono::duration<double, milli>(Clock::now() - t).count();
}

static string repeat(const string& s, int times) {
    string out;
    for (int i = 0; i < times; i++) out += s;
    return out;
}

struct Test { const char* name; string prompt; string expected; };

// STEP 11c: total requests, answered by several workers sharing one Notebook
struct RunResult { bool ok = false; double totalMs = 0, avgMs = 0; int pagesRead = 0, wrong = 0; };

static RunResult runWorkers(llama_model* model, const vector<Test>& tests, int total, int nWorkers, int modelThreads) {
    RunResult out;
    vector<Engine> desks(nWorkers);                        // one desk per worker
    for (int i = 0; i < nWorkers; i++) {
        if (!openDesk(desks[i], model, modelThreads)) {
            fprintf(stderr, "error: cannot open desk %d\n", i + 1);
            for (int j = 0; j < i; j++) closeDesk(desks[j]);
            return out;
        }
    }

    Notebook nb(100);                                      // shared by all workers, locks itself
    queue<int> q;                                          // which test to answer, guarded by m
    bool closed = false;                                   // guarded by m
    mutex m;
    condition_variable cv;
    mutex outM;                                            // guards out
    auto start = Clock::now();

    // the same loop as in main.cpp, but ask() uses the real model
    auto work = [&](int id) {
        while (true) {
            int k;
            {
                unique_lock<mutex> lock(m);
                cv.wait(lock, [&] { return !q.empty() || closed; });
                if (q.empty()) return;                     // closed and nothing left
                k = q.front();
                q.pop();
            }
            Result r = ask(desks[id], nb, tests[k].prompt);
            lock_guard<mutex> lock(outM);
            out.avgMs += msSince(start) / total;           // all requests arrive at the start
            out.pagesRead += r.pagesRead;
            if (!r.ok || r.answer != tests[k].expected) out.wrong++;
        }
    };

    vector<thread> workers;
    for (int i = 0; i < nWorkers; i++) workers.push_back(thread(work, i));
    {
        lock_guard<mutex> lock(m);
        for (int i = 0; i < total; i++) q.push(i % tests.size());
        closed = true;
    }
    cv.notify_all();
    for (auto& w : workers) w.join();

    out.totalMs = msSince(start);
    out.ok = true;
    for (auto& d : desks) closeDesk(d);
    return out;
}

int main(int argc, char** argv) {
    int rounds = argc > 1 ? max(1, atoi(argv[1])) : 2;     // each setup is timed this many times, best counts
    string modelPath = "models/qwen2.5-0.5b-instruct-q4_k_m.gguf";

    llama_model* model = loadModel(modelPath);
    if (!model) return 1;

    string X = repeat("The shop sells red apples and green pears. ", 40);
    string Y = repeat("The train leaves at nine and arrives at noon. ", 40);
    vector<Test> tests = {
        {"X, question 1", X + "Question: What fruit is red? Answer:", ""},
        {"Y, question 1", Y + "Question: When does the train leave? Answer:", ""},
        {"X, question 2", X + "Question: What fruit is green? Answer:", ""},    // X again, after Y
        {"Y, question 2", Y + "Question: When does the train arrive? Answer:", ""},
    };
    bool allOk = true;

    // STEP 11b check: one user at a time
    Engine e;
    if (!openDesk(e, model, 2)) { fprintf(stderr, "error: cannot create context\n"); return 1; }

    printf("One user, without the Notebook\n");
    Notebook none(0);                                      // no space: never reuses anything
    for (auto& t : tests) {
        Result r = ask(e, none, t.prompt);
        allOk = allOk && r.ok;
        t.expected = r.answer;                             // the right answer to compare with
        printf("%-15s reused %4d  read %4d  prefill %6.0f ms\n", t.name, r.reused, r.read, r.prefillMs);
    }
    printf("\nOne user, with the Notebook\n");
    Notebook big(100);
    for (auto& t : tests) {
        Result r = ask(e, big, t.prompt);
        bool same = r.ok && r.answer == t.expected;
        allOk = allOk && same;
        printf("%-15s reused %4d  read %4d  prefill %6.0f ms  same answer: %s\n",
               t.name, r.reused, r.read, r.prefillMs, same ? "yes" : "NO");
    }
    closeDesk(e);

    // STEP 11c: many users. Every setup answers the same 20 prompts, starting with an empty Notebook.
    const int total = 20;
    int uniquePages = big.size();                          // pages in X and Y together
    struct Setup { int workers, threads; };
    vector<Setup> setups = {{4, 2}, {2, 2}, {1, 4}};
    printf("\n%d prompts at once, best of %d\n", total, rounds);
    printf("workers x threads   total     average wait   pages read   wrong\n");
    for (auto& s : setups) {
        RunResult best;
        for (int k = 0; k < rounds; k++) {
            RunResult r = runWorkers(model, tests, total, s.workers, s.threads);
            allOk = allOk && r.ok && r.wrong == 0 && r.pagesRead == uniquePages;
            if (!best.ok || (r.ok && r.totalMs < best.totalMs)) best = r;
        }
        printf("%7d x %-7d %6.1f s  %9.1f s   %6d/%d   %6d\n", s.workers, s.threads,
               best.totalMs / 1000, best.avgMs / 1000, best.pagesRead, uniquePages, best.wrong);
        fflush(stdout);
    }

    printf("\nall answers correct, every page read once: %s\n", allOk ? "yes" : "NO");
    freeModel(model);
    return allOk ? 0 : 1;
}
