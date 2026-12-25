// Dev build or release build. Both are the same objects; only build_kind.cpp is compiled twice
// (documentation/workflows/release-build.md). The dev build reads every NHL_* and REX_* variable
// and command line flag. In the release build those a player has no use for are taken away before
// anything reads them: test goals, seeds, scripted input, netplay and diagnostic switches.
#pragma once

#include <string>
#include <string_view>

namespace nhl::build_kind {

bool Release();

// "release 93be8cdd"; a "+" after the commit: built from changed files.
const char* Line();

// Release build only: the variables that were set and taken away, "NHL_A, NHL_B".
const std::string& TakenVariables();

// Whether this build takes a variable, or a flag of the SDK (rex/cvar.h), from outside.
bool TakesVariable(std::string_view name);
bool TakesFlag(std::string_view name);

}  // namespace nhl::build_kind
