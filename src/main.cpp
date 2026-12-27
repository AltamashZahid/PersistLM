#include "notebook.h"
#include <chrono>
#include <condition_variable>   // STEP 6
#include <iostream>
#include <mutex>                // STEP 6
#include <queue>                // STEP 6
#include <thread>               // STEP 6: replaces windows.h
using namespace std;

void readPages(int count) {
    this_thread::sleep_for(chrono::milliseconds(100 * count));   // STEP 6: was Sleep()
}

// STEP 6: one request = one user's story
struct Request {
    int id;
    vector<string> pages;
};

int main() {
    Notebook nb;
    vector<vector<string>> stories = {
        {"Dog", "Park", "Rain"},
        {"Dog", "Park", "Snow"},
        {"Cat", "Park", "Rain"},
        {"Dog", "Park"},
        {"Dog", "Park", "Snow", "Sun"},
    };

    // STEP 6: the shared tray. Everything below is guarded by m.
    queue<Request> q;
    mutex m;
    condition_variable cv;
    bool closed = false;        // main says "no more requests"
    int finished = 0;           // STEP 7: now shared, guarded by outM
    mutex outM;                 // STEP 7: guards finished and cout

    // STEP 7: same loop, now a lambda so 4 threads can run it. nb locks itself.
    auto work = [&] {
        while (true) {
            Request r;
            {
                unique_lock<mutex> lock(m);
                cv.wait(lock, [&] { return !q.empty() || closed; });
                if (q.empty() && closed) return;      // nothing left, nothing coming
                r = move(q.front());
                q.pop();
            }                                         // lock released here, before the slow part

            int skip = nb.matchPrefix(r.pages);
            int toRead = (int)r.pages.size() - skip;
            readPages(toRead);
            nb.insert(r.pages);
            {
                lock_guard<mutex> lock(outM);         // STEP 7
                finished++;
                cout << "req " << r.id << "  skip " << skip << "  read " << toRead << "\n";
            }
        }
    };

    vector<thread> workers;                           // STEP 7
    for (int i = 0; i < 4; i++) workers.push_back(thread(work));

    // STEP 6: main only produces requests: 20 = the 5 stories, 4 times
    auto start = chrono::steady_clock::now();
    for (int i = 0; i < 20; i++) {
        {
            lock_guard<mutex> lock(m);
            q.push({i + 1, stories[i % stories.size()]});
        }
        cv.notify_one();                              // tap the worker
    }
    {
        lock_guard<mutex> lock(m);
        closed = true;
    }
    cv.notify_all();                                  // STEP 7: wake all 4
    for (auto& w : workers) w.join();                 // STEP 7: wait for all 4
    auto ms = chrono::duration_cast<chrono::milliseconds>(chrono::steady_clock::now() - start).count();
    cout << "finished " << finished << "/20  in " << ms << " ms\n";
    cout << "entries " << nb.size() << "  (expect 8)\n";            // STEP 7
    cout << "after: ";
    for (const auto& s : stories) cout << nb.matchPrefix(s) << " "; // expect 3 3 3 2 4
    cout << "\n";

    // Step 5c check: a notebook with only 4 entries. Expected: 0 2 0 2 1
    cout << "\nStep 5c check (K = 4)\n";
    Notebook demo(4);
    vector<vector<string>> test = {
        {"Dog", "Park", "Rain"},
        {"Dog", "Park", "Snow"},
        {"Cat", "Park"},
        {"Dog", "Park", "Rain"},
        {"Cat", "Park"},
    };
    for (const auto& story : test) {
        cout << demo.matchPrefix(story) << " ";
        demo.insert(story);
    }
    cout << "\n";
}
