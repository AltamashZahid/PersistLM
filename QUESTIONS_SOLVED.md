# Questions solved

PersistLM, broken into CP problems, in the order they were solved.

**The story:** many people ask one AI model questions. Before answering, the model must *read* the
question, page by page, and that is slow. If two questions start the same way, the second one should
reuse the notes of the first.

**Words used here**

| Word | Meaning |
|---|---|
| page | a small piece of the text (32 tokens with the real model) |
| story | one full prompt = a list of pages |
| notes | what the model remembers after reading a page (its KV cache) |
| notebook | where the notes are kept in RAM |

| # | Question | CP idea | Code |
|---|---|---|---|
| Q1 | Skip the known pages | rolling hash of a prefix, hash map | `matchPrefix`, `insert` |
| Q2 | Who continues from whom? | tree, count of children | `Entry` |
| Q3 | Which page do we erase? | oldest leaf | `findVictim` |
| Q4 | Notebook with a limit | LRU cache on a tree | `insert` |
| Q5 | One queue, one worker | producer and consumer | `main.cpp` |
| Q6 | Many workers, one notebook | mutex | `Notebook::mtx` |
| Q7 | Never erase a page in use | reference count | `acquire`, `release` |
| Q8 | Compute each page once | claim, wait, wake up | `claimOrWait`, `finish`, `abandon` |
| Q9 | Reuse must not change the answer | fixed blocks | `makePages`, `saveBlock`, `loadBlock` |
| Q10 | Answer one prompt | all of the above together | `ask` |
| Q11 | How many workers? | try all, measure | `llm_notebook.cpp` |
| Q12 | Give each visitor their own answer | one box per job | `server.cpp` |
| Q13 | Send words as they are written | producer and consumer again | `answerJob`, `sendNext` |
| Q14 | Store that survives a restart | key-value store on disk | `DiskStore` |
| Q15 | Is the SSD worth it? | measure both | `ssd_test.cpp` |
| Q16 | RAM, then SSD, then model | two-level cache | `ask` |
| Q17 | Keep the disk under a limit | LRU with an ordered set | `save`, `used` |
| Q18 | Repair a damaged cache | readers and one writer | `open`, `repair` |
| Q19 | Same hash, different text | hash collisions, Thue-Morse | `Entry::is` |
| Q20 | Kill it at random moments | random testing against known answers | `crash_test.cpp` |
| Q21 | Too many visitors | bounded queue | `server.cpp`, `overload_test.cpp` |
| Q22 | How much does it help? | measure against no cache | `bench.cpp` |
| Q23 | K seats, one word per step | simulation with a queue | `Batcher::step` |
| Q24 | One table for everybody | batching, fair turns | `batcher.cpp` |
| Q25 | Who reads next? | shortest job first without starvation | `Batcher::sit` |

---

## Q1. Skip the known pages

**Problem:** Stories arrive one by one. For each one, print how many pages **from the start** were
already seen in the same order. Then remember the story.

**Input:** N stories, each a list of pages. **Output:** one number per story.

```
Dog Park Rain   -> 0
Dog Park Snow   -> 2     Dog, Park are known
Cat Park Rain   -> 0     Park is known, but not after Cat
```

**Idea:** a page's notes depend on everything before it, so `Park` after `Dog` is not `Park` after
`Cat`. Hash the whole prefix, and continue from the old hash: `h = addPage(h, page)`.
Go page by page and stop at the first hash that is not in the map.

**Trap:** `DogPark` as one page must not equal `Dog`, `Park`. So a `>` is added after every page.

**Cost:** O(length of the text).

## Q2. Who continues from whom?

**Problem:** For every saved page, know its parent, how many pages continue from it, and when it was
last used.

```
Dog -> Park -> Rain
            -> Snow
children:  Dog 1,  Park 2,  Rain 0,  Snow 0
```

**Idea:** the stories form a tree. When a **new** page is saved, its parent gets `children++`.
When a page is seen again, only `lastUsed` changes.

**Trap:** `children++` for a page that was already there would count it twice.

## Q3. Which page do we erase?

