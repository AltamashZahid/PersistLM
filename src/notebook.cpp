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
            seen[h] = {parent, 0, storyNo, 0};          // new entry, no children, no users (STEP 8)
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

// STEP 8: like matchPrefix, but pins every matched entry (refs++).
// Match and pin happen under ONE lock, so nothing can be evicted in between.
int Notebook::acquire(const vector<string>& pages) {
    lock_guard<mutex> lock(mtx);
    ull h = 0;
    int skip = 0;
    for (const string& page : pages) {
        h = addPage(h, page);
        auto it = seen.find(h);
        if (it == seen.end()) break;  // first new page: stop
        it->second.refs++;            // bookmark: "I'm using this"
        skip++;
    }
    return skip;
}

// STEP 8: unpin the first `skip` entries. Returns how many were missing (should be 0).
int Notebook::release(const vector<string>& pages, int skip) {
    lock_guard<mutex> lock(mtx);
    ull h = 0;
    int missing = 0;
    for (int i = 0; i < skip; i++) {
        h = addPage(h, pages[i]);
        auto it = seen.find(h);
        if (it == seen.end()) missing++;  // evicted while in use: the bug step 8 prevents
        else it->second.refs--;
    }
    return missing;
}

// Oldest leaf that is not part of the current story.
ull Notebook::findVictim() const {
    ull best = 0;
    int oldest = INT_MAX;
    for (const auto& p : seen) {
        const Entry& e = p.second;
        if (e.children != 0) continue;         // something depends on it
        if (e.refs > 0) continue;              // STEP 8: a worker is using it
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