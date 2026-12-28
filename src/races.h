#pragma once
#include <string>
#include <vector>

#include "ast.h"

struct RaceIssue {
    Pos pos;
    std::string message;
    std::vector<std::string> notes;
};

// Returns every reason why the iterations of this loop cannot safely run at the
// same time. An empty result means the loop is proven safe.
std::vector<RaceIssue> find_races(const Stmt& loop);
