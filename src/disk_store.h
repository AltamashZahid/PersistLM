#pragma once
// STEP 14a: the cupboard. Keeps the notes of pages on the SSD, so they survive a restart.
// Built on PersistKV, my own storage engine (third_party/persist_KV).
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace pkv { class DB; }

// This is only a cache: everything in it can be computed again. So a disk problem never stops
// the server: load() says "not here" and save() says "not saved". Safe to use from many threads.
class DiskStore {
public:
    // model: a name for the model file. Notes from one model are garbage to another.
    DiskStore(const std::string& dir, const std::string& model);
    ~DiskStore();

    bool isOpen() const { return db != nullptr; }

    // prefix = the tokens of ALL pages from the start up to and including this one,
    // because a page's notes depend on everything before it.
    bool save(const std::string& prefix, const std::vector<uint8_t>& notes);
    bool load(const std::string& prefix, std::vector<uint8_t>& notes);   // false = not here, or damaged
    size_t size();                                                        // pages stored

private:
    std::string model;
    std::unique_ptr<pkv::DB> db;
    std::string keyOf(const std::string& prefix) const;
};
