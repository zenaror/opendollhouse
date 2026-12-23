/* SPDX-License-Identifier: MPL-2.0 */
#include "StdioCapture.h"
#include "platform/common/NewlibSessionLog.h"
#include <psp2/kernel/clib.h>

// These SDK symbols select the streams used by the active newlib thread. Its
// printf and the installed stdout macro can address different FILE objects.
extern "C" struct _reent* __getreent(void);
extern "C" void __sinit(struct _reent*);

namespace odh::vita {

void CaptureStdio() {
#if !defined(ODH_VITA_PSP2_TOOLING)
    auto* thread = __getreent();
    if (!_impure_ptr || !thread) {
        sceClibPrintf("OpenDollhouse: cannot locate Vita stdio\n");
        return;
    }
    __sinit(_impure_ptr);
    if (thread != _impure_ptr) __sinit(thread);
    const auto capture = [](FILE* stream, const char* name) {
        if (odh::console::CaptureStream(stream))
            std::fprintf(stream, "[vita-stdio] stream=%s ready=1 sink=ram\n", name);
        else sceClibPrintf("OpenDollhouse: cannot capture Vita %s\n", name);
    };
    capture(_impure_ptr->_stdout, "legacy-stdout");
    capture(_impure_ptr->_stderr, "legacy-stderr");
    if (thread != _impure_ptr) {
        capture(thread->_stdout, "thread-stdout");
        capture(thread->_stderr, "thread-stderr");
    }
#endif
}

}
