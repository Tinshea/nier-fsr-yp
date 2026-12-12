// Research: is the graphics card busy all the time? (notes/bench/b4.md, "The game's models waste vertex work".)
// bench/gpu_timer measures from the first submission of a frame to Present, idle time included; a wait in Present does
// not prove the card is busy either. Here every submission to every queue gets a time stamp before and after it.
//
// nier_fsr_bench\gaps.txt holding a number of frames starts it (then the file is deleted). The result goes to
// nier_fsr_bench\gaps_result.csv, all times in microseconds on the processor's clock:
//   S,frame,queue,type,lists,thread,submitted,start,end   one submission (type 0 direct, 2 compute)
//   P,frame,time                                          one Present of the game
// Read with tools/bench/gpu_gaps.py. Costs two small command lists per submission while it runs, one atomic load otherwise.
#pragma once

#include <d3d12.h>

#include <functional>

namespace bench::gpu_gaps {

using Submit = std::function<void(UINT, ID3D12CommandList* const*)>;

// Hooked ExecuteCommandLists, any queue, any thread. Calls `submit` exactly once, with two more lists when measuring.
void on_execute(ID3D12CommandQueue* queue, UINT count, ID3D12CommandList* const* lists, const Submit& submit);
// Before the game's Present.
void on_present();
bool running();

}  // namespace bench::gpu_gaps
