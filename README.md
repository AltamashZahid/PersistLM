# PersistLM

A C++ server that lets many people share one language model. Text that the model has read once is not read
again: its notes (the KV cache) are kept in RAM and on the SSD, and they survive a restart or a crash.

The model runs on [llama.cpp](https://github.com/ggml-org/llama.cpp). The disk storage is my own key-value
engine, [PersistKV](https://github.com/AltamashZahid/persist_KV). Everything between them is this project.

## Results

Qwen2.5 0.5B on a laptop CPU (i5-13500H, 4 threads). Run `bench.bat` to repeat them.

| | Without | With |
|---|---|---|
| First word, 20 questions about one long text | 14.4 s | **0.36 s**, also after killing the server |
| Words per second, 8 long answers at once | 27.5 | **95.3** |
| First word of a new visitor while those 8 run | 2.8 s | **0.68 s** |
| First word when no text is shared (the cost of the cache) | **4.7 s** | 5.1 s |

The first two times are the median, with 4 visitors at a time.

## How it works

```mermaid
flowchart LR
    B[Browser] --> Q[Queue, 12 places] --> S[8 seats, one model step for everybody]
    S --> R[(Notes in RAM)]
    R -- not there --> D[(Notes on SSD, PersistKV)]
    D -- not there --> M[Model reads the page]
```

- **Prefix cache:** a prompt is cut into pages of 32 tokens. A page is found by the hash of everything up to it,
  and the text is compared too, because two texts can have the same hash.
- **Two levels:** RAM, then SSD, then the model. Both levels erase what was used longest ago.
- **Continuous batching:** one model step writes the next word of up to 8 people. A free seat is taken at once.
- **Fair reading:** short questions are read first, but a long one cannot be overtaken forever.
- **Overload:** when the queue is full, visitors are told at once to come back later.

## Run it (Windows)

You need [MSYS2](https://www.msys2.org) in `D:\msys64` with the UCRT64 packages gcc, cmake and ninja.
If it is somewhere else, change the `PATH` line in the `.bat` files.

```powershell
git clone --recurse-submodules https://github.com/AltamashZahid/PersistLM
cd PersistLM
$env:PATH = "D:\msys64\ucrt64\bin;$env:PATH"
cmake -S third_party/llama.cpp -B build/llama -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=OFF
cmake --build build/llama --target llama
```

Put [qwen2.5-0.5b-instruct-q4_k_m.gguf](https://huggingface.co/Qwen/Qwen2.5-0.5B-Instruct-GGUF) into `models\`.
Then run `.\serve.bat` and open http://localhost:8080.

## Tests

| Command | What it checks |
|---|---|
| `test.bat` | The cache in RAM and on disk, also with damaged files and equal hashes |
| `crash.bat` | Kills the server 50 times at random moments. Every complete answer must still be right |
| `overload.bat` | 50 visitors at once, visitors who leave, bad questions |

## Limits

- CPU only, and about 1800 tokens per question. There is no chat memory.
- People who share a model step can get slightly different words than alone, because of rounding.
  The saved notes are not affected.
- A power cut can lose the newest pages. They are simply read again.
- It listens only on this computer and has no login.

[QUESTIONS_SOLVED.md](QUESTIONS_SOLVED.md) explains every part as a small problem with an example.
