#pragma once

#include <vector>

#include "Usings.h"

namespace ob
{

struct LevelInfo
{
    Price price_;
    Volume quantity_;

    friend bool operator==(const LevelInfo&, const LevelInfo&) = default;
};

using LevelInfos = std::vector<LevelInfo>;

} // namespace ob
