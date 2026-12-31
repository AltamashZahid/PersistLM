// STEP 11b: the real model + the Notebook. STEP 11c: + many workers, each with its own desk.
// The Notebook keeps the model's notes (KV cache) for many prompts, one page = one block of tokens.
// The desk = the model's own KV cache. The shelf = the Notebook.
#include "llama.h"
#include "notebook.h"
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <queue>
#include <string>
#include <thread>
#include <vector>
using namespace std;
using Clock = chrono::steady_clock;

static double msSince(Clock::time_point t) {
    return chrono::duration<double, milli>(Clock::now() - t).count();
}

// Put tokens at positions pos0, pos0+1, ... in sequence 0. Only the last one needs logits.
static void fillBatch(llama_batch_ext* batch, const llama_token* toks, int n, llama_pos pos0) {
    llama_batch_ext_clear(batch);
    for (int i = 0; i < n; i++) {
        int idx = llama_batch_ext_add_token(batch, 0, toks[i]);
        llama_pos pos = pos0 + i;
        llama_batch_ext_set_pos(batch, idx, &pos);
    }
    llama_batch_ext_set_output_logits(batch, n - 1, true);
}

static string piece(const llama_vocab* vocab, llama_token t) {
    char buf[128];
    int n = llama_token_to_piece(vocab, t, buf, sizeof(buf), 0, true);
    return n < 0 ? string() : string(buf, n);
}

// Cut text into tokens (the pages). The first call has no buffer and returns -count.
static vector<llama_token> tokenize(const llama_vocab* vocab, const string& text) {
    int n = -llama_tokenize(vocab, text.c_str(), text.size(), nullptr, 0, true, true);
    vector<llama_token> toks(n);
    llama_tokenize(vocab, text.c_str(), text.size(), toks.data(), toks.size(), true, true);
    return toks;
}

// Tokens are always read in fixed blocks, so the answer is the same with and without reuse (see 11a).
const int BLOCK = 32;
const llama_seq_id DESK = 0;        // the prompt being answered
const llama_seq_id SPARE = 1;       // llama.cpp saves only whole sequences: we copy one block here first

struct Engine {
    llama_context* ctx;
    const llama_vocab* vocab;
    llama_sampler* smpl;
    llama_batch_ext* batch;
};

struct Result {
    bool ok = false;
    int reused = 0, read = 0;       // tokens
    int pagesRead = 0;              // STEP 11c: full pages the model had to read
    double prefillMs = 0;           // loading notes + reading the rest
    string answer;
};

// desk -> shelf: the notes of the block that starts at token pos
static vector<uint8_t> saveBlock(Engine& e, int pos) {
    llama_memory_t mem = llama_get_memory(e.ctx);
    llama_memory_seq_cp(mem, DESK, SPARE, pos, pos + BLOCK);
    vector<uint8_t> notes(llama_state_seq_get_size(e.ctx, SPARE));
    size_t got = llama_state_seq_get_data(e.ctx, notes.data(), notes.size(), SPARE);
    llama_memory_seq_rm(mem, SPARE, -1, -1);
    notes.resize(got);              // empty = failed
    return notes;
}

// shelf -> desk
static bool loadBlock(Engine& e, int pos, const vector<uint8_t>& notes) {
    llama_memory_t mem = llama_get_memory(e.ctx);
    bool ok = !notes.empty() && llama_state_seq_set_data(e.ctx, notes.data(), notes.size(), SPARE) > 0;
    if (ok) llama_memory_seq_cp(mem, SPARE, DESK, pos, pos + BLOCK);
    llama_memory_seq_rm(mem, SPARE, -1, -1);
    return ok;
}

// The model reads count tokens starting at pos
static bool readTokens(Engine& e, const llama_token* toks, int count, int pos) {
    fillBatch(e.batch, toks, count, pos);
    return llama_process(e.ctx, LLAMA_PROCESS_TYPE_DECODE, e.batch) == 0;
}

// Cut the prompt into pages for the Notebook: full blocks only.
// At least one token is left over: the guess for the next word comes out only when a token is read.
static vector<string> makePages(const vector<llama_token>& toks) {
    vector<string> pages;
    for (size_t p = 0; p + BLOCK < toks.size(); p += BLOCK)
        pages.push_back(string((const char*)&toks[p], BLOCK * sizeof(llama_token)));
    return pages;
}

