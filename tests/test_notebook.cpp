// Tests for the Notebook. Every check compares by itself: no reading numbers by eye.
// Build and run: .\test.bat
#include "../src/notebook.h"
#include <cstdio>
#include <string>
#include <vector>
using namespace std;
using Story = vector<string>;

int failed = 0;

// Compare, and say exactly which line went wrong
#define CHECK_EQ(got, want) do { \
    long long g = (long long)(got), w = (long long)(want); \
    if (g != w) { \
        printf("  FAILED line %d: %s is %lld, expected %lld\n", __LINE__, #got, g, w); \
        failed++; \
    } } while (0)

// Steps 1-4: how many pages can be skipped
void testMatch() {
    Notebook nb;
    vector<Story> stories = {
        {"Dog", "Park", "Rain"}, {"Dog", "Park", "Snow"}, {"Cat", "Park", "Rain"},
        {"Dog", "Park"}, {"Dog", "Park", "Snow", "Sun"},
    };
    vector<int> want = {0, 2, 0, 2, 3};
    for (size_t i = 0; i < stories.size(); i++) {
        CHECK_EQ(nb.matchPrefix(stories[i]), want[i]);
        nb.insert(stories[i]);
    }
    CHECK_EQ(nb.size(), 8);                         // 8 different beginnings
    CHECK_EQ(nb.matchPrefix({"DogPark"}), 0);       // one page "DogPark" is not Dog, Park
    CHECK_EQ(nb.matchPrefix({}), 0);
}

// Step 5: a full notebook erases the least recently used leaf
void testEvict() {
    Notebook nb(4);
    vector<Story> stories = {
        {"Dog", "Park", "Rain"}, {"Dog", "Park", "Snow"}, {"Cat", "Park"},
        {"Dog", "Park", "Rain"}, {"Cat", "Park"},
    };
    vector<int> want = {0, 2, 0, 2, 1};
    for (size_t i = 0; i < stories.size(); i++) {
        CHECK_EQ(nb.matchPrefix(stories[i]), want[i]);
        nb.insert(stories[i]);
        CHECK_EQ(nb.size() <= 4, true);
    }

    Notebook two(2);                                // the story is longer than the notebook
    two.insert({"Dog", "Park", "Rain"});
    CHECK_EQ(two.matchPrefix({"Dog", "Park", "Rain"}), 2);

    Notebook none(0);                               // no space at all
    none.insert({"Dog"});
    CHECK_EQ(none.size(), 0);
}

// Step 5: WHICH entry is erased. Repeated with many names, because the hash map keeps its entries
// in no fixed order: with one name, a wrong choice can still pass by luck.
void testEvictOrder() {
    for (int i = 0; i < 50; i++) {
        string n = to_string(i);

        Notebook tie(3);                            // all three were used in the same story
        tie.insert({"a" + n, "b" + n, "c" + n});
        tie.insert({"z" + n});
        CHECK_EQ(tie.matchPrefix({"a" + n, "b" + n, "c" + n}), 2);  // only the leaf c may go

        Notebook lru(3);
        lru.insert({"a" + n});
        lru.insert({"b" + n});
        lru.insert({"c" + n});
        lru.insert({"a" + n});                      // a is used again, so b is now the oldest
        lru.insert({"d" + n});
        CHECK_EQ(lru.matchPrefix({"a" + n}), 1);
        CHECK_EQ(lru.matchPrefix({"b" + n}), 0);    // b was erased
        CHECK_EQ(lru.matchPrefix({"c" + n}), 1);
        CHECK_EQ(lru.matchPrefix({"d" + n}), 1);
    }
}

// Step 8: an entry in use is never erased
void testInUse() {
    Notebook nb(3);
    Story dog = {"Dog", "Park", "Rain"}, cat = {"Cat"};
    nb.insert(dog);
    CHECK_EQ(nb.acquire(dog), 3);                   // hold all three
    nb.insert(cat);
    CHECK_EQ(nb.matchPrefix(cat), 0);               // no space: everything is in use
    CHECK_EQ(nb.matchPrefix(dog), 3);
    CHECK_EQ(nb.release(dog, 3), 0);                // 0 were missing
    nb.insert(cat);
    CHECK_EQ(nb.matchPrefix(cat), 1);               // now the last page of dog could go
    CHECK_EQ(nb.matchPrefix(dog), 2);
}

