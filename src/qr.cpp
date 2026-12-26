// Copyright (c) 2026 Greg
#include "qr.hpp"

#include <algorithm>
#include <climits>
#include <stdexcept>

namespace qr {
namespace {

const int ECC_PER_BLOCK[4][41] = {
    {-1, 7, 10, 15, 20, 26, 18, 20, 24, 30, 18, 20, 24, 26, 30, 22, 24, 28, 30, 28,
     28, 28, 28, 30, 30, 26, 28, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30},
    {-1, 10, 16, 26, 18, 24, 16, 18, 22, 22, 26, 30, 22, 22, 24, 24, 28, 28, 26, 26,
     26, 26, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28},
    {-1, 13, 22, 18, 26, 18, 24, 18, 22, 20, 24, 28, 26, 24, 20, 30, 24, 28, 28, 26,
     30, 28, 30, 30, 30, 30, 28, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30},
    {-1, 17, 28, 22, 16, 22, 28, 26, 26, 24, 28, 24, 28, 22, 24, 24, 30, 28, 28, 26,
     28, 30, 24, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30},
};

const int BLOCK_COUNT[4][41] = {
    {-1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 4, 4, 4, 4, 4, 6, 6, 6, 6, 7,
     8, 8, 9, 9, 10, 12, 12, 12, 13, 14, 15, 16, 17, 18, 19, 19, 20, 21, 22, 24, 25},
    {-1, 1, 1, 1, 2, 2, 4, 4, 4, 5, 5, 5, 8, 9, 9, 10, 10, 11, 13, 14,
     16, 17, 17, 18, 20, 21, 23, 25, 26, 28, 29, 31, 33, 35, 37, 38, 40, 43, 45, 47, 49},
    {-1, 1, 1, 2, 2, 4, 4, 6, 6, 8, 8, 8, 10, 12, 16, 12, 17, 16, 18, 21,
     20, 23, 23, 25, 27, 29, 34, 34, 35, 38, 40, 43, 45, 48, 51, 53, 56, 59, 62, 65, 68},
    {-1, 1, 1, 2, 4, 4, 4, 5, 6, 8, 8, 11, 11, 16, 16, 18, 16, 19, 21, 25,
     25, 25, 34, 30, 32, 35, 37, 40, 42, 45, 48, 51, 54, 57, 60, 63, 66, 70, 74, 77, 81},
};

int rawDataBits(int version) {
    int bits = (16 * version + 128) * version + 64;
    if (version >= 2) {
        int align = version / 7 + 2;
        bits -= (25 * align - 10) * align - 55;
        if (version >= 7) bits -= 36;
    }
    return bits;
}

int dataCodewords(int version, int ecc) {
    return rawDataBits(version) / 8 - ECC_PER_BLOCK[ecc][version] * BLOCK_COUNT[ecc][version];
}

uint8_t gfMul(uint8_t x, uint8_t y) {
    int z = 0;
    for (int i = 7; i >= 0; i--) {
        z = (z << 1) ^ ((z >> 7) * 0x11D);
        z ^= ((y >> i) & 1) * x;
    }
    return static_cast<uint8_t>(z);
}

std::vector<uint8_t> rsDivisor(int degree) {
    std::vector<uint8_t> div(degree);
    div[degree - 1] = 1;
    uint8_t root = 1;
    for (int i = 0; i < degree; i++) {
        for (int j = 0; j < degree; j++) {
            div[j] = gfMul(div[j], root);
            if (j + 1 < degree) div[j] ^= div[j + 1];
        }
        root = gfMul(root, 2);
    }
    return div;
}

std::vector<uint8_t> rsRemainder(const std::vector<uint8_t>& data, const std::vector<uint8_t>& div) {
    std::vector<uint8_t> rem(div.size(), 0);
    for (uint8_t byte : data) {
        uint8_t factor = static_cast<uint8_t>(byte ^ rem[0]);
        rem.erase(rem.begin());
        rem.push_back(0);
        for (size_t i = 0; i < rem.size(); i++) rem[i] ^= gfMul(div[i], factor);
    }
    return rem;
}

struct BitBuffer {
    std::vector<uint8_t> bits;

