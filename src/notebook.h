#pragma once
#include <mutex>          // STEP 7
#include <string>
#include <unordered_map>
#include <vector>

class Notebook {
public:
    explicit Notebook(size_t limit = 1000) : maxEntries(limit) {}

    void insert(const std::vector<std::string>& pages);
    int matchPrefix(const std::vector<std::string>& pages) const;
    void print() const;
    size_t size() const;  // STEP 7: how many entries

private:
    struct Entry {
        unsigned long long parent;  // the entry before it (0 = none)
        int children;               // how many entries continue from it
        int lastUsed;               // story number that last used it
    };
    std::unordered_map<unsigned long long, Entry> seen;
    int storyNo = 0;
    size_t maxEntries;              // K: the most entries we may hold
    mutable std::mutex mtx;         // STEP 7: one pen for the notebook

    unsigned long long findVictim() const;  // which entry to erase (0 = none)
};