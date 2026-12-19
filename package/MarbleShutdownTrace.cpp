// SPDX-License-Identifier: BSD-2-Clause-Patent
// Shutdown phase trace for the iOS 18 marble kernel. Marks are appended from
// reboot_kernel(), PEHaltRestartInternal() and the panic path. The buffer is
// fixed-size and lock-free because marks run during shutdown and panic, where
// allocation and blocking are unsafe. RootStage reads the trace with the
// kernel log through native_root_block_capture_log().
#include <string.h>

namespace {
constexpr unsigned traceBytes = 2048;
char trace[traceBytes];
unsigned traceUsed;
}

extern "C" void native_marble_shutdown_mark(const char *text)
{
    if (!text) return;
    const unsigned length = unsigned(strlen(text));
    if (traceUsed + length + 1 >= traceBytes) return;
    memcpy(trace + traceUsed, text, length);
    traceUsed += length;
    trace[traceUsed++] = '\n';
    trace[traceUsed] = 0;
}

extern "C" unsigned native_marble_shutdown_report(char *out, unsigned capacity)
{
    if (!out || !capacity) return 0;
    const unsigned count = traceUsed < capacity - 1 ? traceUsed : capacity - 1;
    memcpy(out, trace, count);
    out[count] = 0;
    return count;
}