    void append(uint32_t value, int count) {
        for (int i = count - 1; i >= 0; i--) bits.push_back(static_cast<uint8_t>((value >> i) & 1));
    }
    size_t size() const { return bits.size(); }
};

class Builder {
public:
    Builder(int version, int ecc)
        : version_(version), size_(version * 4 + 17), ecc_(ecc),
          modules_(static_cast<size_t>(size_) * size_, 0),
          function_(static_cast<size_t>(size_) * size_, 0) {}

    Code build(const std::vector<uint8_t>& codewords, int mask) {
        drawFunctionPatterns();
        drawCodewords(codewords);
        if (mask < 0) mask = pickMask();
        applyMask(mask);
        drawFormatBits(mask);

        Code code;
        code.size = size_;
        code.modules = modules_;
        return code;
    }

private:
    uint8_t& cell(int x, int y) { return modules_[static_cast<size_t>(y) * size_ + x]; }
    bool at(int x, int y) const { return modules_[static_cast<size_t>(y) * size_ + x] != 0; }

    void setFunction(int x, int y, bool dark) {
        cell(x, y) = dark ? 1 : 0;
        function_[static_cast<size_t>(y) * size_ + x] = 1;
    }

    std::vector<int> alignmentPositions() const {
        if (version_ == 1) return {};
        int count = version_ / 7 + 2;
        int step = version_ == 32 ? 26 : (version_ * 4 + count * 2 + 1) / (count * 2 - 2) * 2;
        std::vector<int> pos(count);
        pos[0] = 6;
        for (int i = count - 1, p = size_ - 7; i >= 1; i--, p -= step) pos[i] = p;
        return pos;
    }

    void drawFinder(int cx, int cy) {
        for (int dy = -4; dy <= 4; dy++) {
            for (int dx = -4; dx <= 4; dx++) {
                int dist = std::max(std::abs(dx), std::abs(dy));
                int x = cx + dx, y = cy + dy;
                if (x >= 0 && x < size_ && y >= 0 && y < size_)
                    setFunction(x, y, dist != 2 && dist != 4);
            }
        }
    }

    void drawAlignment(int cx, int cy) {
        for (int dy = -2; dy <= 2; dy++) {
            for (int dx = -2; dx <= 2; dx++) {
                int dist = std::max(std::abs(dx), std::abs(dy));
                setFunction(cx + dx, cy + dy, dist != 1);
            }
        }
    }

    void drawFunctionPatterns() {
        for (int i = 0; i < size_; i++) {
            setFunction(6, i, i % 2 == 0);
            setFunction(i, 6, i % 2 == 0);
        }

        drawFinder(3, 3);
        drawFinder(size_ - 4, 3);
        drawFinder(3, size_ - 4);

        std::vector<int> pos = alignmentPositions();
        for (size_t i = 0; i < pos.size(); i++) {
            for (size_t j = 0; j < pos.size(); j++) {
                bool corner = (i == 0 && j == 0) || (i == 0 && j == pos.size() - 1) ||
                              (i == pos.size() - 1 && j == 0);
                if (!corner) drawAlignment(pos[i], pos[j]);
            }
        }

        drawFormatBits(0);
        drawVersionBits();
    }

    void drawFormatBits(int mask) {
        static const int eccBits[4] = {1, 0, 3, 2};  // L, M, Q, H
        int data = eccBits[ecc_] << 3 | mask;
        int rem = data;
        for (int i = 0; i < 10; i++) rem = (rem << 1) ^ ((rem >> 9) * 0x537);
        int bits = (data << 10 | rem) ^ 0x5412;

        for (int i = 0; i <= 5; i++) setFunction(8, i, (bits >> i & 1) != 0);
        setFunction(8, 7, (bits >> 6 & 1) != 0);
        setFunction(8, 8, (bits >> 7 & 1) != 0);
        setFunction(7, 8, (bits >> 8 & 1) != 0);
        for (int i = 9; i < 15; i++) setFunction(14 - i, 8, (bits >> i & 1) != 0);

        for (int i = 0; i < 8; i++) setFunction(size_ - 1 - i, 8, (bits >> i & 1) != 0);
        for (int i = 8; i < 15; i++) setFunction(8, size_ - 15 + i, (bits >> i & 1) != 0);
        setFunction(8, size_ - 8, true);
    }

