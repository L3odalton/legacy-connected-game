// Present back-pressure: keeps the game from running far ahead of the frames
// actually shown on screen.
//
// The guest swaps into a 3-image mailbox and the host presenter shows the
// newest image whenever the UI thread paints. Nothing ties the guest's frame
// rate to presentation, so uncapped (or above what the GPU and the desktop
// compositor can present) the game keeps the GPU saturated while presents fall
// further and further behind: measured on-screen rates decayed from ~200 to
// ~10 fps within seconds while the game kept swapping at ~200/s.
//
// The command processor calls WaitForPresenter() after each guest swap; it
// blocks until at most NHL_PRESENT_AHEAD swaps (default and minimum 1) have
// not been shown, with a short timeout. 1 means the game waits until its frame is
// on screen: the old default (2 swaps behind the newest shown frame) rendered
// about 3 frames per present, and on an iGPU-class GPU that showed ~60 of the
// ~176 frames rendered each second. The UI-thread paint
// (the enhancements overlay draws once per present) reports progress through
// NotePresentedSwap(). If nothing has been presented recently (minimized or
// hidden window), the wait still holds the game to about 60 frames a second.

#pragma once

#include <cstdint>

namespace nhl::graphics {

// UI thread, once per present that showed guest swap number `swap` (the count
// from VkSwapCount() at that time).
void NotePresentedSwap(uint64_t swap);

// Command-processor thread, after guest swap number `swap` handed its image to the
// presenter.
void WaitForPresenter(uint64_t swap);

// Command-processor thread, instead of WaitForPresenter when swap number `swap` had
// no image for the presenter (a frame skipped for a new pipeline, an error): no
// paint will follow, so the swap counts as done at once for both waits. Only a long
// run of such swaps is held to about 60 a second. Returns the time held in ms.
double NoteSkippedSwap(uint64_t swap);

// Game thread, before a swap: waits until a new guest frame has been painted
// since the last call (returns at once if one has been). With a FIFO swapchain
// the paint waits for the display, so this hands the display's clock to the game
// thread; without it only the command processor would be held, and the game
// thread runs frames ahead of it in bursts. Same timeouts as WaitForPresenter.
void WaitForNextPaint();

}  // namespace nhl::graphics
