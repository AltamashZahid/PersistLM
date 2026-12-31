#include "disk_store.h"
#include "persistkv/db.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <exception>
using namespace std;

// One value on disk:  [prefix length, 4 bytes][prefix][notes]
// No checksum here: PersistKV already checks the CRC32 of every page it reads from disk.
const size_t HEADER = 4;

static string packTime(unsigned long long t) { return string((const char*)&t, sizeof(t)); }

const int MAX_REPAIRS = 3;          // STEP 15a: damaged again and again? Then the SSD itself is bad

static pkv::Options options() {
    pkv::Options opt;
    opt.sync_writes = false;        // faster. A power cut may lose the newest pages: we just compute them again
    return opt;
}

// STEP 14c: open the files and read back when each page was used.
void DiskStore::openFiles() {
    db.reset(new pkv::DB(dir, options()));
    db->scan("u", "v", [&](const string& key, const string& value) {
        unsigned long long t = 0;
        if (value.size() == sizeof(t)) memcpy(&t, value.data(), sizeof(t));
        setUsed(key.substr(1), t);
        now = max(now, t);
        return true;
    });
    if (db->size() != 2 * lastUsed.size()) {    // every page has 2 keys. Not so: made by an older version
        fprintf(stderr, "the cache in %s is from an older version: starting empty\n", dir.c_str());
        startEmpty();
    }
    while (lastUsed.size() > maxPages) {        // the limit is smaller than last time
        string victim = byAge.begin()->second;
        pkv::WriteBatch batch;
        batch.remove(victim);
        batch.remove("u" + victim);
        db->write(batch);
        lastUsed.erase(victim);
        byAge.erase(byAge.begin());
    }
}

// STEP 15a: throw the files away and make new ones.
void DiskStore::startEmpty() {
    db.reset();                     // close them first
    pkv::DB::destroy(dir);
    lastUsed.clear();
    byAge.clear();
    now = 0;
    db.reset(new pkv::DB(dir, options()));
}

// STEP 15a: at the start. Only damage means "start empty": with any other error the files may be fine.
void DiskStore::open() {
    try {
        openFiles();
    } catch (const pkv::CorruptionError& e) {
        fprintf(stderr, "warning: the cache in %s is damaged (%s): starting empty\n", dir.c_str(), e.what());
        startEmpty();
    }
}

// STEP 15a: damage found while running. Wait until nobody reads, then replace the files.
void DiskStore::repair(const string& why) {
    unique_lock<shared_mutex> alone(files);
    repairs++;
    try {
        if (repairs > MAX_REPAIRS) {
            fprintf(stderr, "warning: the cache is damaged again (%s). Continuing without the disk.\n", why.c_str());
            db.reset();
            return;
        }
        fprintf(stderr, "warning: the cache in %s is damaged (%s): starting empty\n", dir.c_str(), why.c_str());
        startEmpty();
    } catch (const exception& e) {
        fprintf(stderr, "warning: cannot make a new cache (%s). Continuing without the disk.\n", e.what());
        db.reset();
    }
}

bool DiskStore::isOpen() {
    shared_lock<shared_mutex> lock(files);
    return db != nullptr;
}

void DiskStore::setUsed(const string& key, unsigned long long when) {
    auto it = lastUsed.find(key);
    if (it != lastUsed.end()) byAge.erase({it->second, key});
    lastUsed[key] = when;
    byAge.insert({when, key});
}

DiskStore::DiskStore(const string& folder, const string& modelName, size_t limit)
    : model(modelName), maxPages(limit), dir(folder) {
    try {
        open();
    } catch (const exception& e) {
        fprintf(stderr, "warning: cannot open %s (%s). Continuing without the disk.\n", dir.c_str(), e.what());
        db.reset();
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
    if (notes.empty() || maxPages == 0) return false;
    string value(HEADER, '\0');
    value += prefix;
    value.append((const char*)notes.data(), notes.size());
    if (value.size() > pkv::kMaxValueSize) return false;            // PersistKV holds at most 1 MiB per value
    uint32_t len = (uint32_t)prefix.size();
    memcpy(&value[0], &len, 4);
    string key = keyOf(prefix);
    lock_guard<mutex> lock(mtx);
    if (!db) return false;
    try {
        // STEP 14c: full? The page used longest ago goes. All in one batch: after a crash, all of it happened or none.
        pkv::WriteBatch batch;
        string victim;
        if (!lastUsed.count(key) && lastUsed.size() >= maxPages) {
            victim = byAge.begin()->second;
            batch.remove(victim);
            batch.remove("u" + victim);
        }
        batch.put(string(key), move(value));
        batch.put("u" + key, packTime(now + 1));
        db->write(batch);
        if (!victim.empty()) {
            byAge.erase(byAge.begin());
            lastUsed.erase(victim);
        }
        setUsed(key, ++now);
        return true;
    } catch (const pkv::CorruptionError& e) {
        repair(e.what());
        return false;
    } catch (const exception& e) {
        fprintf(stderr, "warning: page not saved to disk (%s)\n", e.what());
        return false;
    }
}

bool DiskStore::load(const string& prefix, vector<uint8_t>& notes) {
    notes.clear();
    string value, damage;
    int seen;                           // how many repairs there were when I read
    {
        shared_lock<shared_mutex> lock(files);
        if (!db) return false;
        seen = repairs;
        try {
            if (!db->get(keyOf(prefix), &value)) return false;
        } catch (const pkv::CorruptionError& e) {
            damage = e.what();
        } catch (const exception& e) {
            fprintf(stderr, "warning: page not read from disk (%s)\n", e.what());
            return false;
        }
    }
    if (!damage.empty()) {              // STEP 15a
        lock_guard<mutex> lock(mtx);
        if (seen == repairs) repair(damage);    // else another thread already did it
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
    lock_guard<mutex> lock(mtx);
    return db ? lastUsed.size() : 0;
}

// STEP 14c: the last page gets the oldest time, so a prompt is erased from its end.
// Its first pages are the ones other prompts can share.
void DiskStore::used(const vector<string>& prefixes) {
    lock_guard<mutex> lock(mtx);
    if (!db) return;
    try {
        pkv::WriteBatch batch;
        vector<pair<string, unsigned long long>> times;
        unsigned long long t = now;
        for (size_t i = prefixes.size(); i-- > 0;) {
            string key = keyOf(prefixes[i]);
            if (!lastUsed.count(key)) continue;         // not on disk
            batch.put("u" + key, packTime(++t));
            times.push_back({key, t});
        }
        if (batch.empty()) return;
        db->write(batch);
        for (auto& p : times) setUsed(p.first, p.second);
        now = t;
    } catch (const pkv::CorruptionError& e) {
        repair(e.what());
    } catch (const exception& e) {
        fprintf(stderr, "warning: cache order not saved (%s)\n", e.what());
    }
}
