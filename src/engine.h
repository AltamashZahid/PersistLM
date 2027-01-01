#pragma once
// The real model + the Notebook. Used by llm_notebook.cpp (test) and server.cpp.
// The Notebook keeps the model's notes (KV cache) for many prompts, one page = one block of tokens.
// The desk = the model's own KV cache. The shelf = the Notebook.
#include "disk_store.h"
#include "llama.h"
#include "notebook.h"
#include <functional>
#include <string>
#include <vector>

// One desk. A desk may be used by only one thread at a time.
struct Engine {
    llama_context* ctx;
    const llama_vocab* vocab;
    llama_sampler* smpl;
    llama_batch_ext* batch;
};

// What ask() gives back
struct Result {
    bool ok = false;
    int reused = 0, read = 0;       // tokens
    int fromDisk = 0;               // STEP 14b: how many of the reused tokens came from the SSD
    int pagesRead = 0;              // STEP 11c: full pages the model had to read
    double prefillMs = 0;           // loading notes + reading the rest
    std::string answer;
};

llama_model* loadModel(const std::string& path);               // once, slow. nullptr = failed
void freeModel(llama_model* model);

bool openDesk(Engine& e, llama_model* model, int modelThreads); // all desks share one model
void closeDesk(Engine& e);

// Small pieces that ask() and the Batcher (batcher.h) share
const int BLOCK = 32;                                           // tokens in one page
std::vector<llama_token> tokenize(const llama_vocab* vocab, const std::string& text);
std::vector<std::string> makePages(const std::vector<llama_token>& toks);
std::string piece(const llama_vocab* vocab, llama_token t);
// The notes of one page, out of or into sequence seq. spare = an empty sequence used on the way.
std::vector<uint8_t> saveBlock(llama_context* ctx, llama_seq_id seq, llama_seq_id spare, int pos);
bool loadBlock(llama_context* ctx, llama_seq_id seq, llama_seq_id spare, int pos, const std::vector<uint8_t>& notes);

// STEP 13: the pages ask() will use for this prompt (full blocks only)
std::vector<std::string> promptPages(const Engine& e, const std::string& prompt);

// STEP 12c: called after every new token with its text and the result so far. false = stop writing.
using OnPiece = std::function<bool(const std::string& text, const Result& soFar)>;

// Answer one prompt, reusing every page the Notebook already has.
// STEP 14b: with a disk, look in RAM (Notebook), then on the SSD, and only then let the model read.
Result ask(Engine& e, Notebook& nb, const std::string& prompt, int nPredict = 32, const OnPiece& onPiece = nullptr,
           DiskStore* disk = nullptr);