**Problem:** The notebook is full. Choose one page to erase.

**Rules:** it must have no children, must not belong to the current story, and must be the least
recently used of those that are left.

```
story 1: Dog Park Rain      story 2: Dog Park Snow      story 3: Cat (needs space)
leaves:  Rain (used in 1),  Snow (used in 2)      ->  erase Rain
```

**Idea:** loop over all pages and keep the oldest allowed leaf.

**Trap:** erasing `Dog` first makes `Park` and `Rain` useless, because the search stops at `Dog`.

**Cost:** O(N) per erase. A `set` ordered by `lastUsed` would make it O(log N). With 300 pages it
does not matter yet.

## Q4. Notebook with a limit

**Problem:** Same as Q1, but at most K pages may be saved.

```
K = 3
Dog Park Rain   -> 0
Dog Park Snow   -> 2     Rain is erased
Cat             -> 0     Snow is erased
Dog Park        -> 2     still here
```

**Idea:** before saving a new page, if it is full, erase the page from Q3 and do `children--` on its
parent. If nothing can be erased, stop saving. The story is still answered, only not remembered.

## Q5. One queue, one worker

**Problem:** People add prompts at any time. A worker answers them in order, sleeps when there is
nothing to do, and stops only when the queue is closed **and** empty.

**Idea:** `queue` + `mutex` + `condition_variable`. The worker waits until
`!q.empty() || closed`.

**Trap:** checking in an endless loop instead of sleeping burns a whole CPU core.

## Q6. Many workers, one notebook

**Problem:** 4 workers use the same notebook at the same time. The result must be as if they took turns.

**Idea:** one lock. Every public function takes it first.

**Trap:** do not hold the lock while the model is reading. That is the slow part, and everyone else
would wait for it.

## Q7. Never erase a page in use

**Problem:** Worker A is using `Dog, Park`. Worker B needs space. B must not erase A's pages.

```
K = 2
A holds Dog, Park
B wants to save Cat  ->  no space, B continues without saving
A lets go
B wants to save Cat  ->  Park is erased, Cat is saved
```

**Idea:** a counter on each page. Start using: `refs++`. Done: `refs--`. Q3 gets one more rule:
only pages with `refs == 0` may be erased.

**Trap:** finding the page and doing `refs++` must happen under **one** lock. Otherwise the page can
be erased in between.

## Q8. Compute each page once

**Problem:** 4 people send the same new 3-page story at the same moment. The model must read 3 pages,
not 12.

**Idea:** for each page a worker gets one of three replies:

| Reply | Meaning |
|---|---|
| `HIT` | it is ready, use it |
| `MINE` | nobody has it: you compute it, then call `finish` |
| `NOSPACE` | the notebook is full: compute without saving |

If someone else is computing the page, wait until it is ready.

**Traps:**
- After waking up, check again. The page may be ready, or it may be gone.
- If the worker with `MINE` fails, it must call `abandon`. Otherwise the others wait forever.

## Q9. Reuse must not change the answer

**Problem:** Save the model's notes after reading, load them later, and get **exactly** the same
answer as without saving.

**What went wrong first:** reading the same tokens in different group sizes gives slightly different
numbers, and that was enough to change the answer.

**Idea:** always read in fixed blocks of 32 tokens, with or without reuse. Always read at least the
last token again, because the model only guesses the next word after reading a token.

```
409 tokens  ->  12 full blocks (384 tokens) can be reused, 25 are always read
 64 tokens  ->   1 full block  (32 tokens)  can be reused, 32 are always read
```

**Result:** 409 tokens took about 2950 ms to read, and about 220 ms with reuse.

## Q10. Answer one prompt

**Problem:** Given a prompt and the shared notebook, write the answer and read as little as possible.

**Idea:**
```
cut the prompt into pages
for each page:
    HIT      -> load its notes
    MINE     -> read it, save its notes, finish (or abandon if it failed)
    NOSPACE  -> read it, do not save
let go of all pages
read the last tokens
write the answer, one token at a time
```

