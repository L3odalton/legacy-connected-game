// The game's text language, without its picker at the start (shared/app/language.cpp).
#pragma once

#include <filesystem>

namespace nhl::language {

// Reads <user_root>\language.txt; English without it.
void Initialize(const std::filesystem::path& user_root);

}  // namespace nhl::language
