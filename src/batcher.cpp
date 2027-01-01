#include "batcher.h"
#include <chrono>
#include <cstdio>
using namespace std;
using Clock = chrono::steady_clock;

const int SEAT_TOKENS = 2048;       // the longest question + answer of one person

static double msSince(Clock::time_point t) {
    return chrono::duration<double, milli>(Clock::now() - t).count();
}

Batcher::Batcher(llama_model* model, Notebook& notebook, DiskStore* diskStore, int nSeats, int threads, bool exactMode)
    : seats(nSeats), nb(notebook), disk(diskStore), exact(exactMode) {
    llama_context_params cp = llama_context_default_params();
    cp.n_ctx = nSeats * SEAT_TOKENS + BLOCK;
    cp.n_batch = SEAT_TOKENS;
    cp.n_seq_max = nSeats + 1;                      // one more: the spare one for saveBlock and loadBlock
    cp.kv_unified = true;                           // all share one cache, so copying a page is free
    cp.n_threads = threads;
    cp.n_threads_batch = threads;
    ctx = llama_init_from_model(model, cp);
    if (!ctx) return;
    vocab = llama_model_get_vocab(model);
    smpl = llama_sampler_chain_init(llama_sampler_chain_default_params());
    llama_sampler_chain_add(smpl, llama_sampler_init_greedy());
    batch = llama_batch_ext_init(ctx);
}

Batcher::~Batcher() {
    if (!ctx) return;
    for (int i = 0; i < (int)seats.size(); i++) if (seats[i]) leave(i, false);
    llama_batch_ext_free(batch);
    llama_sampler_free(smpl);
    llama_free(ctx);
}

int Batcher::freeSeats() const {
    int n = 0;
    for (auto& p : seats) if (!p) n++;
    return n;
}

// Put one token in the next model step. wantNext = I need the guess for the word after it.
void Batcher::add(llama_token t, int seat, int pos, bool wantNext, vector<int>* index) {
    int i = llama_batch_ext_add_token(batch, seat, t);
    llama_pos p = pos;
    llama_batch_ext_set_pos(batch, i, &p);
    if (wantNext) llama_batch_ext_set_output_logits(batch, i, true);
    if (index) index->push_back(i);
}

bool Batcher::run() { return llama_process(ctx, LLAMA_PROCESS_TYPE_DECODE, batch) == 0; }

void Batcher::sit(Order order) {
    unique_ptr<Person> p(new Person);
    p->order = move(order);
    p->toks = tokenize(vocab, p->order.prompt);
    int n = p->toks.size();
    if (n == 0 || n + p->order.nPredict + BLOCK > SEAT_TOKENS) {
        fprintf(stderr, "error: prompt is empty or too long (%d tokens)\n", n);
        p->order.onEnd(p->r);
        return;
    }
    p->pages = makePages(p->toks);
    string prefix;
    for (auto& page : p->pages) { prefix += page; p->prefixes.push_back(prefix); }
    // STEP 18: who reads next? The smallest "pages left - turns waited". Each turn lowers it by 1 for everybody:
    // the reader has one page less, the others waited one turn more. So the order never changes, and one fixed
    // number is enough. Short questions go first, but a long one is overtaken only by people who come in time.
    p->due = turn + (long long)p->pages.size() - nb.matchPrefix(p->pages);     // pages in RAM cost no turn
    for (auto& seat : seats) if (!seat) { seat = move(p); return; }
}

// One turn of the loop. Nobody who is writing waits longer than the reading of one page.
void Batcher::step() {
    for (int i = 0; i < (int)seats.size(); i++)
        if (seats[i] && seats[i]->order.gone && seats[i]->order.gone()) leave(i, false);

    int reader = -1;
    vector<int> writers;
    for (int i = 0; i < (int)seats.size(); i++) {
        if (!seats[i]) continue;
        if (seats[i]->writing) writers.push_back(i);
        else if (reader < 0 || seats[i]->due < seats[reader]->due) reader = i;
    }
    if (reader >= 0) { readSome(reader); turn++; }
    if (exact) for (int w : writers) writeOne({w});
    else if (!writers.empty()) writeOne(writers);
}

