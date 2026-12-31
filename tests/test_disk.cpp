// Tests for the DiskStore (steps 14a, 14c and 15a). No model needed.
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

// Flip one bit of page 5 in the real data file, like a failing SSD. PersistKV's CRC32 must catch it,
// and the store must go on with a new, empty cache (step 15a).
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
    printf("  (one warning is expected here)\n");
    DiskStore disk(DIR, "model A");
    vector<uint8_t> out;
    CHECK(disk.load("page 4", out) && out == fakeNotes(4));     // not damaged: works
    CHECK(!disk.load("page 5", out) && out.empty());            // damaged: refused
    CHECK(disk.isOpen() && disk.size() == 0);                   // new and empty
    CHECK(disk.save("page 5", fakeNotes(5)));                   // and it works again
    CHECK(disk.load("page 5", out) && out == fakeNotes(5));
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

// STEP 14c. A new folder for these: the limit counts all pages in it.
const string DIR2 = "build/test_limit_db";

// which of the pages p0..p(n-1) are still there, for example "0.2" = p0 and p2, but not p1
string left(DiskStore& disk, int n) {
    string s;
    vector<uint8_t> out;
    for (int i = 0; i < n; i++) s += disk.load("p" + to_string(i), out) && out == fakeNotes(i) ? to_string(i) : ".";
    return s;
}

void testLimit() {
    filesystem::remove_all(DIR2);
    {
        DiskStore disk(DIR2, "m", 3);
        for (int i = 0; i < 3; i++) CHECK(disk.save("p" + to_string(i), fakeNotes(i)));
        disk.used({"p0"});                          // now p1 is the oldest
        CHECK(disk.save("p2", fakeNotes(2)));       // already there: nothing is erased
        CHECK(left(disk, 3) == "012");
        CHECK(disk.save("p3", fakeNotes(3)));
        CHECK(left(disk, 4) == "0.23" && disk.size() == 3);
    }
    {
        DiskStore disk(DIR2, "m", 3);               // restart: the order is still known (0, 2, 3)
        CHECK(disk.size() == 3);
        disk.used({"p0", "p2"});                    // one prompt: its last page is older. Order: 3, 2, 0
        CHECK(disk.save("p4", fakeNotes(4)));
        CHECK(left(disk, 5) == "0.2.4");
        CHECK(disk.save("p5", fakeNotes(5)));
        CHECK(left(disk, 6) == "0...45");
    }
    DiskStore disk(DIR2, "m", 1);                   // restart with a smaller limit
    CHECK(left(disk, 6) == ".....5" && disk.size() == 1);
}

void testFileStops() {                              // 300 pages through a limit of 10: the file must not keep growing
    filesystem::remove_all(DIR2);
    vector<uint8_t> notes = fakeNotes(1);
    {
        DiskStore disk(DIR2, "m", 10);
        for (int i = 0; i < 300; i++) CHECK(disk.save("x" + to_string(i), notes));
        CHECK(disk.size() == 10);
    }
    double mb = filesystem::file_size(DIR2 + "/" + pkv::DB::kDataFile) / 1e6;
    printf("  300 pages saved, limit 10: the file is %.1f MB (without a limit: about 120 MB)\n", mb);
    CHECK(mb < 20);
}

void testLimitThreads() {                           // 4 threads save and use more pages than the limit
    filesystem::remove_all(DIR2);
    atomic<int> bad{0};
    {
        DiskStore disk(DIR2, "m", 5);
        vector<thread> t;
        for (int k = 0; k < 4; k++) t.push_back(thread([&, k] {
            vector<uint8_t> out;
            for (int i = 0; i < 40; i++) {
                int page = (i * 7 + k * 3) % 12;
                string p = "t" + to_string(page);
                if (disk.load(p, out)) { if (out != fakeNotes(page)) bad++; }
                else if (!disk.save(p, fakeNotes(page))) bad++;
                disk.used({p, "t0"});
                if (disk.size() > 5) bad++;
            }
        }));
        for (auto& x : t) x.join();
    }
    CHECK(bad == 0);
    DiskStore disk(DIR2, "m", 5);
    CHECK(disk.size() == 5);
}

void testOldVersion() {                             // files of step 14b do not know when a page was used
    filesystem::remove_all(DIR2);
    {
        pkv::DB db(DIR2);
        db.put("0123456789abcdef:0123456789abcdef", "old page");
    }
    printf("  (one message about an older version is expected here)\n");
    DiskStore disk(DIR2, "m", 5);
    CHECK(disk.isOpen() && disk.size() == 0);
    CHECK(disk.save("p0", fakeNotes(0)) && left(disk, 1) == "0");
}

