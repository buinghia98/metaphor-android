// SPDX-License-Identifier: GPL-2.0-or-later
// What the recompiler needs from the rest of the GPU library, for the host program: the logger and
// assert report to the parent process (host.cpp), files and paths do nothing.
#include <csetjmp>
#include <cstdint>
#include <cstdlib>
#include <string>

#include "common/assert.h"
#include "common/io_file.h"
#include "common/logging/log.h"
#include "common/path_util.h"

void HostLog(const char* file, int line, const std::string& message);

void assert_fail_impl() {
    std::abort();
}
void unreachable_impl() {
    std::abort();
}

namespace Common::Log {
bool ShouldLog(Level level) {
    return level >= Level::warn; // warnings too: they may change what is drawn
}
void Write(std::string_view, Level, const char* file, int line, const char*,
           std::string&& message) {
    HostLog(file, line, message);
}
} // namespace Common::Log

namespace Common::FS {
const std::filesystem::path& GetUserPath(PathType) {
    static const std::filesystem::path none{"/nonexistent"};
    return none;
}
IOFile::IOFile(const std::filesystem::path&, FileAccessMode, FileType, FileShareFlag) {}
IOFile::~IOFile() = default;
} // namespace Common::FS

extern "C" {
std::uint64_t runtime_disabled_optimizations;
__thread sigjmp_buf* runtime_fault_recover;
}
