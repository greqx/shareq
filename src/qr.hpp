// Copyright (c) 2026 Greg
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace qr {

enum Ecc { Low = 0, Medium = 1, Quartile = 2, High = 3 };

struct Code {
    int size = 0;
    std::vector<uint8_t> modules;  // size*size, 1 = dark

    bool dark(int x, int y) const {
        return modules[static_cast<size_t>(y) * size + x] != 0;
    }
};

// encodes text in byte mode, mask < 0 picks the lowest penalty mask,
// version 0 picks the smallest version that fits
Code encode(const std::string& text, int ecc = Medium, int mask = -1, int version = 0);

}
