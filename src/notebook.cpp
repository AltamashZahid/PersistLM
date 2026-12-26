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
    ull h = 0;
    for (const string& page : pages) {
        h = addPage(h, page);       // continue from the old h
        seen.insert(h);             // save this beginning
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
    for (const auto& s : seen) cout << s << "\n";
}