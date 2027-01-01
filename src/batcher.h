#pragma once
// STEP 17: continuous batching. Several people sit at one table (one llama_context), and one model step
// writes the next word of everybody. When someone is done, the next person takes the seat at once.
// Use it from one thread only.
#include "engine.h"
#include <functional>
#include <memory>
#include <string>
#include <vector>

class Batcher {
public:
    // exact: one model step per person. Slower, but the words are always the same as when asked alone.
    // Together, tiny rounding differences can lead to other (equally good) words.
    Batcher(llama_model* model, Notebook& nb, DiskStore* disk, int seats, int threads, bool exact);
    ~Batcher();
    bool isOpen() const { return ctx != nullptr; }

    struct Order {
        std::string prompt;
        int nPredict = 32;
        OnPiece onPiece;                            // every new word. false = stop
        std::function<bool()> gone;                 // true = nobody wants the answer any more
        std::function<void(const Result&)> onEnd;   // called once, always
    };

    int freeSeats() const;
    bool busy() const { return freeSeats() < (int)seats.size(); }
    void sit(Order order);      // needs a free seat
    void step();                // read one page for one reader, then one word for every writer

private:
    struct Person {
        Order order;
        long long due = 0;                          // STEP 18: the smallest reads next
        std::vector<llama_token> toks;
        std::vector<std::string> pages, prefixes;   // prefixes[i] = pages 0..i, the key on disk
        int page = 0;                               // the next page to get
        int held = 0;                               // pages 0..held-1 are pinned in the Notebook
        bool saving = true, marked = false;
        bool writing = false;                       // false = still reading the prompt
        llama_token next = 0;                       // written, but not yet read by the model
        int pos = 0, made = 0;
        Result r;
    };
    std::vector<std::unique_ptr<Person>> seats;     // empty = free. The seat number is also the sequence number
    long long turn = 0;                             // pages read so far, by anybody

    Notebook& nb;
    DiskStore* disk;
    bool exact;
    llama_context* ctx = nullptr;
    const llama_vocab* vocab = nullptr;
    llama_sampler* smpl = nullptr;
    llama_batch_ext* batch = nullptr;

    void add(llama_token t, int seat, int pos, bool wantNext, std::vector<int>* index = nullptr);
    bool run();
    void readSome(int seat);
    void writeOne(const std::vector<int>& who);
    void accept(int seat, llama_token t);
    void letGo(Person& p);
    void leave(int seat, bool ok);
};