    void drawVersionBits() {
        if (version_ < 7) return;
        int rem = version_;
        for (int i = 0; i < 12; i++) rem = (rem << 1) ^ ((rem >> 11) * 0x1F25);
        int bits = version_ << 12 | rem;
        for (int i = 0; i < 18; i++) {
            bool dark = (bits >> i & 1) != 0;
            int a = size_ - 11 + i % 3, b = i / 3;
            setFunction(a, b, dark);
            setFunction(b, a, dark);
        }
    }

    void drawCodewords(const std::vector<uint8_t>& codewords) {
        size_t i = 0;
        for (int right = size_ - 1; right >= 1; right -= 2) {
            if (right == 6) right = 5;
            for (int vert = 0; vert < size_; vert++) {
                for (int j = 0; j < 2; j++) {
                    int x = right - j;
                    bool upward = ((right + 1) & 2) == 0;
                    int y = upward ? size_ - 1 - vert : vert;
                    if (!function_[static_cast<size_t>(y) * size_ + x] && i < codewords.size() * 8) {
                        cell(x, y) = (codewords[i >> 3] >> (7 - (i & 7))) & 1;
                        i++;
                    }
                }
            }
        }
    }

    static bool maskBit(int mask, int x, int y) {
        switch (mask) {
        case 0: return (x + y) % 2 == 0;
        case 1: return y % 2 == 0;
        case 2: return x % 3 == 0;
        case 3: return (x + y) % 3 == 0;
        case 4: return (x / 3 + y / 2) % 2 == 0;
        case 5: return x * y % 2 + x * y % 3 == 0;
        case 6: return (x * y % 2 + x * y % 3) % 2 == 0;
        default: return ((x + y) % 2 + x * y % 3) % 2 == 0;
        }
    }

    void applyMask(int mask) {
        for (int y = 0; y < size_; y++) {
            for (int x = 0; x < size_; x++) {
                if (!function_[static_cast<size_t>(y) * size_ + x] && maskBit(mask, x, y))
                    cell(x, y) ^= 1;
            }
        }
    }

    long penalty() const {
        long result = 0;

        for (int y = 0; y < size_; y++) {
            int run = 1;
            for (int x = 1; x < size_; x++) {
                if (at(x, y) == at(x - 1, y)) {
                    run++;
                } else {
                    if (run >= 5) result += 3 + run - 5;
                    run = 1;
                }
            }
            if (run >= 5) result += 3 + run - 5;
        }

        for (int x = 0; x < size_; x++) {
            int run = 1;
            for (int y = 1; y < size_; y++) {
                if (at(x, y) == at(x, y - 1)) {
                    run++;
                } else {
                    if (run >= 5) result += 3 + run - 5;
                    run = 1;
                }
            }
            if (run >= 5) result += 3 + run - 5;
        }

        for (int y = 0; y + 1 < size_; y++) {
            for (int x = 0; x + 1 < size_; x++) {
                bool c = at(x, y);
                if (c == at(x + 1, y) && c == at(x, y + 1) && c == at(x + 1, y + 1)) result += 3;
            }
        }

        static const int finderA[11] = {1, 0, 1, 1, 1, 0, 1, 0, 0, 0, 0};
        static const int finderB[11] = {0, 0, 0, 0, 1, 0, 1, 1, 1, 0, 1};
        for (int y = 0; y < size_; y++) {
            for (int x = 0; x + 11 <= size_; x++) {
                bool a = true, b = true;
                for (int i = 0; i < 11; i++) {
                    bool v = at(x + i, y);
                    if (v != (finderA[i] != 0)) a = false;
                    if (v != (finderB[i] != 0)) b = false;
                }
                if (a) result += 40;
                if (b) result += 40;
            }
        }
        for (int x = 0; x < size_; x++) {
            for (int y = 0; y + 11 <= size_; y++) {
                bool a = true, b = true;
                for (int i = 0; i < 11; i++) {
                    bool v = at(x, y + i);
                    if (v != (finderA[i] != 0)) a = false;
                    if (v != (finderB[i] != 0)) b = false;
                }
                if (a) result += 40;
                if (b) result += 40;
            }
        }

        int darkCount = 0;
        for (uint8_t m : modules_) darkCount += m != 0;
        int total = size_ * size_;
        int k = (std::abs(darkCount * 20 - total * 10) + total - 1) / total - 1;
        result += k * 10;

        return result;
    }

