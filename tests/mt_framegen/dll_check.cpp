// SPDX-License-Identifier: GPL-3.0-or-later
// Mac check: does Bloodframe's own reader accept a Lossless.dll, and which models does it hold?
// Prints counts only, nothing of the file. Built by run.sh against the Bloodframe source.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <exception>
#include "extract/extract.hpp"

int main(int argc, char** argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: dll_check Lossless.dll\n");
        return 2;
    }
    Extract::setDllPath(argv[1]);
    bool lsfg31 = false, lsfg4 = false;
    try {
        Extract::extractShaders();
        lsfg31 = true;
    } catch (const std::exception&) {
    }
    try {
        Extract::extractShaders(401, 432, "LSFG 4.0 needs Lossless Scaling 3.3 or newer");
        lsfg4 = true;
    } catch (const std::exception&) {
    }
    std::printf("LSFG 3.1: %s\nLSFG 4.0: %s\n", lsfg31 ? "yes" : "no", lsfg4 ? "yes" : "no");
    if (lsfg31) {
        // The SPIR-V sets of LSFG 3.1: the DXBC resource id plus 49 (FP16) or 98 (FP32), bb_spirv.cpp.
        for (const int offset : {49, 98}) {
            int have = 0, total = 0;
            for (const auto& name : Extract::getShaderNames()) {
                const auto module = Extract::getResource(Extract::getShaderId(name) + offset);
                std::uint32_t magic = 0;
                if (module.size() >= 4) {
                    std::memcpy(&magic, module.data(), 4);
                }
                have += magic == 0x07230203u;
                ++total;
            }
            std::printf("LSFG 3.1 %s SPIR-V: %d of %d shaders\n", offset == 49 ? "FP16" : "FP32", have, total);
        }
    }
    return lsfg31 || lsfg4 ? 0 : 1;
}
