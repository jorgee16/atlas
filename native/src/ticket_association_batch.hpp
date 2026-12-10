#pragma once
#include "atlas/core.hpp"
#include <filesystem>
#include <iosfwd>

namespace atlas::ticket_batch {
using GraphStep = void (*)(const Graph&,std::istream&,std::ostream&);
void compile(const Graph&,const std::filesystem::path& graphPath,
    const std::filesystem::path& repo,const std::filesystem::path& evidence,
    const std::filesystem::path& output,GraphStep geometry,GraphStep stations,GraphStep topology);
void selfTest();
}
