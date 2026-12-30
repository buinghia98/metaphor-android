# Graphics imports of Metaphor (libSceGnmDriver 113, libSceVideoOut 7)

All 120 are registered by gpu/shadps4 (vendored b4e7ae7, compared with shadPS4 main on 2026-12-29). Names below without `sceGnm`.
Metaphor's eboot is not patched: the hook table (bbport_gnm_table.inc) and hooks are Bloodborne's.

| Status | Imports |
|---|---|
| Done: submit, flip, frame end | SubmitCommandBuffers(ForWorkload), SubmitAndFlipCommandBuffers(ForWorkload), SubmitDone, AreSubmitsAllowed, InsertWaitFlipDone |
| Done now | RequestFlipAndSubmitDone(ForWorkload), ComputeWaitSemaphore, DrawIndirectCountMulti (+ PM4 0x9C), SetGsRingSizes, SetupMipStatsReport (empty report) |
| Done: compute | MapComputeQueue (ring offset now reset on map), MapComputeQueueWithPriority (priority ignored), UnmapComputeQueue, DingDong(ForWorkload), DispatchDirect/Indirect/IndirectOnMec, DispatchInitDefaultHardwareState, ComputeWaitOnAddress, SetCsShaderWithModifier |
| Done: events | AddEqEvent, DeleteEqEvent, GetEqEventType |
| Done: draws | DrawIndex, DrawIndexAuto, DrawIndexOffset, DrawIndirect, DrawIndexIndirect, DrawIndexIndirectCountMulti, DrawInitDefaultHardwareState350, DrawInitToDefaultContextState400 |
| Done: shader stages | Set{Vs,Ls,Hs,Es,Gs}Shader, SetPsShader350, Update{Vs,Hs,Gs}Shader, UpdatePsShader350, SetEmbedded{Vs,Ps}Shader, Set/ResetVgtControl, GetOffChipTessellationBufferSize, GetTheTessellationFactorRingBufferBaseAddress |
| Done: markers, workloads | InsertPush/PopMarker, InsertPushColorMarker, InsertSetMarker, InsertDingDongMarker, Begin/EndWorkload, CreateWorkloadStream, LogicalCuMaskToPhysicalCuMask, GetGpuCoreClockFrequency (800 MHz, base) |
| Not done: draw left out, space padded, logged once, returns -1 | DrawIndexMultiInstanced, DrawOpaqueAuto (needs stream out) |
| Returns OK, does nothing (as shadPS4) | FlushGarlic, InsertSetColorMarker (space padded now), DestroyWorkloadStream, GetEqTimeStamp (returns 0, unconfirmed), GetNumTcaUnits, LogicalTcaUnitToPhysical, SetWaveLimitMultipliers, Disable/RequestMipStatsReport, DebugHardwareStatus |
| Retail answers (no validation, capture or resource registry) | Validate*, Validation*, *Resource*, *Owner*, Driver*InProgress/TriggerCapture, Razor*, GetGpu{Block,Info}Status, GetShader{Status,ProgramBaseAddress}, GetLastWaitedAddress, GetProtectionFaultTimeStamp, GetPhysicalCounterFromVirtualized, IsUserPaEnabled, LogicalCuIndexToPhysicalCuIndex |
| VideoOut | Open, Close, RegisterBuffers, UnregisterBuffers, SetBufferAttribute, SetFlipRate (handle checked now), SetWindowModeMargins (accepted, not applied) |

## What the game really calls (2026-12-29, from the 1.09 program)
The program calls 21 of the 113 imports, each from one wrapper (0x1177e00-0x117a300): of draws `DrawIndex` and `DrawIndexAuto`, of dispatches `DispatchDirect`; shader setters for all stages; submit, flip, events.
`DrawIndexMultiInstanced`, `DrawOpaqueAuto`, every indirect draw and dispatch, and `MapComputeQueue` are never called (no call, jump, pointer or relocation to their stubs): nothing is lost and there are no compute queues, so their missing packets (`CopyData`, `CondExec`, `SetUconfigReg`) cannot matter.
Packets the program writes itself: `Nop`, `IndexType`, `WaitRegMem`, `EventWrite`, `EventWriteEop`, `DmaData`, `AcquireMem`, `SetContextReg`, `SetUconfigReg`: all handled on the graphics ring. (Found as constants stored by the code; a header put together at run time would be missed.)

## Video out
- Reports 1920x1080, 59.94 Hz, vblank 60 Hz (BB_VBLANK_HZ unset), flip rate as the game sets it. Base PS4 (IsNeoMode 0).
- Buffers: A8R8G8B8 / A8B8G8R8 sRGB, A2R10G10B10 (also sRGB, BT2020 PQ). A16R16G16B16 float stops with an assert, as in shadPS4.
- HDR only with BB_HDR=1 and a title that declares it; the query for it is not among the imports.
- Tessellation and geometry pipeline stages are present in the pipeline cache; GS on chip and stream out are not.

## What now depends on the title (gpu/shim/bbport_title.h: weak `title_is_bloodborne()`)
Eboot patchers; BB_GUEST_IN_PLACE (copy mode for others, BB_UMA still allowed); heap slot wrappers; frames running ahead of the GPU
(BB_SUBMIT_AHEAD 0 for others); temporal upscaler off, native preset, no object motion; forced 16x anisotropy.
PM4 GET_LOD_STATS on a compute queue is logged once, no longer fatal.

## Tested
Changed .cpp files compile for arm64 Android with NDK 29 (RelWithDebInfo, no LTO, online module off). No link, no run, no test program:
the new packet writers and the liverpool cases have never executed.

## Open / try on the device
- Log lines "is not done", "Unknown PM4 type 3 opcode" (compute queues lack CopyData, CondExec, SetUconfigReg, as shadPS4), "flip queue is full".
- Start with BB_UPSCALER=none BB_FPS=30; do not set BB_GUEST_IN_PLACE. Occlusion queries report "visible" (BB_OCCLUSION_QUERIES needs in-place memory).
- Draws with no pixel shader, target or buffer write are still skipped (Adreno hang); right unless stream out is used.
- The default title_is_bloodborne() reads the profile chosen in bbgpu_init; a strong definition must be exported to libbbgpu.so.
- Building here needed gpu/third_party/{fsr-vulkan,imgui}, empty in this repository (copies used for the compile, then removed), and
  Bionic .pc files with their old folder rewritten.

## States without an answer no longer end the game (`video_core/bb_odd.h`)

Where the renderer stopped on a state a game can set, it now prints `GPU: odd state, going on with a fallback: <what> (<value>) at <file>:<line>` (the first four times at each place) and goes on: unknown compare, stencil, blend, logic, sampler and swizzle values, primitive types and polygon modes (the usual value); unknown colour or depth formats (one of the same size); unknown tile modes (linear or plain values) and linear-general textures; image types; two images at one address that cannot be joined; a primitive restart index other than -1; DMA fills not in whole words; unknown PM4 packets on the graphics, constant and compute streams (skipped); DMA and WriteData to registers or GDS (skipped). `BB_STRICT_STATE=1` stops as before. The picture may be wrong at such a draw: the line says where to look.

Left as asserts: the renderer's own bookkeeping (images, buffers, views), Vulkan calls that fail, device loss, video-out buffers of 64 bits (set once at start), a command stream that is not PM4 at all (type other than 3: nothing after it can be read).