// Steps 9 and 11b: claim a page, compute it, share its notes
// STEP 15b: different texts with the same hash must never be mixed up
void testSameHash() {
    // 1) The old base 131: these two pages had the same hash
    Notebook old;
    old.insert({string("\x01\x83", 2)});
    CHECK_EQ(old.matchPrefix({string("\x02\x00", 2)}), 0);

    // 2) Thue-Morse: works against every odd base modulo 2^64. b is a with all letters swapped
    string a, b;
    for (int i = 0; i < 2048; i++) {
        int ones = 0;
        for (int x = i; x; x >>= 1) ones += x & 1;
        a += ones % 2 ? 'b' : 'a';
        b += ones % 2 ? 'a' : 'b';
    }
    extern unsigned long long addPage(unsigned long long val, const string& s);
    CHECK_EQ(addPage(0, a) == addPage(0, b), true);         // the hash alone cannot tell them apart

    Notebook nb;
    nb.insert({a, "x"});
    CHECK_EQ(nb.matchPrefix({a, "x"}), 2);
    CHECK_EQ(nb.matchPrefix({b, "x"}), 0);
    CHECK_EQ(nb.acquire({b, "x"}), 0);
    CHECK_EQ(nb.claimOrWait({b, "x"}, 0), Notebook::NOSPACE);
    nb.insert({b, "x", "y"});                               // must not touch the pages of a
    CHECK_EQ(nb.size(), 2);
    CHECK_EQ(nb.claimOrWait({a, "x"}, 0), Notebook::HIT);   // a still works
    CHECK_EQ(nb.release({a, "x"}, 1), 0);

    Notebook busy;                                          // a is still being computed: b must not wait for it
    CHECK_EQ(busy.claimOrWait({a}, 0), Notebook::MINE);
    CHECK_EQ(busy.claimOrWait({b}, 0), Notebook::NOSPACE);
    busy.finish({a}, 0, {1, 2, 3});
    CHECK_EQ(busy.release({a}, 1), 0);
}

void testClaim() {
    Notebook nb(10);
    Story dog = {"Dog", "Park"};
    CHECK_EQ(nb.claimOrWait(dog, 0), Notebook::MINE);   // new: I compute it
    CHECK_EQ(nb.matchPrefix(dog), 0);                   // not ready yet, so nobody may use it
    nb.finish(dog, 0, {1, 2, 3});
    CHECK_EQ(nb.matchPrefix(dog), 1);
    CHECK_EQ(nb.release(dog, 1), 0);

    CHECK_EQ(nb.claimOrWait(dog, 0), Notebook::HIT);    // the second user reuses it
    CHECK_EQ(nb.getNotes(dog, 0) == vector<uint8_t>({1, 2, 3}), true);

    CHECK_EQ(nb.claimOrWait(dog, 1), Notebook::MINE);   // computing page 1 fails
    nb.abandon(dog, 1);
    CHECK_EQ(nb.size(), 1);                             // it is gone
    CHECK_EQ(nb.claimOrWait(dog, 1), Notebook::MINE);   // and somebody can try again
    nb.finish(dog, 1);
    CHECK_EQ(nb.release(dog, 2), 0);

    Notebook none(0);
    CHECK_EQ(none.claimOrWait(dog, 0), Notebook::NOSPACE);
}

int main() {
    struct Test { const char* name; void (*run)(); };
    vector<Test> tests = {
        {"match prefix", testMatch},
        {"evict when full", testEvict},
        {"evict the right one", testEvictOrder},
        {"never evict in use", testInUse},
        {"claim, finish, abandon", testClaim},
        {"same hash, other text", testSameHash},
    };
    int bad = 0;
    for (auto& t : tests) {
        int before = failed;
        t.run();
        bool ok = failed == before;
        if (!ok) bad++;
        printf("%s  %s\n", ok ? "ok    " : "FAILED", t.name);
    }
    if (bad) printf("\n%d of %d tests FAILED\n", bad, (int)tests.size());
    else printf("\nall %d tests passed\n", (int)tests.size());
    return bad ? 1 : 0;                                 // 0 = passed, 1 = failed
}
