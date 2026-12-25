// NHL_PGO_RUNTIME_DUMP=<path>: with an instrumented rexruntime.dll beside the game
// (tools/build/_ffx_sdk_pgogen.bat), write the DLL's execution counts and end the process as soon as
// that file exists (tools/e2e/sdk_pgo_capture.ps1). Nothing with a normal runtime.
#pragma once

namespace nhl::pgo {
#ifdef _WIN32
void WriteRuntimeProfileOnRequest();
#else
inline void WriteRuntimeProfileOnRequest() {}
#endif
}  // namespace nhl::pgo
