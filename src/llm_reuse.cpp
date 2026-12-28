// STEP 11a: answer several prompts and reuse the KV cache between them.
// Each prompt keeps the beginning it shares with the previous one and reads only the rest.
#include "llama.h"
#include <algorithm>
#include <chrono>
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

// How many tokens match from the start
static int commonPrefix(const vector<llama_token>& a, const vector<llama_token>& b) {
    int i = 0;
    while (i < (int)a.size() && i < (int)b.size() && a[i] == b[i]) i++;
    return i;
}

// The prompt is read in fixed blocks of this many tokens, and only full blocks are reused.
// Why: rounding inside the model depends on how tokens are grouped. With fixed blocks a token
// is always read in the same group, so the answer is the same with and without reuse.
const int BLOCK = 32;

struct Engine {
    llama_context* ctx;
    const llama_vocab* vocab;
    llama_sampler* smpl;
    llama_batch_ext* batch;
    vector<llama_token> cached;     // the last prompt: the tokens whose notes we may reuse
};

struct Result {
    bool ok = false;
    int reused = 0, read = 0;
    double prefillMs = 0;
    string answer;
};

// Forget everything: the model's notes AND our list of them
static void forget(Engine& e) {
    llama_memory_clear(llama_get_memory(e.ctx), true);
    e.cached.clear();
}

static Result ask(Engine& e, const string& prompt, int nPredict = 32) {
    Result r;
    vector<llama_token> toks = tokenize(e.vocab, prompt);
    int n = toks.size();
    if (n == 0 || n + nPredict > (int)llama_n_ctx(e.ctx)) {
        fprintf(stderr, "error: prompt is empty or too long (%d tokens)\n", n);
        return r;
    }

    // 1) keep the shared beginning, but always read at least the last token:
    //    the guess for the next word comes out only when a token is read
    int keep = min(commonPrefix(e.cached, toks), n - 1);
    keep = keep / BLOCK * BLOCK;    // round down to full blocks

    // 2) pop: erase the notes from position keep to the end
    if (!llama_memory_seq_rm(llama_get_memory(e.ctx), 0, keep, -1)) {
        forget(e);                  // could not erase only a part: start from zero
        keep = 0;
    }
    e.cached.resize(keep);

    // 3) push: read only the new tokens, block by block (PREFILL, the part we are making faster)
    auto t = Clock::now();
    for (int p = keep; p < n; p += BLOCK) {
        int count = min(BLOCK, n - p);
        fillBatch(e.batch, toks.data() + p, count, p);
        if (llama_process(e.ctx, LLAMA_PROCESS_TYPE_DECODE, e.batch)) {
            fprintf(stderr, "error: prefill failed\n");
            forget(e);
            return r;
        }
    }
    r.prefillMs = msSince(t);
    e.cached = toks;

    // 4) write the answer, one token at a time. These tokens are not added to cached:
    //    they are read one by one, not in blocks, so the next prompt must not reuse them.
    for (int i = 0; i < nPredict; i++) {
        llama_token next = llama_sampler_sample(e.smpl, e.ctx, -1);
        if (llama_vocab_is_eog(e.vocab, next)) break;
        r.answer += piece(e.vocab, next);
        fillBatch(e.batch, &next, 1, n + i);
        if (llama_process(e.ctx, LLAMA_PROCESS_TYPE_DECODE, e.batch)) {
            fprintf(stderr, "error: decode failed\n");
            forget(e);
            return r;
        }
    }
    r.ok = true;
    r.reused = keep;
    r.read = n - keep;
    return r;
}

static void show(const char* name, const Result& r) {
    printf("%-22s reused %4d  read %4d  prefill %6.0f ms\n", name, r.reused, r.read, r.prefillMs);
}

int main() {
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

    llama_context_params cp = llama_context_default_params();
    cp.n_ctx = 2048;                                       // one context, kept between prompts
    cp.n_batch = 2048;
    llama_context* ctx = llama_init_from_model(model, cp);
    if (!ctx) { fprintf(stderr, "error: cannot create context\n"); return 1; }

    llama_sampler* smpl = llama_sampler_chain_init(llama_sampler_chain_default_params());
    llama_sampler_chain_add(smpl, llama_sampler_init_greedy());

    Engine e{ctx, llama_model_get_vocab(model), smpl, llama_batch_ext_init(ctx), {}};

    // two questions about the same long document
    string doc;
    for (int i = 0; i < 40; i++) doc += "The shop sells red apples and green pears. ";
    string A = doc + "Question: What fruit is red? Answer:";
    string B = doc + "Question: What fruit is green? Answer:";

    Result fresh = ask(e, B);        // nothing cached: reads everything
    show("B, empty cache", fresh);
    forget(e);
    Result a = ask(e, A);            // also from zero
    show("A, empty cache", a);
    Result again = ask(e, B);        // shares the document with A
    show("B, after A", again);
    Result same = ask(e, B);         // whole prompt already known: reads only the last block
    show("B, repeated", same);

    bool allOk = fresh.ok && a.ok && again.ok && same.ok;
    bool equal = allOk && fresh.answer == again.answer && fresh.answer == same.answer;
    printf("\nanswer to A: \"%s\"\n", a.answer.c_str());
    printf("answer to B: \"%s\"\n", fresh.answer.c_str());
    printf("same answer with and without reuse: %s\n", equal ? "yes" : "NO");
    if (allOk && !equal) printf("  with reuse: \"%s\"\n  repeated:   \"%s\"\n", again.answer.c_str(), same.answer.c_str());

    llama_batch_ext_free(e.batch);
    llama_sampler_free(smpl);
    llama_free(ctx);
    llama_model_free(model);
    llama_backend_free();
    return equal ? 0 : 1;
}
