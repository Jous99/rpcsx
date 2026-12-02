#pragma once

// Windows implementation of rpcsx/host/File.hpp. Include that header instead.

namespace rpcsx::host {
// TODO(windows-port): host files are not ported yet; report them as never
// ready so that kqueue filters on them stay idle.
inline bool isReadReady(int) { return false; }
inline bool isWriteReady(int) { return false; }
} // namespace rpcsx::host
