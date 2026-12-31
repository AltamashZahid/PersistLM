// STEP 12: ask the real model from a browser, and see the words as they are written.
// visitor -> /ask -> queue -> 4 workers -> model -> the answer goes back to that visitor, piece by piece
#include "engine.h"
#include "httplib.h"
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
using namespace std;

const int WORKERS = 4, MODEL_THREADS = 2;   // the fastest setup in step 11c
const int NOTEBOOK_PAGES = 300;             // about 385 KB each, so about 115 MB when full
const int MAX_ANSWER = 200;                 // tokens
const int MAX_WAITING = 12;                 // STEP 15d: visitors in the queue. More are told to come back later
const int MAX_QUESTION = 64 * 1024;         // STEP 15d: bytes. The model can read only about 2000 tokens anyway
const char* MODEL = "qwen2.5-0.5b-instruct-q4_k_m";
const char* DISK_DIR = "cache";             // STEP 14b: the notes that survive a restart. Safe to delete
const int DISK_PAGES = 2500;                // STEP 14c: about 400 KB each, so about 1 GB when full

// STEP 12c: the box between a worker (puts words in) and one visitor's thread (takes them out).
// Everything in it is guarded by m.
struct Stream {
    mutex m;
    condition_variable cv;
    string text;                // written but not sent yet
    Result result;              // reused, read and time are known from the first word on
    bool started = false;       // the first word is here
    bool finished = false;      // the worker is done
    bool gone = false;          // the visitor left: stop writing
};

// One visitor's question. Both sides share the box: either one may leave first.
struct Job {
    string prompt;
    shared_ptr<Stream> stream;
};

// The worker's side: answer the question and put every word in the box.
static void answerJob(Engine& e, Notebook& nb, DiskStore& disk, const string& prompt, Stream& s) {
    Result r = ask(e, nb, prompt, MAX_ANSWER, [&](const string& text, const Result& soFar) {
        lock_guard<mutex> lock(s.m);
        if (!s.started) { s.started = true; s.result = soFar; }
        s.text += text;
        s.cv.notify_one();
        return !s.gone;
    }, &disk);
    lock_guard<mutex> lock(s.m);
    s.result = r;
    s.finished = true;
    s.cv.notify_one();
}

// The visitor's side: send one piece. The library calls this again and again until it is done.
static bool sendNext(Stream& s, httplib::DataSink& sink) {
    string text;
    bool finished, ok;
    {
        unique_lock<mutex> lock(s.m);
        s.cv.wait(lock, [&] { return !s.text.empty() || s.finished; });
        text = move(s.text);
        s.text.clear();
        finished = s.finished;
        ok = s.result.ok;
    }                                                      // unlocked: sending can be slow
    if (!text.empty() && !sink.write(text.data(), text.size())) return false;   // the visitor left
    if (!finished) return true;
    if (!ok) return false;                                 // failed halfway: do not pretend it is complete
    sink.done();
    return true;
}

// The model was trained on chats written in this form. Without it, it just continues your text.
static string asChat(const string& question) {
    return "<|im_start|>system\nYou are a helpful assistant.<|im_end|>\n"
           "<|im_start|>user\n" + question + "<|im_end|>\n"
           "<|im_start|>assistant\n";
}

static const char* PAGE = R"HTML(<!doctype html>
<html><head><meta charset="utf-8"><title>PersistLM</title>
<style>
body { font-family: sans-serif; max-width: 640px; margin: 40px auto; padding: 0 16px; }
textarea { width: 100%; height: 120px; font: inherit; box-sizing: border-box; }
button { margin: 8px 0; padding: 8px 20px; font: inherit; }
#answer { white-space: pre-wrap; } #info { color: #666; }
</style></head><body>
<h1>PersistLM</h1>
<textarea id="prompt">What is the capital of France?</textarea><br>
<button id="send">Send</button>
<p id="answer"></p><p id="info"></p>
<script>
const $ = id => document.getElementById(id);
$("send").onclick = async () => {
    $("send").disabled = true;
    $("answer").textContent = "thinking...";
    $("info").textContent = "";
    try {
        const start = performance.now();
        const res = await fetch("/ask", { method: "POST", body: $("prompt").value });
        const seconds = () => ((performance.now() - start) / 1000).toFixed(1);
        const first = seconds();
        $("answer").textContent = "";
        const reader = res.body.getReader();
        const decoder = new TextDecoder();                 // stream: a letter can be split over two pieces
        while (true) {
            const { done, value } = await reader.read();
            if (done) break;
            $("answer").textContent += decoder.decode(value, { stream: true });
        }
        if (res.status == 413) $("answer").textContent = "The question is too long.";
        if (res.ok) $("info").textContent = "from RAM " + (res.headers.get("X-Reused") - res.headers.get("X-From-Disk")) +
            " tokens, from SSD " + res.headers.get("X-From-Disk") + ", read by the model " + res.headers.get("X-Read") + ", reading took " + res.headers.get("X-Prefill-Ms") + " ms, first word after " +
            first + " s, total " + seconds() + " s";
    } catch (e) {
        if ($("answer").textContent === "thinking...") $("answer").textContent = "";
        $("info").textContent = "lost the connection to the server";
    }
    $("send").disabled = false;
};
</script></body></html>)HTML";

