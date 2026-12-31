#pragma once
#include <condition_variable>  // STEP 9
#include <cstdint>        // STEP 11b
#include <mutex>          // STEP 7
#include <string>
#include <unordered_map>
#include <vector>

class Notebook {
public:
    explicit Notebook(size_t limit = 1000) : maxEntries(limit) {}

    void insert(const std::vector<std::string>& pages);
    int matchPrefix(const std::vector<std::string>& pages) const;
    int acquire(const std::vector<std::string>& pages);            // STEP 8: match + pin, returns skip
    int release(const std::vector<std::string>& pages, int skip);  // STEP 8: unpin, returns missing
    void print() const;
    size_t size() const;  // STEP 7: how many entries

    // STEP 9: one page at a time. HIT = ready, use it. MINE = you compute it, then call finish.
    // NOSPACE = full and nothing can be evicted, or another text has the same hash (STEP 15b):
    // compute the rest without saving.
    // HIT and MINE pin the page (refs++), so release() it at the end.
    enum Claim { HIT, MINE, NOSPACE };
    Claim claimOrWait(const std::vector<std::string>& pages, int i);
    void finish(const std::vector<std::string>& pages, int i, std::vector<uint8_t> notes = {});  // STEP 11b: + notes

    // STEP 11b: copy out the notes of page i. You must hold it (HIT).
    std::vector<uint8_t> getNotes(const std::vector<std::string>& pages, int i) const;
    // STEP 11b: I got MINE but could not compute it: remove the page and wake the waiters.
    // It also lets go of page i, so do not count it in release().
    void abandon(const std::vector<std::string>& pages, int i);

private:
    struct Entry {
        unsigned long long parent;  // the entry before it (0 = none)
        int children;               // how many entries continue from it
        int lastUsed;               // story number that last used it
        int refs;                   // STEP 8: workers using it now (> 0 = never evict)
        bool ready;                 // STEP 9: false = someone is still computing it
        std::vector<uint8_t> notes; // STEP 11b: the model's notes (KV cache) for this page
        std::string page;           // STEP 15b: the text itself, because two texts can have the same hash
        // Is this really the page I mean? The parent was checked the same way, so the whole prefix is right.
        bool is(unsigned long long parentHash, const std::string& text) const { return parent == parentHash && page == text; }
    };
    std::unordered_map<unsigned long long, Entry> seen;
    int storyNo = 0;
    size_t maxEntries;              // K: the most entries we may hold
    mutable std::mutex mtx;         // STEP 7: one pen for the notebook
    std::condition_variable readyCv; // STEP 9: "a page became ready" (used with mtx)

    unsigned long long findVictim() const;  // which entry to erase (0 = none)
};