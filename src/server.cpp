// STEP 12b: ask the real model from a browser.
// visitor -> /ask -> queue -> 4 workers -> model -> the answer goes back to that visitor
#include "engine.h"
#include "httplib.h"
#include <condition_variable>
#include <cstdio>
#include <future>
#include <mutex>
#include <queue>
#include <string>
#include <thread>
#include <vector>
using namespace std;

const int WORKERS = 4, MODEL_THREADS = 2;   // the fastest setup in step 11c
const int NOTEBOOK_PAGES = 300;             // about 385 KB each, so about 115 MB when full
const int MAX_ANSWER = 200;                 // tokens

// One visitor's question. done = the promise that carries the answer back to that visitor.
struct Job {
    string prompt;
    promise<Result> done;
};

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
        $("answer").textContent = await res.text();
        const seconds = ((performance.now() - start) / 1000).toFixed(1);
        if (res.ok) $("info").textContent = "reused " + res.headers.get("X-Reused") + " tokens, read " +
            res.headers.get("X-Read") + ", reading took " + res.headers.get("X-Prefill-Ms") + " ms, total " + seconds + " s";
    } catch (e) {
        $("answer").textContent = "cannot reach the server";
    }
    $("send").disabled = false;
};
</script></body></html>)HTML";

int main() {
    httplib::Server server;
    // The library lets two servers share a port. Turn that off, so an old server cannot answer by mistake.
    server.set_socket_options([](socket_t) {});
    if (!server.bind_to_port("127.0.0.1", 8080)) {         // checked first: loading the model is slow
        fprintf(stderr, "error: cannot use port 8080. Is another server still running?\n");
        return 1;
    }

    llama_model* model = loadModel("models/qwen2.5-0.5b-instruct-q4_k_m.gguf");
    if (!model) return 1;
    vector<Engine> desks(WORKERS);                         // one desk per worker
    for (auto& d : desks)
        if (!openDesk(d, model, MODEL_THREADS)) { fprintf(stderr, "error: cannot open a desk\n"); return 1; }

    Notebook nb(NOTEBOOK_PAGES);                           // shared by all workers
    queue<Job> q;                                          // guarded by m
    bool closed = false;                                   // guarded by m
    mutex m;
    condition_variable cv;

    // the same worker loop as before. New: the answer goes into the job's promise.
    auto work = [&](int id) {
        while (true) {
            Job job;
            {
                unique_lock<mutex> lock(m);
                cv.wait(lock, [&] { return !q.empty() || closed; });
                if (q.empty()) return;
                job = move(q.front());
                q.pop();
            }
            job.done.set_value(ask(desks[id], nb, asChat(job.prompt), MAX_ANSWER));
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
        Job job;
        job.prompt = req.body;
        future<Result> answer = job.done.get_future();     // keep the token before giving the job away
        {
            lock_guard<mutex> lock(m);
            q.push(move(job));
        }
        cv.notify_one();

        Result r = answer.get();                           // wait here until a worker is done
        if (!r.ok) {
            res.status = 500;
            res.set_content("Could not answer. The question may be too long.", "text/plain");
            return;
        }
        res.set_header("X-Reused", to_string(r.reused));
        res.set_header("X-Read", to_string(r.read));
        res.set_header("X-Prefill-Ms", to_string((int)r.prefillMs));
        res.set_content(r.answer, "text/plain; charset=utf-8");
    });

    printf("open http://localhost:8080   (Ctrl+C to stop)\n");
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
