// STEP 10: run a small model with llama.cpp and answer one prompt.
// Greedy sampling, so the same prompt always gives the same answer (step 11 needs this).
#include "llama.h"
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

int main(int argc, char** argv) {
    string modelPath = "models/qwen2.5-0.5b-instruct-q4_k_m.gguf";
    string prompt = argc > 1 ? argv[1] : "The capital of France is";
    const int nPredict = 32;

    // llama.cpp prints a lot while loading: keep only errors
    llama_log_set([](ggml_log_level level, const char* text, void*) {
        if (level == GGML_LOG_LEVEL_ERROR) fputs(text, stderr);
    }, nullptr);
    llama_backend_init();

    // 1) load the model (once, slow)
    auto t0 = Clock::now();
    llama_model_params mp = llama_model_default_params();
    mp.n_gpu_layers = 0;                                   // CPU build
    llama_model* model = llama_model_load_from_file(modelPath.c_str(), mp);
    if (!model) { fprintf(stderr, "error: cannot load %s\n", modelPath.c_str()); return 1; }
    const llama_vocab* vocab = llama_model_get_vocab(model);
    double loadMs = msSince(t0);

    // 2) tokenize: the story cut into pages (tokens). First call with no buffer returns -count.
    int nPrompt = -llama_tokenize(vocab, prompt.c_str(), prompt.size(), nullptr, 0, true, true);
    vector<llama_token> toks(nPrompt);
    if (llama_tokenize(vocab, prompt.c_str(), prompt.size(), toks.data(), toks.size(), true, true) < 0) {
        fprintf(stderr, "error: tokenize failed\n"); return 1;
    }

    // 3) context = holds the KV cache (the notebook) for this conversation
    llama_context_params cp = llama_context_default_params();
    cp.n_ctx = nPrompt + nPredict;
    cp.n_batch = nPrompt;                                  // whole prompt in one call
    llama_context* ctx = llama_init_from_model(model, cp);
    if (!ctx) { fprintf(stderr, "error: cannot create context\n"); return 1; }

    llama_sampler* smpl = llama_sampler_chain_init(llama_sampler_chain_default_params());
    llama_sampler_chain_add(smpl, llama_sampler_init_greedy());
    llama_batch_ext* batch = llama_batch_ext_init(ctx);

    // 4) PREFILL: read every prompt token at once and fill the KV cache. Step 11 skips this part.
    auto t1 = Clock::now();
    fillBatch(batch, toks.data(), nPrompt, 0);
    if (llama_process(ctx, LLAMA_PROCESS_TYPE_DECODE, batch)) { fprintf(stderr, "error: prefill failed\n"); return 1; }
    double prefillMs = msSince(t1);

    // 5) DECODE: one new token at a time; each one reads the KV cache and adds itself to it
    auto t2 = Clock::now();
    string answer;
    int nGen = 0;
    llama_pos pos = nPrompt;
    for (; nGen < nPredict; nGen++) {
        llama_token next = llama_sampler_sample(smpl, ctx, -1);
        if (llama_vocab_is_eog(vocab, next)) break;        // model says "the end"
        answer += piece(vocab, next);
        fillBatch(batch, &next, 1, pos++);
        if (llama_process(ctx, LLAMA_PROCESS_TYPE_DECODE, batch)) { fprintf(stderr, "error: decode failed\n"); return 1; }
    }
    double genMs = msSince(t2);

    printf("prompt:        \"%s\"\n", prompt.c_str());
    printf("prompt tokens: %d\n", nPrompt);
    printf("load:          %.0f ms\n", loadMs);
    printf("prefill:       %.0f ms  (%.1f ms per token)\n", prefillMs, prefillMs / nPrompt);
    printf("answer:        \"%s\"\n", answer.c_str());
    printf("generated:     %d tokens, %.1f tok/s\n", nGen, nGen / (genMs / 1000.0));

    llama_batch_ext_free(batch);
    llama_sampler_free(smpl);
    llama_free(ctx);
    llama_model_free(model);
    llama_backend_free();
    return 0;
}