string readFile(const string& path) {
    ifstream f(path, ios::binary);
    return string(istreambuf_iterator<char>(f), istreambuf_iterator<char>());
}

void writeFile(const string& path, const string& bytes) {
    ofstream f(path, ios::binary | ios::trunc);
    f.write(bytes.data(), (streamsize)bytes.size());
}

// STEP 15a: the server must start whatever the files look like, never give wrong notes, and work again after.
void testDamagedStart() {
    filesystem::remove_all(DIR2);
    {
        DiskStore disk(DIR2, "m", 10);
        for (int i = 0; i < 5; i++) CHECK(disk.save("p" + to_string(i), fakeNotes(i)));
    }
    const string file = DIR2 + "/" + pkv::DB::kDataFile;
    const string good = readFile(file);
    vector<string> bad = {string("not a database"), string(good.size(), 'x'), good.substr(0, good.size() / 2)};
    unsigned r = 1;
    for (int k = 0; k < 40; k++) {                  // one byte changed at a random place (also in the first pages)
        r = r * 1103515245 + 12345;
        size_t at = k < 20 ? (r >> 8) % good.size() : (size_t)(k - 20) * 1024 + (r >> 8) % 1024;
        bad.push_back(good);
        bad.back()[at] ^= (char)(1 << (r >> 16) % 8);
    }
    printf("  (many warnings are expected here)\n");
    int wrong = 0, stuck = 0;
    for (const string& b : bad) {
        filesystem::remove_all(DIR2);
        filesystem::create_directory(DIR2);
        writeFile(file, b);
        for (int restart = 0; restart < 2; restart++) {
            DiskStore disk(DIR2, "m", 10);
            vector<uint8_t> out;
            for (int i = 0; i < 5; i++) {
                string p = "p" + to_string(i);
                if (disk.load(p, out)) { if (out != fakeNotes(i)) wrong++; }
                else if (!disk.save(p, fakeNotes(i))) stuck++;
            }
            disk.used({"p0", "p1"});
        }
        DiskStore disk(DIR2, "m", 10);              // now everything must be fine
        for (int i = 0; i < 5; i++) {
            vector<uint8_t> out;
            if (!disk.load("p" + to_string(i), out)) stuck++;
            else if (out != fakeNotes(i)) wrong++;
        }
    }
    CHECK(wrong == 0);
    CHECK(stuck == 0);
}

void testDamagedThreads() {                         // 4 threads hit the damaged pages at the same time
    filesystem::remove_all(DIR2);
    {
        DiskStore disk(DIR2, "m", 20);
        for (int i = 0; i < 10; i++) CHECK(disk.save("p" + to_string(i), fakeNotes(i)));
    }
    const string file = DIR2 + "/" + pkv::DB::kDataFile;
    string b = readFile(file);
    for (int i = 3; i < 10; i++) {                  // damage pages 3 to 9
        vector<uint8_t> n = fakeNotes(i);
        size_t at = string::npos;
        for (size_t k = 100000; at == string::npos && k < 110000; k += 1000) at = b.find(string((const char*)&n[k], 64));
        CHECK(at != string::npos);
        if (at != string::npos) b[at] ^= 1;
    }
    writeFile(file, b);
    printf("  (one warning is expected here)\n");
    atomic<int> wrong{0};
    {
        DiskStore disk(DIR2, "m", 20);
        vector<thread> t;
        for (int k = 0; k < 4; k++) t.push_back(thread([&, k] {
            vector<uint8_t> out;
            for (int i = 0; i < 40; i++) {
                int page = (i * 3 + k) % 10;
                string p = "p" + to_string(page);
                if (disk.load(p, out)) { if (out != fakeNotes(page)) wrong++; }
                else disk.save(p, fakeNotes(page));
                disk.used({p});
            }
        }));
        for (auto& x : t) x.join();
        CHECK(disk.isOpen() && disk.size() == 10);
    }
    CHECK(wrong == 0);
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
        {"limit: the oldest page goes", testLimit},
        {"limit: the file stops growing", testFileStops},
        {"limit: 4 threads", testLimitThreads},
        {"files of an older version", testOldVersion},
        {"damaged files at the start", testDamagedStart},
        {"damage with 4 threads", testDamagedThreads},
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