    int pickMask() {
        int best = 0;
        long bestScore = LONG_MAX;
        for (int mask = 0; mask < 8; mask++) {
            applyMask(mask);
            drawFormatBits(mask);
            long score = penalty();
            if (score < bestScore) {
                bestScore = score;
                best = mask;
            }
            applyMask(mask);
        }
        return best;
    }

    int version_;
    int size_;
    int ecc_;
    std::vector<uint8_t> modules_;
    std::vector<uint8_t> function_;
};

}

Code encode(const std::string& text, int ecc, int mask, int version) {
    if (ecc < 0 || ecc > 3) throw std::invalid_argument("bad error correction level");
    if (mask > 7) throw std::invalid_argument("bad mask");
    if (version < 0 || version > 40) throw std::invalid_argument("bad version");

    const size_t length = text.size();

    if (version == 0) {
        for (int v = 1; v <= 40; v++) {
            int countBits = v <= 9 ? 8 : 16;
            if (4 + countBits + static_cast<long>(length) * 8 <= static_cast<long>(dataCodewords(v, ecc)) * 8) {
                version = v;
                break;
            }
        }
        if (version == 0) throw std::runtime_error("text does not fit in a QR code");
    }

    const int countBits = version <= 9 ? 8 : 16;
    const int capacityBits = dataCodewords(version, ecc) * 8;
    if (4 + countBits + static_cast<long>(length) * 8 > capacityBits)
        throw std::runtime_error("text does not fit in version " + std::to_string(version));

    BitBuffer buffer;
    buffer.append(0x4, 4);
    buffer.append(static_cast<uint32_t>(length), countBits);
    for (unsigned char ch : text) buffer.append(ch, 8);

    buffer.append(0, std::min(4, capacityBits - static_cast<int>(buffer.size())));
    while (buffer.size() % 8 != 0) buffer.bits.push_back(0);

    std::vector<uint8_t> data;
    data.reserve(capacityBits / 8);
    for (size_t i = 0; i < buffer.size(); i += 8) {
        uint8_t byte = 0;
        for (int j = 0; j < 8; j++) byte = static_cast<uint8_t>((byte << 1) | buffer.bits[i + j]);
        data.push_back(byte);
    }
    for (int pad = 0xEC; static_cast<int>(data.size()) < capacityBits / 8; pad ^= 0xEC ^ 0x11)
        data.push_back(static_cast<uint8_t>(pad));

    const int numBlocks = BLOCK_COUNT[ecc][version];
    const int eccLength = ECC_PER_BLOCK[ecc][version];
    const int totalCodewords = rawDataBits(version) / 8;
    const int shortBlockLength = totalCodewords / numBlocks;
    const int numShortBlocks = numBlocks - totalCodewords % numBlocks;
    const int shortDataLength = shortBlockLength - eccLength;

    std::vector<std::vector<uint8_t>> blocks;
    std::vector<std::vector<uint8_t>> eccBlocks;
    std::vector<uint8_t> divisor = rsDivisor(eccLength);

    size_t offset = 0;
    for (int i = 0; i < numBlocks; i++) {
        int count = shortDataLength + (i < numShortBlocks ? 0 : 1);
        std::vector<uint8_t> block(data.begin() + offset, data.begin() + offset + count);
        offset += count;
        eccBlocks.push_back(rsRemainder(block, divisor));
        blocks.push_back(std::move(block));
    }

    std::vector<uint8_t> codewords;
    codewords.reserve(totalCodewords);
    for (int i = 0; i <= shortDataLength; i++) {
        for (int j = 0; j < numBlocks; j++) {
            if (i < static_cast<int>(blocks[j].size())) codewords.push_back(blocks[j][i]);
        }
    }
    for (int i = 0; i < eccLength; i++) {
        for (int j = 0; j < numBlocks; j++) codewords.push_back(eccBlocks[j][i]);
    }

    return Builder(version, ecc).build(codewords, mask);
}

}
