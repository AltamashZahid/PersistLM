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
    Notebook nb(5);             // STEP 8: small, so workers evict while others are working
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
    int lost = 0;               // STEP 8: entries evicted while in use (expect 0), guarded by outM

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

            int skip = nb.acquire(r.pages);           // STEP 8: match + hold
            int toRead = (int)r.pages.size() - skip;
            readPages(toRead);
            nb.insert(r.pages);
            int missing = nb.release(r.pages, skip);  // STEP 8: let go
            {
                lock_guard<mutex> lock(outM);         // STEP 7
                finished++;
                lost += missing;                      // STEP 8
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
    cout << "entries " << nb.size() << "  (expect <= 5)\n";         // STEP 8: K = 5 now
    cout << "lost " << lost << "  (expect 0)\n";                    // STEP 8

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

    // STEP 8 check: a held entry is never evicted. Expected: 3 0 1 2
    cout << "\nStep 8 check (K = 3)\n";
    Notebook pin(3);
    vector<string> dpr = {"Dog", "Park", "Rain"};
    vector<string> cat = {"Cat"};
    pin.insert(dpr);                                  // full: Dog, Dog>Park, Dog>Park>Rain
    cout << pin.acquire(dpr) << " ";                  // 3: hold all three
    pin.insert(cat);                                  // only leaf is held: Cat not saved
    cout << pin.matchPrefix(cat) << " ";              // 0
    int miss = pin.release(dpr, 3);                   // let go (should find all 3)
    pin.insert(cat);                                  // now Dog>Park>Rain can go
    cout << pin.matchPrefix(cat) << " ";              // 1
    cout << pin.matchPrefix(dpr) << "\n";             // 2
    cout << "missing " << miss << "  (expect 0)\n";
}
