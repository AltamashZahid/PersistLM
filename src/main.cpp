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

    // Step 5b check: only Dog>Park>Rain should be marked
    cout << "\nStep 5b check\n";
    Notebook demo;
    demo.insert({"Dog", "Park", "Rain"});
    demo.insert({"Dog", "Park", "Snow"});
    demo.print();
}