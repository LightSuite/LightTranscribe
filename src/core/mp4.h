#pragma once
#include <cstddef>
#include <cstdint>

// Seconds that the first sound track of an MP4 or MOV waits before it starts: its edit list says so, and
// Windows does not read it. `moov` is what that box has inside. 0 if there is no wait.
double mp4_sound_delay(const uint8_t* moov, size_t size);
