#include "notebook.h"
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
    storyNo++;
    ull h = 0;
    for (const string& page : pages) {
        ull parent = h;             // remember where we came from
        h = addPage(h, page);       // continue from the old h
        if (seen.count(h)) {
            seen[h].lastUsed = storyNo;                 // already known: used now
        } else {
            seen[h] = {parent, 0, storyNo};             // new entry, no children yet
            if (parent != 0) seen[parent].children++;   // parent gets one more child
        }
    }
}

int Notebook::matchPrefix(const vector<string>& pages) const {
    ull h = 0;
    int skip = 0;
    for (const string& page : pages) {
        h = addPage(h, page);       // same update as insert
        if (!seen.count(h)) break;  // first new page: stop
        skip++;
    }
    return skip;
}

void Notebook::print() const {
    for (const auto& p : seen)
        cout << "children " << p.second.children << "  lastUsed " << p.second.lastUsed << "\n";
}