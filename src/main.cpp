#include "notebook.h"
#include <chrono>
#include <iostream>
#include <windows.h> 
using namespace std;

void readPages(int count) {
    Sleep(100 * count);       // CHANGED: capital S, time in ms
}

int main() {
    Notebook nb;
    vector<vector<string>> stories = {
        {"Dog", "Park", "Rain"},
        {"Dog", "Park", "Snow"},
        {"Cat", "Park", "Rain"},
        {"Dog", "Park"},
        {"Dog", "Park", "Snow", "Sun"},
    };
    for (const auto& story : stories) {
        int skip = nb.matchPrefix(story);              // pages we already know
        int toRead = (int)story.size() - skip;         // pages left to read

        auto start = chrono::steady_clock::now();
        readPages(toRead);
        auto end = chrono::steady_clock::now();
        auto ms = chrono::duration_cast<chrono::milliseconds>(end - start).count();

        nb.insert(story);                              // save it for next time

        cout << "skip " << skip << "  read " << toRead << "  " << ms << " ms\n";
    }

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
