#include "notebook.h"
#include <climits>
#include <iostream>
using namespace std;
using ull = unsigned long long;

// STEP 15b: the base must be bigger than any character (255). It was 131, and then many small changes
// gave the same hash: (1, 131) and (2, 0), because 1*131 + 131 = 2*131 + 0.
const ull BASE = 1099511628211ULL;

ull addPage(ull val, const string& s) {
    for (char c : s) {
        val = val * BASE + (unsigned char)c;
    }
    return val * BASE + '>';
}

void Notebook::insert(const vector<string>& pages) {
    lock_guard<mutex> lock(mtx);    // STEP 7
    storyNo++;
    ull h = 0;
    for (const string& page : pages) {
        ull parent = h;             // remember where we came from
        h = addPage(h, page);       // continue from the old h
        if (seen.count(h)) {
            if (!seen[h].is(parent, page)) return;      // STEP 15b: same hash, other text: stop saving
            seen[h].lastUsed = storyNo;                 // already known: used now
        } else {
            if (seen.size() >= maxEntries) {            // full: make space first
                ull victim = findVictim();
                if (victim == 0) return;                // nothing can go: stop saving
                ull up = seen[victim].parent;
                if (up != 0) seen[up].children--;       // its parent loses a child
                seen.erase(victim);
            }
            seen[h] = {parent, 0, storyNo, 0, true, {}, page};    // new entry, no children, no users, ready (STEP 9)
            if (parent != 0) seen[parent].children++;   // parent gets one more child
        }
    }
}

int Notebook::matchPrefix(const vector<string>& pages) const {
    lock_guard<mutex> lock(mtx);    // STEP 7
    ull h = 0;
    int skip = 0;
    for (const string& page : pages) {
        ull parent = h;
        h = addPage(h, page);       // same update as insert
        auto it = seen.find(h);
        if (it == seen.end() || !it->second.ready) break;  // new or still computing: stop (STEP 9)
        if (!it->second.is(parent, page)) break;           // STEP 15b: same hash, other text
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
        ull parent = h;
        h = addPage(h, page);
        auto it = seen.find(h);
        if (it == seen.end() || !it->second.ready) break;  // new or still computing: stop (STEP 9)
        if (!it->second.is(parent, page)) break;           // STEP 15b: same hash, other text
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

// STEP 9: hash of the first n pages
static ull prefixHash(const vector<string>& pages, int n) {
    ull h = 0;
    for (int j = 0; j < n; j++) h = addPage(h, pages[j]);
    return h;
}

// STEP 9: decide page i. Caller must already hold pages 0..i-1 (so the parent exists).
Notebook::Claim Notebook::claimOrWait(const vector<string>& pages, int i) {
    unique_lock<mutex> lock(mtx);                    // unique_lock: wait() needs to unlock it
    ull parent = prefixHash(pages, i);
    ull h = addPage(parent, pages[i]);
    while (true) {
        storyNo++;                                   // LRU clock tick
        auto it = seen.find(h);
        if (it == seen.end()) {                      // nobody has it: claim it
            if (seen.size() >= maxEntries) {         // full: make space first (same as insert)
                ull victim = findVictim();
                if (victim == 0) return NOSPACE;
                ull up = seen[victim].parent;
                if (up != 0) seen[up].children--;
                seen.erase(victim);
            }
            seen[h] = {parent, 0, storyNo, 1, false, {}, pages[i]};  // refs 1 = me, ready false = computing
            if (parent != 0) seen[parent].children++;
            return MINE;
        }
        if (!it->second.is(parent, pages[i])) return NOSPACE;  // STEP 15b: same hash, other text
        if (!it->second.ready) {                     // someone else is computing it
            readyCv.wait(lock);                      // sleep, lock released; re-check on wake
            continue;                                // it may be ready now (or even gone)
        }
        it->second.refs++;                           // ready: hold it
        it->second.lastUsed = storyNo;
        return HIT;
    }
}

// STEP 9: page i is computed. Mark it ready and wake everyone waiting.
void Notebook::finish(const vector<string>& pages, int i, vector<uint8_t> notes) {
    {
        lock_guard<mutex> lock(mtx);
        auto it = seen.find(prefixHash(pages, i + 1));
        if (it != seen.end()) {
            it->second.notes = move(notes);          // STEP 11b: store them before anyone can see "ready"
            it->second.ready = true;
        }
    }
    readyCv.notify_all();                            // all waiters, not just one
}

// STEP 11b: copy out the notes of page i.
vector<uint8_t> Notebook::getNotes(const vector<string>& pages, int i) const {
    lock_guard<mutex> lock(mtx);
    auto it = seen.find(prefixHash(pages, i + 1));
    if (it == seen.end() || !it->second.ready) return {};
    return it->second.notes;
}

// STEP 11b: computing page i failed. Remove it, so a waiter wakes up and tries it itself.
void Notebook::abandon(const vector<string>& pages, int i) {
    {
        lock_guard<mutex> lock(mtx);
        auto it = seen.find(prefixHash(pages, i + 1));
        if (it != seen.end() && !it->second.ready) { // not ready: nobody else holds it, no children
            ull up = it->second.parent;
            if (up != 0) seen[up].children--;
            seen.erase(it);
        }
    }
    readyCv.notify_all();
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