static Result ask(Engine& e, Notebook& nb, const string& prompt, int nPredict = 32) {
    Result r;
    vector<llama_token> toks = tokenize(e.vocab, prompt);
    int n = toks.size();
    if (n == 0 || n + nPredict + BLOCK > (int)llama_n_ctx(e.ctx)) {
        fprintf(stderr, "error: prompt is empty or too long (%d tokens)\n", n);
        return r;
    }
    vector<string> pages = makePages(toks);
    int nPages = pages.size();

    auto t = Clock::now();
    llama_memory_clear(llama_get_memory(e.ctx), true);     // empty desk

    // 1) every full page: load its notes, or read it and keep its notes
    int held = 0;                   // pages 0..held-1 are pinned by me
    bool ok = true, saving = true;
    for (int i = 0; i < nPages && ok; i++) {
        int pos = i * BLOCK;
        Notebook::Claim c = saving ? nb.claimOrWait(pages, i) : Notebook::NOSPACE;
        if (c == Notebook::HIT) {
            held++;
            if (loadBlock(e, pos, nb.getNotes(pages, i))) { r.reused += BLOCK; continue; }
        }
        if (c == Notebook::NOSPACE) saving = false;        // the rest is read but not kept
        ok = readTokens(e, &toks[pos], BLOCK, pos);
        r.read += BLOCK;
        r.pagesRead++;
        if (c != Notebook::MINE) continue;
        vector<uint8_t> notes;
        if (ok) notes = saveBlock(e, pos);
        if (notes.empty()) { nb.abandon(pages, i); saving = false; continue; }
        nb.finish(pages, i, move(notes));
        held++;
    }
    nb.release(pages, held);        // the notes are on the desk now: the shelf copy may go

    // 2) the last few tokens are always read
    int tail = nPages * BLOCK;
    if (ok) ok = readTokens(e, &toks[tail], n - tail, tail);
    r.read += n - tail;
    if (!ok) { fprintf(stderr, "error: prefill failed\n"); return r; }
    r.prefillMs = msSince(t);

    // 3) write the answer, one token at a time
    for (int i = 0; i < nPredict; i++) {
        llama_token next = llama_sampler_sample(e.smpl, e.ctx, -1);
        if (llama_vocab_is_eog(e.vocab, next)) break;
        r.answer += piece(e.vocab, next);
        if (!readTokens(e, &next, 1, n + i)) { fprintf(stderr, "error: decode failed\n"); return r; }
    }
    r.ok = true;
    return r;
}

static string repeat(const string& s, int times) {
    string out;
    for (int i = 0; i < times; i++) out += s;
    return out;
}

// STEP 11c: one desk. All desks share the same model, which is loaded only once.
static bool openDesk(Engine& e, llama_model* model, int modelThreads) {
    llama_context_params cp = llama_context_default_params();
    cp.n_ctx = 2048;
    cp.n_batch = 2048;
    cp.n_seq_max = 2;                                      // DESK and SPARE
    cp.kv_unified = true;                                  // both share one cache, so copying is free
    cp.n_threads = modelThreads;                           // writing the answer
    cp.n_threads_batch = modelThreads;                     // reading the prompt
    e.ctx = llama_init_from_model(model, cp);
    if (!e.ctx) return false;
    e.vocab = llama_model_get_vocab(model);
    e.smpl = llama_sampler_chain_init(llama_sampler_chain_default_params());
    llama_sampler_chain_add(e.smpl, llama_sampler_init_greedy());
    e.batch = llama_batch_ext_init(e.ctx);
    return true;
}

static void closeDesk(Engine& e) {
    llama_batch_ext_free(e.batch);
    llama_sampler_free(e.smpl);
    llama_free(e.ctx);
}

struct Test { const char* name; string prompt; string expected; };

// STEP 11c: total requests, answered by several workers sharing one Notebook
struct RunResult { bool ok = false; double totalMs = 0, avgMs = 0; int pagesRead = 0, wrong = 0; };

static RunResult runWorkers(llama_model* model, const vector<Test>& tests, int total, int nWorkers, int modelThreads) {
    RunResult out;
    vector<Engine> desks(nWorkers);                        // one desk per worker
    for (int i = 0; i < nWorkers; i++) {
        if (!openDesk(desks[i], model, modelThreads)) {
            fprintf(stderr, "error: cannot open desk %d\n", i + 1);
            for (int j = 0; j < i; j++) closeDesk(desks[j]);
            return out;
        }
    }

    Notebook nb(100);                                      // shared by all workers, locks itself
    queue<int> q;                                          // which test to answer, guarded by m
    bool closed = false;                                   // guarded by m
    mutex m;
    condition_variable cv;
    mutex outM;                                            // guards out
    auto start = Clock::now();

    // the same loop as in main.cpp, but ask() uses the real model
    auto work = [&](int id) {
        while (true) {
            int k;
            {
                unique_lock<mutex> lock(m);
                cv.wait(lock, [&] { return !q.empty() || closed; });
                if (q.empty()) return;                     // closed and nothing left
                k = q.front();
                q.pop();
            }
            Result r = ask(desks[id], nb, tests[k].prompt);
            lock_guard<mutex> lock(outM);
            out.avgMs += msSince(start) / total;           // all requests arrive at the start
            out.pagesRead += r.pagesRead;
            if (!r.ok || r.answer != tests[k].expected) out.wrong++;
        }
    };

    vector<thread> workers;
    for (int i = 0; i < nWorkers; i++) workers.push_back(thread(work, i));
    {
        lock_guard<mutex> lock(m);
        for (int i = 0; i < total; i++) q.push(i % tests.size());
        closed = true;
    }
    cv.notify_all();
    for (auto& w : workers) w.join();

    out.totalMs = msSince(start);
    out.ok = true;
    for (auto& d : desks) closeDesk(d);
    return out;
}