// server.exe [port] [cache folder] [pages on disk] [pages in RAM]     the tests use their own. 0 pages = no cache
int main(int argc, char** argv) {
    const int port = argc > 1 ? atoi(argv[1]) : 8080;
    const string diskDir = argc > 2 ? argv[2] : DISK_DIR;
    const int diskPages = argc > 3 ? atoi(argv[3]) : DISK_PAGES;
    const int ramPages = argc > 4 ? atoi(argv[4]) : NOTEBOOK_PAGES;
    httplib::Server server;
    // STEP 15d: every visitor needs a thread while waiting. Some are left over, to tell the others "busy".
    server.new_task_queue = [] { return new httplib::ThreadPool(WORKERS + MAX_WAITING + 8, 128); };
    server.set_payload_max_length(MAX_QUESTION);
    server.set_tcp_nodelay(true);                          // send small pieces right away
    // The library lets two servers share a port. Turn that off, so an old server cannot answer by mistake.
    // Linux also needs REUSEADDR, or a killed server cannot start again for a minute (found in step 15c).
    // There it does not allow two servers. On Windows it does, so there we set nothing.
    server.set_socket_options([](socket_t sock) {
#ifdef _WIN32
        (void)sock;
#else
        int yes = 1;
        setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
#endif
    });
    if (!server.bind_to_port("127.0.0.1", port)) {         // checked first: loading the model is slow
        fprintf(stderr, "error: cannot use port %d. Is another server still running?\n", port);
        return 1;
    }

    llama_model* model = loadModel(string("models/") + MODEL + ".gguf");
    if (!model) return 1;
    vector<Engine> desks(WORKERS);                         // one desk per worker
    for (auto& d : desks)
        if (!openDesk(d, model, MODEL_THREADS)) { fprintf(stderr, "error: cannot open a desk\n"); return 1; }

    Notebook nb(ramPages);                                 // shared by all workers
    // STEP 14b: shared too. The notes only fit this model and this llama.cpp, so both are in the name.
    // v2: pages saved before step 15b may be wrong (two texts with the same hash), so do not use them.
    DiskStore disk(diskDir, string(MODEL) + " llama.cpp b13735 v2", diskPages);
    printf("pages on the SSD: %d of at most %d\n", (int)disk.size(), diskPages);
    deque<Job> q;                                          // guarded by m
    int inside = 0;                                        // STEP 15d: waiting or being answered. Guarded by m
    bool closed = false;                                   // guarded by m
    mutex m;
    condition_variable cv;

    // the same worker loop as before. New: the words go into the job's box.
    auto work = [&](int id) {
        while (true) {
            Job job;
            {
                unique_lock<mutex> lock(m);
                cv.wait(lock, [&] { return !q.empty() || closed; });
                if (q.empty()) return;
                job = move(q.front());
                q.pop_front();
            }
            answerJob(desks[id], nb, disk, asChat(job.prompt), *job.stream);
            lock_guard<mutex> lock(m);
            inside--;
        }
    };
    vector<thread> workers;
    for (int i = 0; i < WORKERS; i++) workers.push_back(thread(work, i));

    server.Get("/", [](const httplib::Request&, httplib::Response& res) {
        res.set_content(PAGE, "text/html");
    });

    // Every visitor runs this on a thread of their own, so waiting here does not block the others.
    server.Post("/ask", [&](const httplib::Request& req, httplib::Response& res) {
        if (req.body.empty()) {
            res.status = 400;
            res.set_content("Please type a question.", "text/plain");
            return;
        }
        auto s = make_shared<Stream>();
        {
            lock_guard<mutex> lock(m);
            if (inside >= WORKERS + MAX_WAITING) {         // STEP 15d: a quick "no" is better than waiting for minutes
                res.status = 503;
                res.set_header("Retry-After", "5");
                res.set_content("The server is busy. Please try again in a moment.", "text/plain");
                return;
            }
            inside++;
            q.push_back({req.body, s});
        }
        cv.notify_one();

        // Wait for the first word. After it is sent, it is too late to report an error.
        Result r;
        bool failed;
        {
            unique_lock<mutex> lock(s->m);
            // STEP 15d: look twice a second whether the visitor is still there
            while (!s->cv.wait_for(lock, chrono::milliseconds(500), [&] { return s->started || s->finished; })) {
                if (!req.is_connection_closed()) continue;
                s->gone = true;                            // if a worker already has it, it stops at the first word
                lock.unlock();
                lock_guard<mutex> queueLock(m);
                for (auto it = q.begin(); it != q.end(); ++it)
                    if (it->stream == s) { q.erase(it); inside--; break; }     // give the place to someone else
                return;
            }
            r = s->result;
            failed = s->finished && !r.ok;
        }
        if (failed) {
            res.status = 500;
            res.set_content("Could not answer. The question may be too long.", "text/plain");
            return;
        }
        res.set_header("X-Reused", to_string(r.reused));
        res.set_header("X-From-Disk", to_string(r.fromDisk));
        res.set_header("X-Read", to_string(r.read));
        res.set_header("X-Prefill-Ms", to_string((int)r.prefillMs));
        res.set_chunked_content_provider("text/plain; charset=utf-8",
            [s](size_t, httplib::DataSink& sink) { return sendNext(*s, sink); },
            [s](bool) {                                    // the reply is over, or the visitor left
                lock_guard<mutex> lock(s->m);
                s->gone = true;
            });
    });

    printf("open http://localhost:%d   (Ctrl+C to stop)\n", port);
    fflush(stdout);
    server.listen_after_bind();                            // runs until the server is stopped

    {
        lock_guard<mutex> lock(m);
        closed = true;
    }
    cv.notify_all();
    for (auto& w : workers) w.join();
    for (auto& d : desks) closeDesk(d);
    freeModel(model);
}
