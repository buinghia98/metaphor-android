# A broken heap block: the likely cause, the check, the fault report

## The crash (2026-12-29, first play test, app 0.2)

About 5.5 minutes in, at a change of scene, the game's allocator took a block out of a free list and stored through the next block's
`next` link: `next->previous = previous`. The link was `0x40930f10fe5b36f0`. Its lower five bytes are a sound pointer into the 2 GiB
heap the GPU can see; the three upper ones, which are zero in every pointer, were `40 93 0f`, the top of a float (about 4.6).

**Likely cause: the renderer's write twins (`BB_GPU_WRITE_TWINS=1`).** When the game writes into a page the GPU has still to write, a copy
of the page (the twin) is kept and the game goes on. When the GPU's data arrives, page and twin are compared byte by byte, and a byte that
equals its twin counts as "not written by the game". A pointer stored over zeros has three such bytes: the GPU's bytes land there.
The game may free and use memory again before the GPU is done, because fences are written when the work is recorded.
Known from reading the code and from the bytes, which this explains without a coincidence. NOT caught in the act; the log of the crash does
not say which thread it was or who called. An upload has the same fault the other way: the GPU keeps old bytes in data that is new.

**Changed for Metaphor:** no twins (`run-metaphor.sh`; `BB_GPU_WRITE_TWINS=1` brings them back). A thread that writes into such a page waits
for the GPU's write of that page and gets its bytes first, the order the PS4 has. Only that page is read back, not its 512 KiB window.
Cost: not measured. The Growth GPU line says how many writes waited and how long.

## The second crash (2026-12-30, 01:21, app 0.8.1, twins off)

14 minutes in, at a change of scene: a release (+0xfe87b0) followed the link `a35a595ba25c5a5c` of a free block. Those eight bytes are two pixels next to
each other (`5c 5a 5c a2`, `5b 59 5a a3`), so a picture lay in the heap.

**Likely cause: the texture cache's eviction.** Under memory pressure a linear picture the GPU had made was copied into the game's memory before it was
thrown out (`GarbageCollectImages`, `DownloadImageMemory`). The game had freed that memory and used it again. The log counts what was written back in each
report: 0 in nearly all of 93 reports, 1 in three, and the last of these three is the line right before the fault. NOT caught in the act: the picture's address is not in the log.

**Changed for Metaphor:** `BB_GC_WRITE_BACK=0`: such a picture stays, as tiled ones always did. The report says how often ("one kept instead").
The pressure itself was homemade: the budget was 3584 MB, while the GPU's copies of the game's memory alone take about 3 GB since `BB_NONSPARSE_ARENAS` (hang guard),
so every texture unused for a second was thrown out and loaded again. The budget now follows what the game really holds (`run-metaphor.sh`): up to 6144 MB on a 16 GB
device, at least 3584 MB as before; it still goes down when the system runs short (`bbport_gc_budget.cpp`).

The first crash may have had this cause as well; the twins stay off.

## BB_HEAP_CHECK=1 (off by default)

`src/runtime_heap_check.c`. Metaphor 1.09 only (told by a hash of the allocator's code). It repairs nothing.
- The two functions every allocation and every release go through are wrapped (`cpu/guest_cpu_wrap.h`). Kept: the last 65536 calls with size,
  thread, up to five callers, time.
- At each release the block, a free one before it and the one after it are checked. At each call 32 more blocks of that heap are walked
  (`BB_HEAP_CHECK_STEPS`): sizes, flags, back pointers, both links. What looks broken is confirmed by a walk through the whole heap.
- The last 65536 writes of our own into the heaps are kept: fences, write-data, DMA, buffer and image downloads, file reads. The copies the
  game itself asked for (memcpy, memset, memmove, unpacking) have a list of their own.
- A report (`HEAP CHECK n:`) has the broken word, the block, the other block that may be the broken one, who had them last, and every
  write of ours over their header words. **`OWN WRITE OVER IT: buffer download` names the cause above.** "No own write": the game's own
  code, or a write the check is not told of.
- At a fault: the block this thread was working on, the faulting address with sound upper bytes, and all heaps walked.
- After its first report a heap is not watched any more: what follows is mostly damage from the first.
- Two threads in one heap at once are reported: then its lock does not exclude.
- `Heap check:` once a minute: calls, blocks walked, writes seen, reports. No such line, or 0 calls: the check did not run.

Cost on the Mac with the real translated allocator: 36 ns for a call without, about 210 ns with it. About 8 MB. On the Thor: not measured.
Not seen: AJM (sound), save data and other small results written by PS4 functions; stacks; the game's other allocators.

## Any fault

Always logged now: thread name and number, the guest registers as last stored, the host registers (exact: a unit keeps guest registers in
them), the guest's return addresses by frame chain, and what follows a call on the stack (old values among them). Driver writes: 8 lines, not 32.

## Tests

`tests/mt/run_all.sh heap_check`: the comparison of the twins with the values of the crash gives exactly `0x40930f10fe5b36f0`. Then the game's
own translated allocator (from `data/out/libmtaot.so`, else left out): 700,000 calls and a heap made anew without a report; a broken
link is reported with the write that broke it; a double release is reported. Not covered: the wrapper inside `guest_cpu_aot.cpp`, resizing,
several threads, the fault report. Those only compile so far.

## On the device

Add to the test's environment, after its own settings (the last one counts), the same scenes each time:

    BB_HEAP_CHECK=1 BB_GROWTH_LOG_SEC=10 BB_GPU_WRITE_TWINS=1      a report with "buffer download" proves the cause
    BB_HEAP_CHECK=1 BB_GROWTH_LOG_SEC=10 BB_GPU_WRITE_TWINS=0      no report wanted; read "guest writes that waited"
    BB_GROWTH_LOG_SEC=10 BB_GPU_WRITE_TWINS=0                      frame rate without the check, against =1

The crash was rare: a run with twins and without a report proves nothing.
