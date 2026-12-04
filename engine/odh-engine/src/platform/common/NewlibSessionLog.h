/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

#include <sys/reent.h>
#include "SessionLog.h"

namespace odh::console {

inline SessionLog& CapturedLog() {
    static SessionLog log;
    return log;
}

inline _READ_WRITE_RETURN_TYPE CaptureWrite(_reent*, void*, const char* bytes, _READ_WRITE_BUFSIZE_TYPE count) {
    if (count > 0) CapturedLog().Append(bytes, static_cast<size_t>(count));
    return static_cast<_READ_WRITE_RETURN_TYPE>(count);
}

inline bool CaptureStream(FILE* stream) {
    if (!stream) return false;
    if (stream->_write == CaptureWrite) return true;
    if (std::setvbuf(stream, nullptr, _IONBF, 0) != 0) return false;
    // Keep the SDK's FILE objects and descriptor ownership. Legacy calls and
    // explicit fflush now reach a RAM sink through the same newlib callback.
    stream->_write = CaptureWrite;
    return true;
}

}
