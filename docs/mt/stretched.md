# Scenery stretched into planes, a blue effect: what is known, the check

Seen 2026-12-30 on the Thor, app 0.9.7, unified memory off, one session, once each. (1) As a fight on top of the field ended (32 to
33 minutes in), ground and rocks stood as giant upright planes; figures, interface and part of the plants were right. It stayed until
another area was loaded. (2) An effect was pure blue for one whole fight.

## What the picture says (evidence, not proof)

The planes are exactly upright and their texture does not change along the height. A render of an area's own ground and rocks looks
like that when only the height is multiplied (30, 200 times). With wrong vertices in some 4 KiB pages, as an old copy on the chip would
give, planes lie at all angles. So a wrong transform of whole objects fits, wrong vertices or index lists do not (the lists use the game's own vertices).
Distant models are not it by this. Whether the wrong number stood in the game's memory or only in a copy of it is NOT known.

## A fault found on the way and mended (proven in the code, not shown to be the cause)

*Hot pages*: memory the game writes in every frame is left writable, without a trap, and copied to the chip once an epoch. When a
draw or compute step was given such a page to write, it became the GPU's without another copy. What the game had written there since the
last copy was then
- missing in the chip's copy until the game wrote that page again (small constants beside GPU data are read from that copy), and
- overwritten with the older bytes in the game's own memory when the GPU's range was read back.

The same could happen between the copy and the protection of the page. Now the page is trapped first and copied after that
(`RegionManager::CoolForGpuWrite`). `tests/test_hot_gpu_write.cpp` fails in four places without it. Either effect could give both
faults: a transform or a colour with older bytes. The Growth GPU line now ends with "hot pages N, N taken by GPU writes, N of them
written since their upload perhaps". If the last two stay 0 in a long session, this was not the cause.

## The check (`vk_picture_check.cpp`)

Always on (`BB_PICTURE_WATCH=0`: off): the local-to-world matrix of each G-buffer draw. A mesh seen for 60 frames whose axis gets more than 8 times
longer than ever is logged ("Picture check (frame N): a mesh grew along y from ... to ..."), 24 times at most. The first three times
also: the number is looked for in all of the game's memory (a slow thread; its places with their neighbours are logged, with
`BB_HEAP_CHECK=1` also who wrote there), and the chip's copies are compared with the game's memory (below).

At the moment of a fault, a file `picture.check` in the app's folder (`BB_PICTURE_CHECK`) with one word; it is taken within half a second:

| Word | What it does | What it tells |
|---|---|---|
| `compare` | compares each page the draws of the next frames read from a copy with the game's memory; the picture stops for a moment | "differ" above 0: a copy is old |
| `buffers` | copies all buffers again | picture right again: an old copy was the cause |
| `textures` | uploads all textures again that the GPU did not draw | the same for textures |
| `lists` | makes the simpler index lists again | the same for distant models |

Order for the scenery and for the blue effect: a screenshot, `compare`, then `buffers`, `textures`, `lists`, with a screenshot after each.
If none changes the picture, the wrong number is in the game's own memory (or the game means it).

Not seen by the watch: what is drawn outside the G-buffer (effects), fewer than 96 indices, a mesh wrong from its first frame,
places in memory when the pool is split into chunks (off for this game).
`compare` can also name pages an image was copied into for a buffer to read; that is no fault.

## Growing number of mappings

3,039 after one minute, 6,382 after 53. About 35 a minute are added while standing in a fight, where images, buffers, lists, threads
and address space (3 MiB in 8 minutes) stay as they are. An older list of one process (4,530): 1,330 pieces of the game's memory cut by page protection,
1,271 of the chip's driver. Which of the two grows is NOT known; the new "Growth mappings:" line says it each minute. The kernel's usual
limit is 65,530: at the measured pace about 15 hours away. Nothing is changed for it yet.
