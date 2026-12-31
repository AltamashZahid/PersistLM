// STEP 13: is loading notes from the SSD faster than letting the model read the text again?
// For prompts of 32 ... 1024 tokens:
//   model = the model reads the prompt
//   warm  = notes come from the file, but Windows still has the file in RAM
//   cold  = the file is thrown out of RAM first, so the notes really come from the SSD
// Every time is the full wait until the prompt is on the desk. The answers must be the same.
#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif
#include "disk_store.h"
#include "engine.h"
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>
using namespace std;
using Clock = chrono::steady_clock;

const char* DIR = "build/ssd_test_db";
const int MODEL_THREADS = 2;        // same as one worker of the server
const int TRIES = 5;                // we keep the middle one
const int ANSWER = 16;              // tokens to compare

static double msSince(Clock::time_point t) {
    return chrono::duration<double, milli>(Clock::now() - t).count();
}

static double middle(vector<double> v) {
    sort(v.begin(), v.end());
    return v[v.size() / 2];
}

// Ask the system to forget its RAM copy of a file. Nobody may have the file open.
static bool dropFromRam(const string& path) {
#ifdef _WIN32
    // Opening a file with NO_BUFFERING makes Windows drop the copy it keeps in RAM.
    HANDLE h = CreateFileA(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_NO_BUFFERING, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    CloseHandle(h);
    return true;
#else
    int fd = open(path.c_str(), O_RDONLY);
    if (fd < 0) return false;
    bool ok = fsync(fd) == 0 && posix_fadvise(fd, 0, 0, POSIX_FADV_DONTNEED) == 0;
    close(fd);
    return ok;
#endif
}

// A prompt of exactly `want` tokens. The number at the start makes every prompt different from page 1 on.
static string makePrompt(Engine& e, int want) {
    const char* words[] = {" the", " dog", " ran", " to", " a", " big", " park", " and", " saw", " one", " red", " ball"};
    auto count = [&](const string& s) { return -llama_tokenize(e.vocab, s.c_str(), (int)s.size(), nullptr, 0, true, true); };
    string s = to_string(want) + " times:";
    for (int i = 0; count(s) < want; i++) s += words[(i * 7 + i / 5) % 12];
    return count(s) == want ? s : string();
}

// The key on disk: ALL pages up to and including page i
static string prefixOf(const vector<string>& pages, int i) {
    string s;
    for (int j = 0; j <= i; j++) s += pages[j];
    return s;
}

struct Load { bool ok = false; double diskMs = 0, totalMs = 0; string answer; };

// Disk -> a new Notebook -> desk. This is what the server will do after a restart (14b).
static Load loadAndAsk(Engine& e, DiskStore& disk, const string& prompt, const vector<string>& pages) {
    Load out;
    Notebook nb;
    auto t = Clock::now();
    for (int i = 0; i < (int)pages.size(); i++) {
        vector<uint8_t> notes;
        if (nb.claimOrWait(pages, i) != Notebook::MINE || !disk.load(prefixOf(pages, i), notes)) return out;
        nb.finish(pages, i, move(notes));
    }
    out.diskMs = msSince(t);
    Result r = ask(e, nb, prompt, ANSWER);
    out.ok = r.ok && r.pagesRead == 0;              // the model must not have read any full page
    out.totalMs = out.diskMs + r.prefillMs;
    out.answer = r.answer;
    return out;
}

int main() {
    llama_model* model = loadModel("models/qwen2.5-0.5b-instruct-q4_k_m.gguf");
    if (!model) return 1;
    Engine e;
    if (!openDesk(e, model, MODEL_THREADS)) { fprintf(stderr, "error: cannot open a desk\n"); return 1; }

    filesystem::remove_all(DIR);
    filesystem::create_directories(DIR);
    const string file = string(DIR) + "/data.db";
    { Notebook nb; ask(e, nb, "Hello, how are you today?", 4); }    // warm up the model: the first run is slower

    printf("One user, %d model threads, middle of %d tries, times in ms\n\n", MODEL_THREADS, TRIES);
    printf("tokens  pages     model  |  SSD warm  (disk)  |  SSD cold  (disk)  | cold wins by  same answer\n");
    bool allSame = true, allWin = true;
    for (int blocks : {1, 2, 4, 8, 16, 32}) {
        // one more token than full pages: the last token is always read by the model
        string prompt = makePrompt(e, blocks * 32 + 1);
        if (prompt.empty()) { fprintf(stderr, "error: cannot make the prompt\n"); return 1; }
        vector<string> pages = promptPages(e, prompt);

        // A) the model reads everything
        vector<double> model_, warm, warmDisk, cold, coldDisk;
        string answer;
        for (int t = 0; t < TRIES; t++) {
            Notebook nb;
            Result r = ask(e, nb, prompt, ANSWER);
            if (!r.ok || r.pagesRead != blocks) { fprintf(stderr, "error: the model failed\n"); return 1; }
            model_.push_back(r.prefillMs);
            answer = r.answer;
            if (t > 0) continue;
            DiskStore disk(DIR, "qwen");            // closed at the end of this block, so all is in the file
            for (int i = 0; i < blocks; i++)
                if (!disk.save(prefixOf(pages, i), nb.getNotes(pages, i))) { fprintf(stderr, "error: cannot save\n"); return 1; }
        }

        // B) the notes come from the disk. A new DiskStore every time, or PersistKV's own RAM copy would help.
        bool same = true;
        for (int t = 0; t < TRIES; t++) {
            for (bool isCold : {true, false}) {
                if (isCold && !dropFromRam(file)) { fprintf(stderr, "error: cannot drop the file from RAM\n"); return 1; }
                DiskStore disk(DIR, "qwen");
                Load l = loadAndAsk(e, disk, prompt, pages);
                if (!l.ok) { fprintf(stderr, "error: loading failed\n"); return 1; }
                (isCold ? cold : warm).push_back(l.totalMs);
                (isCold ? coldDisk : warmDisk).push_back(l.diskMs);
                if (l.answer != answer) same = false;
            }
        }
        double m = middle(model_), c = middle(cold);
        allSame = allSame && same;
        allWin = allWin && c < m;
        printf("%6d  %5d  %8.1f  |  %8.1f  %6.1f  |  %8.1f  %6.1f  |  %9.1fx  %s\n", blocks * 32 + 1, blocks, m,
               middle(warm), middle(warmDisk), c, middle(coldDisk), m / c, same ? "yes" : "NO");
        fflush(stdout);
    }
    printf("\nfile size: %.1f MB for 63 pages\n", filesystem::file_size(file) / 1e6);
    printf("all answers the same: %s\ncold SSD faster at every length: %s\n", allSame ? "yes" : "NO", allWin ? "yes" : "NO");

    closeDesk(e);
    freeModel(model);
    filesystem::remove_all(DIR);
    return allSame ? 0 : 1;
}
