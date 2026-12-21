// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#include "pbr_tests.h"

#include <cstdio>
#include <fstream>
#include <iterator>

namespace pbr_tests {
namespace {
int failures = 0;
int checks = 0;
}  // namespace

void expect(bool ok, const std::string& what) {
    ++checks;
    if (!ok) {
        std::printf("FAILED: %s\n", what.c_str());
        ++failures;
    }
}

int result() {
    std::printf("%d checks, %d failed\n", checks, failures);
    return failures == 0 && checks > 0 ? 0 : 1;
}

std::vector<std::string> lines_of(const std::string& path) {
    std::ifstream in(path);
    expect(in.good(), path + " can be read");
    std::vector<std::string> out;
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (!line.empty() && line[0] != '#') {
            out.push_back(line);
        }
    }
    return out;
}

Bytes bytes_of(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    expect(in.good(), path + " can be read");
    const std::vector<char> all{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    return {all.data(), all.size()};
}

}  // namespace pbr_tests
