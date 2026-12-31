#include "disk_store.h"
#include "persistkv/db.h"
#include <cstdio>
#include <cstring>
#include <exception>
using namespace std;

// One value on disk:  [prefix length, 4 bytes][prefix][notes]
// No checksum here: PersistKV already checks the CRC32 of every page it reads from disk.
const size_t HEADER = 4;

DiskStore::DiskStore(const string& dir, const string& modelName) : model(modelName) {
    try {
        pkv::Options opt;
        opt.sync_writes = false;    // faster. A power cut may lose the newest pages: we just compute them again
        db.reset(new pkv::DB(dir, opt));
    } catch (const exception& e) {
        fprintf(stderr, "warning: cannot open %s (%s). Continuing without the disk.\n", dir.c_str(), e.what());
    }
}

DiskStore::~DiskStore() = default;  // here, because only this file knows what pkv::DB is

// A short key: two 64-bit hashes in hex, of the model name and of the prefix.
string DiskStore::keyOf(const string& prefix) const {
    auto hash = [](const string& s) {
        unsigned long long h = 1469598103934665603ULL;
        for (char c : s) { h ^= (unsigned char)c; h *= 1099511628211ULL; }
        return h;
    };
    char key[40];
    snprintf(key, sizeof(key), "%016llx:%016llx", hash(model), hash(prefix));
    return key;
}

bool DiskStore::save(const string& prefix, const vector<uint8_t>& notes) {
    if (!db || notes.empty()) return false;
    string value(HEADER, '\0');
    value += prefix;
    value.append((const char*)notes.data(), notes.size());
    if (value.size() > pkv::kMaxValueSize) return false;            // PersistKV holds at most 1 MiB per value
    uint32_t len = (uint32_t)prefix.size();
    memcpy(&value[0], &len, 4);
    try {
        db->put(keyOf(prefix), value);
        return true;
    } catch (const exception& e) {
        fprintf(stderr, "warning: page not saved to disk (%s)\n", e.what());
        return false;
    }
}

bool DiskStore::load(const string& prefix, vector<uint8_t>& notes) {
    notes.clear();
    if (!db) return false;
    string value;
    try {
        if (!db->get(keyOf(prefix), &value)) return false;
    } catch (const exception& e) {      // for example: PersistKV found damaged data
        fprintf(stderr, "warning: page not read from disk (%s)\n", e.what());
        return false;
    }
    if (value.size() < HEADER) return false;
    uint32_t len;
    memcpy(&len, &value[0], 4);
    if (len != prefix.size() || value.size() - HEADER < len) return false;
    if (value.compare(HEADER, len, prefix) != 0) return false;      // same hash, different text
    notes.assign(value.begin() + HEADER + len, value.end());
    return true;
}

size_t DiskStore::size() {
    if (!db) return 0;
    try { return (size_t)db->size(); } catch (const exception&) { return 0; }
}