// The same rules as in ask(): RAM, then SSD, then the model. Known pages are quick, so take all of them,
// but stop after one page that the model had to read. Pages are read alone, so the saved notes are exact.
void Batcher::readSome(int seat) {
    Person& p = *seats[seat];
    auto t = Clock::now();
    int nPages = p.pages.size();
    while (p.page < nPages) {
        int i = p.page, pos = i * BLOCK;
        Notebook::Claim c = p.saving ? nb.claimOrWait(p.pages, i) : Notebook::NOSPACE;
        if (c == Notebook::HIT) {
            p.held++;
            if (loadBlock(ctx, seat, seats.size(), pos, nb.getNotes(p.pages, i))) { p.r.reused += BLOCK; p.page++; continue; }
        }
        if (c == Notebook::NOSPACE) p.saving = false;

        vector<uint8_t> notes;
        if (c != Notebook::HIT && disk && disk->load(p.prefixes[i], notes) && loadBlock(ctx, seat, seats.size(), pos, notes)) {
            p.r.reused += BLOCK;
            p.r.fromDisk += BLOCK;
            if (c == Notebook::MINE) { nb.finish(p.pages, i, move(notes)); p.held++; }
            p.page++;
            continue;
        }

        llama_batch_ext_clear(batch);
        for (int k = 0; k < BLOCK; k++) add(p.toks[pos + k], seat, pos + k, k == BLOCK - 1);
        bool ok = run();
        p.r.read += BLOCK;
        p.r.pagesRead++;
        p.page++;
        if (c == Notebook::MINE) {
            notes.clear();
            if (ok) notes = saveBlock(ctx, seat, seats.size(), pos);
            if (notes.empty()) { nb.abandon(p.pages, i); p.saving = false; }
            else {
                nb.finish(p.pages, i, notes);
                p.held++;
                if (disk && !p.marked) {
                    disk->used(vector<string>(p.prefixes.begin(), p.prefixes.begin() + i));
                    p.marked = true;
                }
                if (disk) disk->save(p.prefixes[i], notes);
            }
        }
        p.r.prefillMs += msSince(t);
        if (!ok) { fprintf(stderr, "error: prefill failed\n"); leave(seat, false); }
        return;                                     // the others get their word now
    }

    // all pages are there: the last few tokens are always read
    letGo(p);
    if (disk) disk->used(p.prefixes);
    int tail = nPages * BLOCK, n = p.toks.size();
    llama_batch_ext_clear(batch);
    for (int k = tail; k < n; k++) add(p.toks[k], seat, k, k == n - 1);
    bool ok = run();
    p.r.read += n - tail;
    p.r.prefillMs += msSince(t);
    if (!ok) { fprintf(stderr, "error: prefill failed\n"); leave(seat, false); return; }
    p.pos = n;
    p.writing = true;
    accept(seat, llama_sampler_sample(smpl, ctx, -1));
}

// STEP 17: one model step, one new word for everybody in who.
void Batcher::writeOne(const vector<int>& who) {
    vector<int> index;
    llama_batch_ext_clear(batch);
    for (int seat : who) add(seats[seat]->next, seat, seats[seat]->pos++, true, &index);
    if (!run()) {
        fprintf(stderr, "error: decode failed\n");
        for (int seat : who) leave(seat, false);
        return;
    }
    vector<llama_token> words;                      // first take all the words, then hand them out
    for (int i : index) words.push_back(llama_sampler_sample(smpl, ctx, i));
    for (size_t k = 0; k < who.size(); k++) accept(who[k], words[k]);
}

// A new word for one person. If it was the last one, the seat becomes free.
void Batcher::accept(int seat, llama_token t) {
    Person& p = *seats[seat];
    if (llama_vocab_is_eog(vocab, t)) { leave(seat, true); return; }
    string text = piece(vocab, t);
    p.r.answer += text;
    p.next = t;
    p.made++;
    if (p.order.onPiece && !p.order.onPiece(text, p.r)) { leave(seat, true); return; }
    if (p.made >= p.order.nPredict) leave(seat, true);
}

void Batcher::letGo(Person& p) {
    nb.release(p.pages, p.held);
    p.held = 0;
}

void Batcher::leave(int seat, bool ok) {
    unique_ptr<Person> p = move(seats[seat]);
    letGo(*p);
    llama_memory_seq_rm(llama_get_memory(ctx), seat, -1, -1);
    p->r.ok = ok;
    if (p->order.onEnd) p->order.onEnd(p->r);
}
