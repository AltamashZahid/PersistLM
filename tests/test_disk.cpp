// Tests for the DiskStore (step 14a). No model needed.
// Build and run: .\test.bat
#include "../src/disk_store.h"
#include "persistkv/db.h"
#include <atomic>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>
using namespace std;

const string DIR = "build/test_disk_db";    // emptied at the start
int failed = 0;

#define CHECK(x) do { if (!(x)) { printf("  FAILED line %d: %s\n", __LINE__, #x); failed++; } } while (0)

// Fake notes: 385 KB like the real ones, different for every seed
vector<uint8_t> fakeNotes(unsigned seed) {
    vector<uint8_t> v(385 * 1024);
    for (auto& b : v) { seed = seed * 1103515245 + 12345; b = (uint8_t)(seed >> 16); }
    return v;
}

void testSaveLoad() {
    DiskStore disk(DIR, "model A");
    CHECK(disk.isOpen());
    vector<uint8_t> out;
    CHECK(!disk.load("page 1", out));               // empty at first
    for (int i = 0; i < 20; i++) CHECK(disk.save("page " + to_string(i), fakeNotes(i)));
    CHECK(disk.load("page 1", out) && out == fakeNotes(1));
    CHECK(disk.save("page 1", fakeNotes(100)));     // saving again replaces it
    CHECK(disk.load("page 1", out) && out == fakeNotes(100));
    CHECK(disk.size() == 20);
}

void testReopen() {                                 // the first store is closed by now: like a restart
    DiskStore disk(DIR, "model A");
    vector<uint8_t> out;
    CHECK(disk.size() == 20);
    CHECK(disk.load("page 1", out) && out == fakeNotes(100));
    for (int i = 2; i < 20; i++) CHECK(disk.load("page " + to_string(i), out) && out == fakeNotes(i));
    CHECK(!disk.load("page 20", out) && out.empty());
}

void testOtherModel() {
    DiskStore disk(DIR, "model B");
    vector<uint8_t> out;
    CHECK(!disk.load("page 1", out));               // saved by model A: must not be used
}

void testBadInput() {
    DiskStore disk(DIR, "model A");
    vector<uint8_t> out;
    CHECK(!disk.save("empty", {}));
    CHECK(!disk.save("too big", vector<uint8_t>(2 << 20)));     // over 1 MiB
    CHECK(!disk.load("too big", out));
}

// Flip one bit of page 5 in the real data file, like a failing SSD. PersistKV's CRC32 must catch it.
void testDamaged() {
    string path = DIR + "/" + pkv::DB::kDataFile, bytes;
    {
        ifstream f(path, ios::binary);
        bytes.assign(istreambuf_iterator<char>(f), istreambuf_iterator<char>());
    }
    vector<uint8_t> notes = fakeNotes(5);
    size_t at = string::npos;                       // find a piece of page 5 in the file
    for (size_t i = 100000; at == string::npos && i < 110000; i += 1000)
        at = bytes.find(string((const char*)&notes[i], 64));
    CHECK(at != string::npos);
    if (at == string::npos) return;
    {
        fstream f(path, ios::in | ios::out | ios::binary);
        f.seekp((streamoff)at);
        f.put((char)(bytes[at] ^ 1));
    }
    printf("  (two warnings are expected here)\n");
    DiskStore disk(DIR, "model A");
    int good = 0;
    vector<uint8_t> out;
    for (int i = 0; i < 20; i++) good += disk.load("page " + to_string(i), out);
    CHECK(good == 19);                              // the other 19 still work
    CHECK(!disk.load("page 5", out) && out.empty());
}

void testThreads() {
    DiskStore disk(DIR, "threads");
    atomic<int> bad{0};
    vector<thread> t;
    for (int k = 0; k < 4; k++) t.push_back(thread([&, k] {
        vector<uint8_t> out;
        for (int i = 0; i < 15; i++) {
            int page = (i * 7 + k) % 10;            // several threads use the same pages
            string p = "t" + to_string(page);
            if (disk.load(p, out)) { if (out != fakeNotes(page)) bad++; }
            else if (!disk.save(p, fakeNotes(page))) bad++;
        }
    }));
    for (auto& x : t) x.join();
    CHECK(bad == 0);
}

void testNoDisk() {                                 // the folder cannot be made: work without a disk
    printf("  (one warning is expected here)\n");
    DiskStore disk("build/no/such/folder", "model A");
    vector<uint8_t> out;
    CHECK(!disk.isOpen());
    CHECK(!disk.save("page 1", fakeNotes(1)));
    CHECK(!disk.load("page 1", out));
    CHECK(disk.size() == 0);
}

int main() {
    filesystem::remove_all(DIR);                    // start empty: the last run left a damaged file
    struct Test { const char* name; void (*run)(); };
    vector<Test> tests = {
        {"save and load", testSaveLoad},
        {"still there after reopening", testReopen},
        {"another model cannot use it", testOtherModel},
        {"empty or too big", testBadInput},
        {"damaged page is refused", testDamaged},
        {"4 threads", testThreads},
        {"no disk", testNoDisk},
    };
    int bad = 0;
    for (auto& t : tests) {
        int before = failed;
        t.run();
        bool ok = failed == before;
        if (!ok) bad++;
        printf("%s  %s\n", ok ? "ok    " : "FAILED", t.name);
    }
    if (bad) printf("\n%d of %d disk tests FAILED\n", bad, (int)tests.size());
    else printf("\nall %d disk tests passed\n", (int)tests.size());
    return bad ? 1 : 0;
}