int main(int argc, char** argv) {
    int rounds = argc > 1 ? max(1, atoi(argv[1])) : 2;     // each setup is timed this many times, best counts
    string modelPath = "models/qwen2.5-0.5b-instruct-q4_k_m.gguf";

    // llama.cpp prints a lot while loading: keep only errors
    llama_log_set([](ggml_log_level level, const char* text, void*) {
        if (level == GGML_LOG_LEVEL_ERROR) fputs(text, stderr);
    }, nullptr);
    llama_backend_init();

    llama_model_params mp = llama_model_default_params();
    mp.n_gpu_layers = 0;                                   // CPU build
    llama_model* model = llama_model_load_from_file(modelPath.c_str(), mp);
    if (!model) { fprintf(stderr, "error: cannot load %s\n", modelPath.c_str()); return 1; }

    string X = repeat("The shop sells red apples and green pears. ", 40);
    string Y = repeat("The train leaves at nine and arrives at noon. ", 40);
    vector<Test> tests = {
        {"X, question 1", X + "Question: What fruit is red? Answer:", ""},
        {"Y, question 1", Y + "Question: When does the train leave? Answer:", ""},
        {"X, question 2", X + "Question: What fruit is green? Answer:", ""},    // X again, after Y
        {"Y, question 2", Y + "Question: When does the train arrive? Answer:", ""},
    };
    bool allOk = true;

    // STEP 11b check: one user at a time
    Engine e;
    if (!openDesk(e, model, 2)) { fprintf(stderr, "error: cannot create context\n"); return 1; }

    printf("One user, without the Notebook\n");
    Notebook none(0);                                      // no space: never reuses anything
    for (auto& t : tests) {
        Result r = ask(e, none, t.prompt);
        allOk = allOk && r.ok;
        t.expected = r.answer;                             // the right answer to compare with
        printf("%-15s reused %4d  read %4d  prefill %6.0f ms\n", t.name, r.reused, r.read, r.prefillMs);
    }
    printf("\nOne user, with the Notebook\n");
    Notebook big(100);
    for (auto& t : tests) {
        Result r = ask(e, big, t.prompt);
        bool same = r.ok && r.answer == t.expected;
        allOk = allOk && same;
        printf("%-15s reused %4d  read %4d  prefill %6.0f ms  same answer: %s\n",
               t.name, r.reused, r.read, r.prefillMs, same ? "yes" : "NO");
    }
    closeDesk(e);

    // STEP 11c: many users. Every setup answers the same 20 prompts, starting with an empty Notebook.
    const int total = 20;
    int uniquePages = big.size();                          // pages in X and Y together
    struct Setup { int workers, threads; };
    vector<Setup> setups = {{4, 2}, {2, 2}, {1, 4}};
    printf("\n%d prompts at once, best of %d\n", total, rounds);
    printf("workers x threads   total     average wait   pages read   wrong\n");
    for (auto& s : setups) {
        RunResult best;
        for (int k = 0; k < rounds; k++) {
            RunResult r = runWorkers(model, tests, total, s.workers, s.threads);
            allOk = allOk && r.ok && r.wrong == 0 && r.pagesRead == uniquePages;
            if (!best.ok || (r.ok && r.totalMs < best.totalMs)) best = r;
        }
        printf("%7d x %-7d %6.1f s  %9.1f s   %6d/%d   %6d\n", s.workers, s.threads,
               best.totalMs / 1000, best.avgMs / 1000, best.pagesRead, uniquePages, best.wrong);
        fflush(stdout);
    }

    printf("\nall answers correct, every page read once: %s\n", allOk ? "yes" : "NO");
    llama_model_free(model);
    llama_backend_free();
    return allOk ? 0 : 1;
}
