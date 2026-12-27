#include "notebook.h"
#include <climits>
#include <iostream>
using namespace std;
using ull = unsigned long long;

ull addPage(ull val, const string& s) {
    for (char c : s) {
        val = val * 131 + (unsigned char)c;
    }
    return val * 131 + '>';
}

void Notebook::insert(const vector<string>& pages) {
    lock_guard<mutex> lock(mtx);    // STEP 7
    storyNo++;
    ull h = 0;
    for (const string& page : pages) {
        ull parent = h;             // remember where we came from
        h = addPage(h, page);       // continue from the old h
        if (seen.count(h)) {
            seen[h].lastUsed = storyNo;                 // already known: used now
        } else {
            if (seen.size() >= maxEntries) {            // full: make space first
                ull victim = findVictim();
                if (victim == 0) return;                // nothing can go: stop saving
                ull up = seen[victim].parent;
                if (up != 0) seen[up].children--;       // its parent loses a child
                seen.erase(victim);
            }
            seen[h] = {parent, 0, storyNo};             // new entry, no children yet
            if (parent != 0) seen[parent].children++;   // parent gets one more child
        }
    }
}

int Notebook::matchPrefix(const vector<string>& pages) const {
    lock_guard<mutex> lock(mtx);    // STEP 7
    ull h = 0;
    int skip = 0;
    for (const string& page : pages) {
        h = addPage(h, page);       // same update as insert
        if (!seen.count(h)) break;  // first new page: stop
        skip++;
    }
    return skip;
}

// Oldest leaf that is not part of the current story.
ull Notebook::findVictim() const {
    ull best = 0;
    int oldest = INT_MAX;
    for (const auto& p : seen) {
        const Entry& e = p.second;
        if (e.children != 0) continue;         // something depends on it
        if (e.lastUsed == storyNo) continue;   // we are using it now
        if (e.lastUsed < oldest) {             // older than the best so far
            oldest = e.lastUsed;
            best = p.first;
        }
    }
    return best;
}

void Notebook::print() const {
    ull victim = findVictim();
    for (const auto& p : seen) {
        cout << "children " << p.second.children << "  lastUsed " << p.second.lastUsed;
        if (p.first == victim) cout << "  <-- erase this";
        cout << "\n";
    }
}

size_t Notebook::size() const {     // STEP 7
    lock_guard<mutex> lock(mtx);
    return seen.size();
}