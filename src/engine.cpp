#include "engine.h"
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <string>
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

string piece(const llama_vocab* vocab, llama_token t) {
    char buf[128];
    int n = llama_token_to_piece(vocab, t, buf, sizeof(buf), 0, true);
    return n < 0 ? string() : string(buf, n);
}

// Cut text into tokens (the pages). The first call has no buffer and returns -count.
vector<llama_token> tokenize(const llama_vocab* vocab, const string& text) {
    int n = -llama_tokenize(vocab, text.c_str(), text.size(), nullptr, 0, true, true);
    vector<llama_token> toks(n);
    llama_tokenize(vocab, text.c_str(), text.size(), toks.data(), toks.size(), true, true);
    return toks;
}

// Tokens are always read in fixed blocks, so the answer is the same with and without reuse (see 11a).
const llama_seq_id DESK = 0;        // the prompt being answered
const llama_seq_id SPARE = 1;       // llama.cpp saves only whole sequences: we copy one block here first

// desk -> shelf: the notes of the block that starts at token pos
vector<uint8_t> saveBlock(llama_context* ctx, llama_seq_id seq, llama_seq_id spare, int pos) {
    llama_memory_t mem = llama_get_memory(ctx);
    llama_memory_seq_cp(mem, seq, spare, pos, pos + BLOCK);
    vector<uint8_t> notes(llama_state_seq_get_size(ctx, spare));
    size_t got = llama_state_seq_get_data(ctx, notes.data(), notes.size(), spare);
    llama_memory_seq_rm(mem, spare, -1, -1);
    notes.resize(got);              // empty = failed
    return notes;
}

// shelf -> desk
bool loadBlock(llama_context* ctx, llama_seq_id seq, llama_seq_id spare, int pos, const vector<uint8_t>& notes) {
    llama_memory_t mem = llama_get_memory(ctx);
    bool ok = !notes.empty() && llama_state_seq_set_data(ctx, notes.data(), notes.size(), spare) > 0;
    if (ok) llama_memory_seq_cp(mem, spare, seq, pos, pos + BLOCK);
    llama_memory_seq_rm(mem, spare, -1, -1);
    return ok;
}

// The model reads count tokens starting at pos
static bool readTokens(Engine& e, const llama_token* toks, int count, int pos) {
    fillBatch(e.batch, toks, count, pos);
    return llama_process(e.ctx, LLAMA_PROCESS_TYPE_DECODE, e.batch) == 0;
}

// Cut the prompt into pages for the Notebook: full blocks only.
// At least one token is left over: the guess for the next word comes out only when a token is read.
vector<string> makePages(const vector<llama_token>& toks) {
    vector<string> pages;
    for (size_t p = 0; p + BLOCK < toks.size(); p += BLOCK)
        pages.push_back(string((const char*)&toks[p], BLOCK * sizeof(llama_token)));
    return pages;
}

vector<string> promptPages(const Engine& e, const string& prompt) {    // STEP 13
    return makePages(tokenize(e.vocab, prompt));
}

Result ask(Engine& e, Notebook& nb, const string& prompt, int nPredict, const OnPiece& onPiece, DiskStore* disk) {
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

    // 1) every full page: RAM, then SSD, then the model
    string prefix;                  // STEP 14b: all pages up to this one = the key on disk
    vector<string> prefixes;        // STEP 14c: the key of every page
    int held = 0;                   // pages 0..held-1 are pinned by me
    bool ok = true, saving = true, marked = false;
    for (int i = 0; i < nPages && ok; i++) {
        int pos = i * BLOCK;
        prefix += pages[i];
        prefixes.push_back(prefix);
        Notebook::Claim c = saving ? nb.claimOrWait(pages, i) : Notebook::NOSPACE;
        if (c == Notebook::HIT) {
            held++;
            if (loadBlock(e.ctx, DESK, SPARE, pos, nb.getNotes(pages, i))) { r.reused += BLOCK; continue; }
        }
        if (c == Notebook::NOSPACE) saving = false;        // the rest is read but not kept

        // STEP 14b: not in RAM. If I claimed it, the others wait for me, so the SSD is read only once.
        vector<uint8_t> notes;
        if (c != Notebook::HIT && disk && disk->load(prefix, notes) && loadBlock(e.ctx, DESK, SPARE, pos, notes)) {
            r.reused += BLOCK;
            r.fromDisk += BLOCK;
            if (c == Notebook::MINE) { nb.finish(pages, i, move(notes)); held++; }
            continue;
        }

        ok = readTokens(e, &toks[pos], BLOCK, pos);
        r.read += BLOCK;
        r.pagesRead++;
        if (c != Notebook::MINE) continue;
        notes.clear();
        if (ok) notes = saveBlock(e.ctx, DESK, SPARE, pos);
        if (notes.empty()) { nb.abandon(pages, i); saving = false; continue; }
        nb.finish(pages, i, notes);                        // first wake the others: they only need RAM
        held++;
        if (disk && !marked) {                             // STEP 14c: my earlier pages are in use now. Say so before
            disk->used(prefixes);                          // saving, or the new page could push them out
            marked = true;
        }
        if (disk) disk->save(prefix, notes);               // STEP 14b: then the slower SSD
    }
    nb.release(pages, held);        // the notes are on the desk now: the shelf copy may go
    if (disk) disk->used(prefixes); // STEP 14c: also pages found in RAM, or popular pages would look old on disk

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
        string text = piece(e.vocab, next);
        r.answer += text;
        if (onPiece && !onPiece(text, r)) break;           // STEP 12c: the visitor left
        if (!readTokens(e, &next, 1, n + i)) { fprintf(stderr, "error: decode failed\n"); return r; }
    }
    r.ok = true;
    return r;
}

// STEP 11c: one desk. All desks share the same model, which is loaded only once.
bool openDesk(Engine& e, llama_model* model, int modelThreads) {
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

void closeDesk(Engine& e) {
    llama_batch_ext_free(e.batch);
    llama_sampler_free(e.smpl);
    llama_free(e.ctx);
}

llama_model* loadModel(const string& modelPath) {
    // llama.cpp prints a lot while loading: keep only errors
    llama_log_set([](ggml_log_level level, const char* text, void*) {
        if (level == GGML_LOG_LEVEL_ERROR) fputs(text, stderr);
    }, nullptr);
    llama_backend_init();

    llama_model_params mp = llama_model_default_params();
    mp.n_gpu_layers = 0;                                   // CPU build
    llama_model* model = llama_model_load_from_file(modelPath.c_str(), mp);
    if (!model) fprintf(stderr, "error: cannot load %s\n", modelPath.c_str());
    return model;
}

void freeModel(llama_model* model) {
    llama_model_free(model);
    llama_backend_free();
}