**Trap:** each worker needs its own "desk" (the model's working memory). The model itself is loaded
once and shared.

**Cost note:** `claimOrWait` hashes the prefix again for every page, so P pages cost O(P^2) hashing.
That is tiny next to the model. Keeping the old hash would make it O(P).

## Q11. How many workers?

**Problem:** The CPU is fixed. Choose workers x model threads so that 20 prompts finish soonest.

**Idea:** try each one and measure. On an i5-13500H:

| workers x threads | total | average wait | pages read |
|---|---|---|---|
| **4 x 2** | **11.5 s** | **7.9 s** | 24 of 24 |
| 2 x 2 | 14.3 s | 9.1 s | 24 of 24 |
| 1 x 4 | 23.8 s | 14.1 s | 24 of 24 |

24 of 24 means every different page was read exactly once (Q8 works).

## Q12. Give each visitor their own answer

**Problem:** Many browsers ask at once and 4 workers answer. Every visitor must get the answer to
**their** question.

**Idea:** each job carries its own box. The worker puts the answer in that box, and only that visitor
waits on it.

**Traps:** an empty question gets error 400, and a too long one gets error 500. Two servers must not
share one port, or an old one may answer.

## Q13. Send words as they are written

**Problem:** Show each word as soon as it is written. If the visitor leaves, stop working for them.

**Idea:** Q5 again, but now the worker produces words and the visitor's thread consumes them.
A flag `gone` tells the worker to stop.

**Traps:**
- Do not hold the lock while sending: a slow visitor would block the worker.
- Either side may leave first, so both share the box (`shared_ptr`).

**Known limit then:** with 4 long answers running, the 5th visitor waited for a free worker. Q24 fixes this.

## Q14. Store that survives a restart

**Problem:** Two operations: `save(prefix, notes)` and `load(prefix)`. `load` must still work after the
program is closed and opened again, and must **never** return wrong notes. "Not found" is always allowed.

**Idea:** a key-value store on disk ([PersistKV](https://github.com/AltamashZahid/persist_KV)).
```
key   = hash(model name) : hash(prefix)
value = [prefix length][prefix][notes]
```

| Danger | Protection |
|---|---|
| notes of another model | the model name is in the key |
| two prefixes with the same hash | the prefix is stored too, and compared |
| damaged file | PersistKV checks the CRC32 of every page it reads |
| disk does not work | a warning, and the program continues without it |

**Trap:** `prefix` is **all** pages up to this one, not only this page. Same reason as Q1.

## Q15. Is the SSD worth it?

**Problem:** From what length is loading notes from the SSD faster than letting the model read again?

**Idea:** time both, for 1 to 32 pages. The answers must be the same.

| tokens | model reads | from SSD | SSD wins by |
|---|---|---|---|
| 33 | 262 ms | 39 ms | 6.7x |
| 129 | 935 ms | 54 ms | 17.4x |
| 1025 | 8873 ms | 183 ms | 48.5x |

**Trap:** right after saving, the system still has the file in RAM. It must be dropped from RAM first,
or we time the RAM and not the SSD.

## Q16. RAM, then SSD, then model

**Problem:** The server may stop at any time. For each page, find the notes in the fastest place, and
give the same answer as before.

```
first time          ->  the model reads,  saved in RAM and on the SSD
again               ->  from RAM
--- server killed, started again, RAM is empty ---
again               ->  from SSD, copied to RAM
again               ->  from RAM
```

**Idea:** only the worker that got `MINE` (Q8) goes to the SSD. The others wait for RAM, so each page
is loaded from the SSD once.

**Traps:**
- Call `finish` first and save to the SSD after. The others only need RAM.
- Notes only fit the same model and the same llama.cpp version, so both are in the key.

**Not saved in a power cut:** the newest pages, because `sync_writes` is off. The model reads them again.

## Q17. Keep the disk under a limit

**Problem:** At most K pages on disk. When it is full, erase the page that was used longest ago.
The order must still be known after a restart.

```
K = 3.  save p0, p1, p2      order (oldest first): p0 p1 p2
use p0                       order: p1 p2 p0
save p3                      p1 is erased
```

**Idea:** a `set` of (last used, page), so the oldest is `begin()`: O(log N). On disk every page also has
a tiny second key with its time, so the order can be read back at the start.

**Why not only leaves, like Q3?** On disk each page is found by its own key, so a page after a hole can
still be used. In RAM the search stops at the first missing page.

**Traps:**
- A popular page is served from RAM. Tell the disk too, or that page looks old there and gets erased.
- Mark the pages of a prompt from last to first, so its end is erased first. Other prompts can share its start.
- Mark them **before** saving new pages, or a prompt pushes out its own pages.
- Erase the old page and save the new one in one batch. After a crash, both happened or neither.

## Q18. Repair a damaged cache

**Problem:** Any byte of the cache file may be wrong, at the start or while running. Never return wrong
notes, never stop the server, and have a working cache again without help.

**Idea:** it is only a cache, so do not fix the file. Throw it away and start empty.
Only for damage: with any other error (no permission, disk full) the files may be fine, so keep them.

**The hard part:** 4 workers may be reading the file while one wants to replace it.
Readers take a **shared** lock, the one who replaces takes it **alone** (`shared_mutex`).

**Traps:**
- 4 workers find the same damage: only the first repairs. The others see that the repair count changed.
- An SSD that is really broken: after 3 repairs, continue without it.

**Cost:** one bad byte throws away all pages, also the good ones.

## Q19. Same hash, different text

**Problem:** Q1 trusts the hash. Find two different prompts with the same hash, then make sure they are
never mixed up.

**The attack was easy.** The base was 131, but a character can be up to 255:
```
(1, 131):  1*131 + 131 = 262
(2,   0):  2*131 +   0 = 262      same hash
```
Token numbers are such bytes, so thousands of normal word pairs had the same hash:
```
visitor 1:  My favourite word is Pizza. ...   ->  Pizza
visitor 2:  My favourite word is after. ...   ->  Pizza      WRONG, and it is visitor 1's word
```

**Idea, two parts:**
1. Compare the text too. Each entry keeps its page. Because the parent was checked the same way,
   comparing one page is enough for the whole prefix. This makes it **correct**.
2. A base bigger than 255. This makes collisions **rare**.

**Why part 2 alone is not enough:** Thue-Morse strings collide for every odd base modulo 2^64.

**Traps:**
- Same hash but other text: read it without saving. Never wait for the other page.
- Wrong notes may already be on the disk, so the server ignores pages saved before this fix.

## Q20. Kill it at random moments

**Problem:** Kill the server at a random moment, many times. Every complete answer must still be right,
and the server must always start again.

**Idea:** a stress test, like comparing with a brute force solution.
```
right[i] = answer from a new server without a cache       (the brute force)
repeat:
    start the server, 4 clients ask random questions
    kill it after a random time, sometimes while it is still starting
    every complete answer must equal right[i]
```

**Traps:**
- If the cache were always empty, all answers would be right too. So the test also needs tokens from the SSD.
- If the cache is never full, it soon stops saving. The limit must be smaller than what the questions need.
- Plant a bug and check that the test fails.

**Found by this test:** on Linux a killed server could not start again, because its port was still busy.

**Not proven:** a power cut. After a kill the system still writes what it has in RAM.

## Q21. Too many visitors

**Problem:** 8 seats, and 50 people ask at the same moment. Nobody may wait for minutes without a word.

**Idea:** a queue with a limit. 8 are being answered and 12 may wait. Number 21 gets error 503:
"The server is busy", at once.

**Traps:**
- The web library has its own hidden queue: every waiting visitor needs a thread. With too few threads,
  nobody is left to say "busy".
- Count the visitors who are waiting **and** the ones being answered. Counting only the queue refuses
  people in the moment before free workers take their jobs.
- A visitor who leaves while waiting must give the place back. So look twice a second if they are still there.

## Q22. How much does it help?

**Problem:** Measure the time to the first word with and without the cache, with 4 visitors at once.
The answers must be the same.

**Idea:** two cases, also one where the cache cannot help:
- A) many questions about one long text
- B) every question about another text

**Trap:** showing only case A would be cheating. Case B shows what the cache costs when it is useless.

## Q23. K seats, one word per step

**Problem:** There are K seats, and person i needs `len[i]` words. They sit down in order. In each step
everyone seated gets one word, and whoever is done leaves. Print the step at which each person finishes.

```
K = 2,  A needs 3,  B needs 1,  C needs 2
step 1:  A B     B is done
step 2:  A C     C took the seat at once
step 3:  A C     both are done            ->  3 1 3
```

**Idea:** simulate it. Before every step, fill the empty seats.

```cpp
vector<int> finishStep(int K, const vector<int>& len) {
    int n = len.size(), next = 0, done = 0;
    vector<int> left = len, answer(n), seated;
    for (int step = 1; done < n; step++) {
        while ((int)seated.size() < K && next < n) seated.push_back(next++);   // fill the seats
        vector<int> stay;
        for (int p : seated) {                                                 // one word for everybody
            if (--left[p] == 0) { answer[p] = step; done++; }
            else stay.push_back(p);
        }
        seated = stay;
    }
    return answer;
}
```

**Trap:** waiting until the whole group is done before the next people sit down. Then C needs until step 5.
Not waiting is what makes the batching *continuous*.

**Another way:** a min-heap with the step at which each seat becomes free: O(N log K), however long the answers are.

## Q24. One table for everybody

**Problem:** Q23 with the real model. One model step can write the next word of many people, and costs much
less than one step for each. But new people must first *read* their question, which is slow.

**Idea:** one thread, one loop. It replaces the 4 workers.
```
loop:
    free seats?  the next people from the queue sit down
    one reader (Q25) gets their known pages, and reads at most ONE new page
    everybody who is writing gets one word, in one model step
```

**Why only one page?** While the model reads, nobody gets a word. One page is a short pause, a whole
long question would be a pause of seconds for everybody.

**Result** (Linux, 4 cores, 8 long answers at once):

| | words per second, together | a new visitor's first word |
|---|---|---|
| 4 workers | about 73 | 10.2 s |
| one table | 138 | 0.12 s |

**Traps:**
- People who share a step can get slightly different numbers (rounding), and then other words. So pages are
  always read alone: the saved notes stay exact. The crash test uses an exact mode with one step per person.
- Take the words of all people first, and only then let people leave.
- A visitor who left must give the seat back, also while still reading.

**What happened to Q8?** With one thread, two people never compute the same page at the same moment.
`claimOrWait` still works, but in the server nobody waits in it any more.

## Q25. Who reads next?

**Problem:** Several people are still reading, and only one page is read per turn. Person i has `p[i]` pages.
People arrive at any time. Short questions should be quick, but a long one must always finish.

| Rule | Problem |
|---|---|
| first come, first served | 2 pages wait behind 50 |
| fewest pages left | 50 pages wait forever if short ones keep coming (starvation) |
| **pages left - turns waited** | both are fine |

**The trick:** each turn lowers everybody's score by 1. The reader has one page less, the others waited one
turn more. So the order never changes, and one fixed number is enough: `due = turn of arrival + pages`.
The smallest reads next.

```
L: arrives at turn 0  with 50 pages  ->  due 50
S: arrives at turn 10 with 2 pages   ->  due 12     S goes first
S: arrives at turn 60 with 2 pages   ->  due 62     L goes first: nobody can overtake it any more
```

**Result** (Linux, time to the first word):

| | before | now |
|---|---|---|
| a short question behind a long one | 8.0 s | 0.6 s |
| a long one among many short ones | 9.4 s | 13.0 s |

**The price:** long questions are slower. Pages already in RAM cost no turn, so they are not counted.

---

## Known limits

- Reading is one page at a time, for one person at a time. Real servers read pages of several people together.
- When people share a model step, the words can differ from the words when asked alone (Q24).
- CPU only.
- A power cut is not tested, and may lose the newest pages.
- One damaged byte on the SSD throws away the whole cache.
- Only for this computer (127.0.0.1): there are no accounts and no passwords.
