#pragma once
// STEP 14a: the cupboard. Keeps the notes of pages on the SSD, so they survive a restart.
// Built on PersistKV, my own storage engine (third_party/persist_KV).
#include <cstdint>
#include <memory>
#include <mutex>
#include <set>
#include <shared_mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace pkv { class DB; }

// This is only a cache: everything in it can be computed again. So a disk problem never stops
// the server: load() says "not here" and save() says "not saved". Safe to use from many threads.
class DiskStore {
public:
    // model: a name for the model file. Notes from one model are garbage to another.
    // maxPages: STEP 14c, the most pages on disk, of all models together (about 400 KB each).
    DiskStore(const std::string& dir, const std::string& model, size_t maxPages = 1000);
    ~DiskStore();

    bool isOpen();

    // prefix = the tokens of ALL pages from the start up to and including this one,
    // because a page's notes depend on everything before it.
    bool save(const std::string& prefix, const std::vector<uint8_t>& notes);
    bool load(const std::string& prefix, std::vector<uint8_t>& notes);   // false = not here, or damaged
    size_t size();                                                        // pages stored

    // STEP 14c: "I just used these". prefixes = the pages of one prompt, first page first.
    void used(const std::vector<std::string>& prefixes);

private:
    std::string model;
    std::unique_ptr<pkv::DB> db;
    std::string keyOf(const std::string& prefix) const;

    // STEP 14c: which page was used longest ago. Also on disk (key 'u' + page key), so it survives a restart.
    size_t maxPages;
    std::mutex mtx;                                         // guards all below, and every write to db
    unsigned long long now = 0;                             // +1 for every use
    std::unordered_map<std::string, unsigned long long> lastUsed;       // page key -> when
    std::set<std::pair<unsigned long long, std::string>> byAge;         // the same, oldest first
    void setUsed(const std::string& key, unsigned long long when);

    // STEP 15a: damaged files are replaced by new, empty ones. Everything in them can be computed again.
    std::string dir;
    std::shared_mutex files;        // shared = reading from db, alone = replacing db. Take mtx first
    int repairs = 0;                // changed only with mtx and files
    void open();
    void openFiles();
    void startEmpty();
    void repair(const std::string& why);        // caller holds mtx
};
