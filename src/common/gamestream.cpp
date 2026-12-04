// Copyright 2026 Azahar Emulator Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

#include <algorithm>
#include "common/gamestream.h"

namespace Gamestream {

namespace {
Options options;
}

const Options& GetOptions() {
    return options;
}

void SetOptions(const Options& new_options) {
    options = new_options;
}

bool IsValidShareName(const std::string& name) {
    return !name.empty() && name.size() <= 40 && std::all_of(name.begin(), name.end(), [](char c) {
        return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
               c == '_' || c == '-';
    });
}

} // namespace Gamestream
