# An old picture on a surface: cause, fix, check

Seen 2026-12-30 on the Thor, app 0.9.7: after 77 minutes a door carried another texture (a face). The game's memory held the right one:
made again from memory (a change of the texture quality), the door was right, and stayed right.

## Cause

Certain, from the code and the test: `TextureCache::ExpandImage`. When a texture is asked for at an address where the cache has one of the same size
and format with FEWER levels (or layers), a new image is made and filled from the game's memory. After that the old image was copied over it,
always, and the result counted as up to date. That is right only when both are the same texture. The game gives freed memory to
other textures, and then the old picture lay over the new one until the image was freed. No write was missed. The same copy was
made for an old texture at the address of one level of the new one (`ResolveOverlap`, `CopyMip`), and that copy also cleared the
"changed" mark of all other levels.

Assumed: that the door and the face had such level counts. The log does not say it. What fits: a whole picture, laid out right, lasting, and nine
"Image overlap resolve failed" lines in that session (the same reuse, with another format).

## Fix

- The old image is copied only when the GPU made what it holds and the game's memory has nothing newer (`ChipHoldsNewest`).
- The new image is watched first and then read from memory, before such a copy.

Smaller holes in the same cache, each shown by the test or read in the code, none shown to have been seen in the game:
- A small texture that shares its page was compared by its first 8x8 pixels only. Now all of it.
- The first or last page of a texture, given up for a neighbour's write, was watched again without a look at what had been written there (`CheckEdge`).
- The image flags were changed without an atomic step, and lookups without the lock hid an image from a write fault for a moment (`ForEachImageAt`).
- A copy on the GPU told only the texture that starts at its first byte (`GpuCopiedOver`).

`tests/test_texture_reuse.cpp`: the real cache over a model of memory, pages and chip. With the old code about 250 of 36,000 draws show an old
picture (four seeds), with the new one none.

## The check (always on, `BB_TEXTURE_CHECK=0`: off)

At each upload a mark of the game's bytes is kept (64 pieces of 64 bytes over the whole texture). Once a frame up to four textures used in
the last seconds are compared with it. One that differs is logged and uploaded again at its next use:
"Texture check: old picture at ADDRESS+SIZE, ... uploaded in frame N (upload N), now frame N; page watch: first, middle, last, flags".
"copied from another image" instead of "uploaded" means a copy like the one above. 50 lines at most; the "Growth GPU" line has the totals
("textures compared N, old N, page edges N").

"old 0" in a long session: no such fault is left that the check can see. It does not see textures the GPU drew or whose memory the GPU wrote,
and a change of a few bytes between two pieces.

## Not this

Vertices and constants do not go through this cache: this fault cannot stretch scenery (`stretched.md`). The hot page fix there does not cover this one.

## Known, not changed

- A shader that writes a buffer over several textures tells only the one at its start; a GPU fill tells none.
- A depth image made again copies the old one whatever the memory holds.
- `place()` in `runtime_memory.c` over an existing mapping reports no unmapping. This game maps its memory once.
