#include "deepsuki/qqnt/util/qr_code.hpp"

#include <zlib.h>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <limits>
#include <span>

namespace deepsuki::qqnt::util {
namespace {

struct VersionSpec {
    int version;
    int numBlocks;
    int ecPerBlock;
    int dataCodewords;
};

// ISO/IEC 18004 Versions 1..15, Error Correction Level L.
constexpr std::array<VersionSpec, 15> kVersionSpecsL{{
    {1, 1, 7, 19},
    {2, 1, 10, 34},
    {3, 1, 15, 55},
    {4, 1, 20, 80},
    {5, 1, 26, 108},
    {6, 2, 18, 136},
    {7, 2, 20, 156},
    {8, 2, 24, 194},
    {9, 2, 30, 232},
    {10, 4, 18, 274},
    {11, 4, 20, 324},
    {12, 4, 24, 370},
    {13, 4, 26, 428},
    {14, 4, 30, 461},
    {15, 6, 22, 523},
}};

std::uint8_t gfMul(std::uint8_t a, std::uint8_t b) noexcept {
    std::uint8_t res = 0;
    for (int i = 0; i < 8; ++i) {
        if ((b & 1U) != 0) {
            res ^= a;
        }
        const bool hi = (a & 0x80U) != 0;
        a = static_cast<std::uint8_t>(a << 1);
        if (hi) {
            a ^= 0x1DU;  // GF(256) primitive polynomial x^8 + x^4 + x^3 + x^2 + 1 (0x11D)
        }
        b = static_cast<std::uint8_t>(b >> 1);
    }
    return res;
}

std::vector<std::uint8_t> computeRsDivisor(int degree) {
    std::vector<std::uint8_t> poly(static_cast<std::size_t>(degree), 0);
    poly.back() = 1;
    std::uint8_t root = 1;
    for (int i = 0; i < degree; ++i) {
        for (int j = 0; j < degree; ++j) {
            poly[static_cast<std::size_t>(j)] = gfMul(poly[static_cast<std::size_t>(j)], root);
            if (j + 1 < degree) {
                poly[static_cast<std::size_t>(j)] ^= poly[static_cast<std::size_t>(j + 1)];
            }
        }
        root = gfMul(root, 0x02U);
    }
    return poly;
}

std::vector<std::uint8_t> computeRsRemainder(
    std::span<const std::uint8_t> data,
    std::span<const std::uint8_t> divisor) {
    std::vector<std::uint8_t> rem(divisor.size(), 0);
    for (const std::uint8_t b : data) {
        const std::uint8_t factor = static_cast<std::uint8_t>(b ^ rem[0]);
        std::copy(rem.begin() + 1, rem.end(), rem.begin());
        rem.back() = 0;
        for (std::size_t i = 0; i < divisor.size(); ++i) {
            rem[i] ^= gfMul(divisor[i], factor);
        }
    }
    return rem;
}

void appendBits(std::vector<std::uint8_t>& bytes, int& bitCount, std::uint32_t value, int nBits) {
    for (int i = nBits - 1; i >= 0; --i) {
        if ((bitCount % 8) == 0) {
            bytes.push_back(0);
        }
        if (((value >> i) & 1U) != 0) {
            bytes.back() |= static_cast<std::uint8_t>(1U << (7 - (bitCount % 8)));
        }
        ++bitCount;
    }
}

std::vector<int> alignmentCenters(int version) {
    if (version <= 1) {
        return {};
    }
    const int size = version * 4 + 17;
    const int numAlign = version / 7 + 2;
    const int step = (numAlign == 2)
                         ? (size - 13)
                         : (((version * 4 + numAlign * 2 + 1) / (numAlign * 2 - 2)) * 2);
    std::vector<int> result(static_cast<std::size_t>(numAlign), 6);
    for (int i = numAlign - 1, pos = size - 7; i >= 1; --i, pos -= step) {
        result[static_cast<std::size_t>(i)] = pos;
    }
    return result;
}

class MatrixBuilder {
public:
    explicit MatrixBuilder(int version)
        : version_(version),
          size_(version * 4 + 17),
          modules_(static_cast<std::size_t>(size_ * size_), 0),
          isFunc_(static_cast<std::size_t>(size_ * size_), 0) {
        drawFunctionPatterns();
    }

    void drawCodewordsAndSelectMask(std::span<const std::uint8_t> codewords) {
        drawCodewords(codewords);

        int bestMask = 0;
        long bestPenalty = std::numeric_limits<long>::max();
        for (int mask = 0; mask < 8; ++mask) {
            applyMask(mask);
            drawFormatBits(mask);
            const long penalty = computePenalty();
            if (penalty < bestPenalty) {
                bestPenalty = penalty;
                bestMask = mask;
            }
            applyMask(mask);
        }

        applyMask(bestMask);
        drawFormatBits(bestMask);
    }

    std::vector<std::uint8_t> takeModules() { return std::move(modules_); }

private:
    void setFunc(int x, int y, bool dark) {
        if (x < 0 || x >= size_ || y < 0 || y >= size_) {
            return;
        }
        const std::size_t idx = static_cast<std::size_t>(y * size_ + x);
        modules_[idx] = dark ? 1U : 0U;
        isFunc_[idx] = 1U;
    }

    bool get(int x, int y) const noexcept {
        return modules_[static_cast<std::size_t>(y * size_ + x)] != 0;
    }

    void drawFinderPattern(int cx, int cy) {
        for (int dy = -4; dy <= 4; ++dy) {
            for (int dx = -4; dx <= 4; ++dx) {
                const int x = cx + dx;
                const int y = cy + dy;
                if (x < 0 || x >= size_ || y < 0 || y >= size_) {
                    continue;
                }
                const int dist = std::max(std::abs(dx), std::abs(dy));
                setFunc(x, y, dist != 2 && dist != 4);
            }
        }
    }

    void drawAlignmentPattern(int cx, int cy) {
        for (int dy = -2; dy <= 2; ++dy) {
            for (int dx = -2; dx <= 2; ++dx) {
                const int dist = std::max(std::abs(dx), std::abs(dy));
                setFunc(cx + dx, cy + dy, dist != 1);
            }
        }
    }

    void drawFormatBits(int mask) {
        const std::uint32_t data = (1U << 3) | static_cast<std::uint32_t>(mask);  // ECC L = 01
        std::uint32_t rem = data;
        for (int i = 0; i < 10; ++i) {
            rem = (rem << 1) ^ (((rem >> 9) & 1U) * 0x537U);
        }
        const std::uint32_t bits = ((data << 10) | rem) ^ 0x5412U;

        for (int i = 0; i <= 5; ++i) {
            setFunc(8, i, ((bits >> i) & 1U) != 0);
        }
        setFunc(8, 7, ((bits >> 6) & 1U) != 0);
        setFunc(8, 8, ((bits >> 7) & 1U) != 0);
        setFunc(7, 8, ((bits >> 8) & 1U) != 0);
        for (int i = 9; i < 15; ++i) {
            setFunc(14 - i, 8, ((bits >> i) & 1U) != 0);
        }

        for (int i = 0; i < 8; ++i) {
            setFunc(size_ - 1 - i, 8, ((bits >> i) & 1U) != 0);
        }
        for (int i = 8; i < 15; ++i) {
            setFunc(8, size_ - 15 + i, ((bits >> i) & 1U) != 0);
        }
        setFunc(8, size_ - 8, true);
    }

    void drawVersionBits() {
        if (version_ < 7) {
            return;
        }
        std::uint32_t rem = static_cast<std::uint32_t>(version_);
        for (int i = 0; i < 12; ++i) {
            rem = (rem << 1) ^ (((rem >> 11) & 1U) * 0x1F25U);
        }
        const std::uint32_t bits = (static_cast<std::uint32_t>(version_) << 12) | rem;
        for (int i = 0; i < 18; ++i) {
            const bool dark = ((bits >> i) & 1U) != 0;
            const int a = size_ - 11 + (i % 3);
            const int b = i / 3;
            setFunc(a, b, dark);
            setFunc(b, a, dark);
        }
    }

    void drawFunctionPatterns() {
        for (int i = 0; i < size_; ++i) {
            setFunc(6, i, (i % 2) == 0);
            setFunc(i, 6, (i % 2) == 0);
        }

        drawFinderPattern(3, 3);
        drawFinderPattern(size_ - 4, 3);
        drawFinderPattern(3, size_ - 4);

        const auto centers = alignmentCenters(version_);
        const int count = static_cast<int>(centers.size());
        for (int i = 0; i < count; ++i) {
            for (int j = 0; j < count; ++j) {
                const bool corner = (i == 0 && j == 0) ||
                                    (i == 0 && j == count - 1) ||
                                    (i == count - 1 && j == 0);
                if (!corner) {
                    drawAlignmentPattern(centers[static_cast<std::size_t>(i)],
                                         centers[static_cast<std::size_t>(j)]);
                }
            }
        }

        drawFormatBits(0);
        drawVersionBits();
    }

    void drawCodewords(std::span<const std::uint8_t> codewords) {
        std::size_t bitIndex = 0;
        const std::size_t totalBits = codewords.size() * 8;
        for (int right = size_ - 1; right >= 1; right -= 2) {
            if (right == 6) {
                --right;
            }
            for (int vert = 0; vert < size_; ++vert) {
                for (int j = 0; j < 2; ++j) {
                    const int x = right - j;
                    const bool upward = (((right + 1) & 2) == 0);
                    const int y = upward ? (size_ - 1 - vert) : vert;
                    const std::size_t idx = static_cast<std::size_t>(y * size_ + x);
                    if (isFunc_[idx] != 0) {
                        continue;
                    }
                    bool bit = false;
                    if (bitIndex < totalBits) {
                        bit = ((codewords[bitIndex >> 3] >> (7 - (bitIndex & 7U))) & 1U) != 0;
                        ++bitIndex;
                    }
                    modules_[idx] = bit ? 1U : 0U;
                }
            }
        }
    }

    void applyMask(int mask) {
        for (int y = 0; y < size_; ++y) {
            for (int x = 0; x < size_; ++x) {
                const std::size_t idx = static_cast<std::size_t>(y * size_ + x);
                if (isFunc_[idx] != 0) {
                    continue;
                }
                bool invert = false;
                switch (mask) {
                    case 0: invert = ((x + y) % 2) == 0; break;
                    case 1: invert = (y % 2) == 0; break;
                    case 2: invert = (x % 3) == 0; break;
                    case 3: invert = ((x + y) % 3) == 0; break;
                    case 4: invert = ((x / 3 + y / 2) % 2) == 0; break;
                    case 5: invert = ((x * y) % 2 + (x * y) % 3) == 0; break;
                    case 6: invert = (((x * y) % 2 + (x * y) % 3) % 2) == 0; break;
                    case 7: invert = (((x + y) % 2 + (x * y) % 3) % 2) == 0; break;
                    default: break;
                }
                if (invert) {
                    modules_[idx] ^= 1U;
                }
            }
        }
    }

    static int finderPenaltyTerminateAndCount(
        bool currentRunColor,
        int currentRunLength,
        std::array<int, 7>& hist,
        int gridSize) noexcept {
        auto push = [&](int v) {
            for (int k = 6; k >= 1; --k) {
                hist[static_cast<std::size_t>(k)] = hist[static_cast<std::size_t>(k - 1)];
            }
            hist[0] = v;
        };
        auto score = [&]() noexcept -> int {
            const int n = hist[1];
            const bool match = n > 0 && hist[2] == n && hist[3] == n * 3 &&
                               hist[4] == n && hist[5] == n;
            if (!match) {
                return 0;
            }
            int pts = 0;
            if (hist[0] >= n * 4) pts += 40;
            if (hist[6] >= n * 4) pts += 40;
            return pts;
        };

        if (currentRunColor) {
            push(currentRunLength);
            currentRunLength = 0;
        }
        currentRunLength += gridSize;
        push(currentRunLength);
        return score();
    }

    long computePenalty() const {
        long penalty = 0;

        // Rule N1 & N3: runs of >= 5 modules and finder-like 1:1:3:1:1 patterns
        for (int axis = 0; axis < 2; ++axis) {
            for (int y = 0; y < size_; ++y) {
                bool runColor = false;
                int runLen = 0;
                std::array<int, 7> hist{};
                auto pushHist = [&](int val) {
                    for (int k = 6; k >= 1; --k) {
                        hist[static_cast<std::size_t>(k)] = hist[static_cast<std::size_t>(k - 1)];
                    }
                    hist[0] = val;
                };
                for (int x = 0; x < size_; ++x) {
                    const bool color = (axis == 0) ? get(x, y) : get(y, x);
                    if (color == runColor) {
                        ++runLen;
                        if (runLen == 5) {
                            penalty += 3;
                        } else if (runLen > 5) {
                            ++penalty;
                        }
                    } else {
                        if (!runColor && hist[0] == 0 && hist[1] == 0) {
                            // First transition into dark: prepend virtual light quiet zone for N3.
                            runLen += size_;
                        }
                        pushHist(runLen);
                        if (color) {
                            // Light run finished; check pattern centered on hist[1..5]
                            const int n = hist[1];
                            if (n > 0 && hist[2] == n && hist[3] == n * 3 &&
                                hist[4] == n && hist[5] == n) {
                                if (hist[0] >= n * 4 || hist[6] >= n * 4) {
                                    penalty += 40;
                                }
                            }
                        }
                        runColor = color;
                        runLen = 1;
                    }
                }
                penalty += finderPenaltyTerminateAndCount(runColor, runLen, hist, size_);
            }
        }

        // Rule N2: 2x2 blocks of identical modules
        for (int y = 0; y < size_ - 1; ++y) {
            for (int x = 0; x < size_ - 1; ++x) {
                const bool c = get(x, y);
                if (c == get(x + 1, y) && c == get(x, y + 1) && c == get(x + 1, y + 1)) {
                    penalty += 3;
                }
            }
        }

        // Rule N4: balance of dark vs light modules
        long darkCount = 0;
        for (const std::uint8_t m : modules_) {
            if (m != 0) {
                ++darkCount;
            }
        }
        const long total = static_cast<long>(size_) * static_cast<long>(size_);
        const long diffPct = std::abs(darkCount * 20 - total * 10);
        const long steps = (diffPct + total - 1) / total;
        penalty += (steps > 0 ? steps - 1 : 0) * 10;
        return penalty;
    }

    int version_;
    int size_;
    std::vector<std::uint8_t> modules_;
    std::vector<std::uint8_t> isFunc_;
};

void writeBe32(std::vector<std::uint8_t>& out, std::uint32_t v) {
    out.push_back(static_cast<std::uint8_t>((v >> 24) & 0xFFU));
    out.push_back(static_cast<std::uint8_t>((v >> 16) & 0xFFU));
    out.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFFU));
    out.push_back(static_cast<std::uint8_t>(v & 0xFFU));
}

void writePngChunk(
    std::vector<std::uint8_t>& out,
    const char (&type)[5],
    std::span<const std::uint8_t> data) {
    writeBe32(out, static_cast<std::uint32_t>(data.size()));
    const std::size_t typeOffset = out.size();
    out.insert(out.end(), type, type + 4);
    out.insert(out.end(), data.begin(), data.end());
    const uLong crc = crc32(
        0L,
        reinterpret_cast<const Bytef*>(out.data() + typeOffset),
        static_cast<uInt>(4 + data.size()));
    writeBe32(out, static_cast<std::uint32_t>(crc));
}

}  // namespace

std::expected<QrCode, std::string> QrCode::encodeText(std::string_view text) {
    if (text.empty()) {
        return std::unexpected("qr: input text must not be empty");
    }

    const VersionSpec* chosen = nullptr;
    for (const auto& spec : kVersionSpecsL) {
        const int ccBits = spec.version <= 9 ? 8 : 16;
        const int headerBits = 4 + ccBits;
        const std::size_t capBytes = static_cast<std::size_t>(spec.dataCodewords);
        const std::size_t neededBits = static_cast<std::size_t>(headerBits) + text.size() * 8;
        if (neededBits <= capBytes * 8) {
            chosen = &spec;
            break;
        }
    }
    if (!chosen) {
        return std::unexpected("qr: input exceeds version 15 capacity");
    }

    std::vector<std::uint8_t> dataBuf;
    dataBuf.reserve(static_cast<std::size_t>(chosen->dataCodewords));
    int bitLen = 0;

    appendBits(dataBuf, bitLen, 0x04U, 4);  // Byte mode
    appendBits(dataBuf, bitLen, static_cast<std::uint32_t>(text.size()),
               chosen->version <= 9 ? 8 : 16);
    for (const unsigned char ch : text) {
        appendBits(dataBuf, bitLen, ch, 8);
    }

    const int capacityBits = chosen->dataCodewords * 8;
    const int terminatorBits = std::min(4, capacityBits - bitLen);
    if (terminatorBits > 0) {
        appendBits(dataBuf, bitLen, 0, terminatorBits);
    }
    const int remBits = (8 - (bitLen % 8)) % 8;
    if (remBits > 0) {
        appendBits(dataBuf, bitLen, 0, remBits);
    }

    for (std::uint8_t pad = 0xECU; static_cast<int>(dataBuf.size()) < chosen->dataCodewords;
         pad = (pad == 0xECU ? 0x11U : 0xECU)) {
        dataBuf.push_back(pad);
    }

    const int numBlocks = chosen->numBlocks;
    const int ecLen = chosen->ecPerBlock;
    const int shortLen = chosen->dataCodewords / numBlocks;
    const int numShortBlocks = numBlocks - (chosen->dataCodewords % numBlocks);
    const auto divisor = computeRsDivisor(ecLen);

    std::vector<std::vector<std::uint8_t>> dataBlocks(static_cast<std::size_t>(numBlocks));
    std::vector<std::vector<std::uint8_t>> ecBlocks(static_cast<std::size_t>(numBlocks));
    std::size_t offset = 0;
    for (int i = 0; i < numBlocks; ++i) {
        const int blockLen = shortLen + (i < numShortBlocks ? 0 : 1);
        dataBlocks[static_cast<std::size_t>(i)].assign(
            dataBuf.begin() + static_cast<std::ptrdiff_t>(offset),
            dataBuf.begin() + static_cast<std::ptrdiff_t>(offset + blockLen));
        ecBlocks[static_cast<std::size_t>(i)] =
            computeRsRemainder(dataBlocks[static_cast<std::size_t>(i)], divisor);
        offset += static_cast<std::size_t>(blockLen);
    }

    std::vector<std::uint8_t> finalCodewords;
    finalCodewords.reserve(static_cast<std::size_t>(chosen->dataCodewords + numBlocks * ecLen));
    const int maxBlockDataLen = shortLen + (numShortBlocks == numBlocks ? 0 : 1);
    for (int col = 0; col < maxBlockDataLen; ++col) {
        for (int b = 0; b < numBlocks; ++b) {
            const auto& blk = dataBlocks[static_cast<std::size_t>(b)];
            if (static_cast<std::size_t>(col) < blk.size()) {
                finalCodewords.push_back(blk[static_cast<std::size_t>(col)]);
            }
        }
    }
    for (int col = 0; col < ecLen; ++col) {
        for (int b = 0; b < numBlocks; ++b) {
            finalCodewords.push_back(ecBlocks[static_cast<std::size_t>(b)][static_cast<std::size_t>(col)]);
        }
    }

    MatrixBuilder matrix(chosen->version);
    matrix.drawCodewordsAndSelectMask(finalCodewords);

    QrCode qr;
    qr.version_ = chosen->version;
    qr.size_ = chosen->version * 4 + 17;
    qr.modules_ = matrix.takeModules();
    return qr;
}

bool QrCode::module(int x, int y) const noexcept {
    if (x < 0 || x >= size_ || y < 0 || y >= size_) {
        return false;
    }
    return modules_[static_cast<std::size_t>(y * size_ + x)] != 0;
}

std::string QrCode::renderTerminal(TerminalQrStyle style, int quietZone) const {
    const int qz = std::clamp(quietZone, 0, 8);
    const int total = size_ + qz * 2;
    auto isDark = [this, qz](int x, int y) noexcept -> bool {
        return module(x - qz, y - qz);
    };

    std::string out;
    out.reserve(static_cast<std::size_t>(total * (total + 16)));
    for (int y = 0; y < total; y += 2) {
        for (int x = 0; x < total; ++x) {
            const bool top = isDark(x, y);
            const bool bottom = (y + 1 < total) ? isDark(x, y + 1) : false;

            if (style == TerminalQrStyle::AsciiCompat) {
                if (top && bottom) out.push_back('#');
                else if (top) out.push_back('^');
                else if (bottom) out.push_back('.');
                else out.push_back(' ');
            } else if (style == TerminalQrStyle::PlainHalfBlock) {
                if (top && bottom) out.append("\xE2\x96\x88");       // █
                else if (top) out.append("\xE2\x96\x80");            // ▀
                else if (bottom) out.append("\xE2\x96\x84");         // ▄
                else out.push_back(' ');
            } else {
                // High-contrast ANSI black (bg 40 / fg 30) and bright white (bg 107).
                // Emit U+2588 with fg=30 so stripped/copied output still renders dark blocks cleanly.
                if (top && bottom) out.append("\x1b[40m\x1b[30m\xE2\x96\x88");
                else if (!top && !bottom) out.append("\x1b[107m ");
                else if (top && !bottom) out.append("\x1b[30;107m\xE2\x96\x80");
                else out.append("\x1b[30;107m\xE2\x96\x84");
            }
        }
        if (style == TerminalQrStyle::ColorHalfBlock) {
            out.append("\x1b[0m");
        }
        out.push_back('\n');
    }
    return out;
}

std::expected<std::vector<std::uint8_t>, std::string> QrCode::encodePng(
    int scale,
    int quietZone) const {
    if (size_ <= 0 || scale <= 0 || quietZone < 0) {
        return std::unexpected("qr: invalid PNG parameters");
    }
    const int dim = (size_ + quietZone * 2) * scale;
    if (dim > 4096) {
        return std::unexpected("qr: PNG dimensions too large");
    }

    // 8-bit grayscale scanlines: filter byte (0) + dim grayscale pixels per row.
    const std::size_t rowStride = 1 + static_cast<std::size_t>(dim);
    std::vector<std::uint8_t> raw(rowStride * static_cast<std::size_t>(dim), 0xFFU);
    for (int py = 0; py < dim; ++py) {
        const std::size_t rowOff = static_cast<std::size_t>(py) * rowStride;
        raw[rowOff] = 0;
        const int my = py / scale - quietZone;
        for (int px = 0; px < dim; ++px) {
            const int mx = px / scale - quietZone;
            if (module(mx, my)) {
                raw[rowOff + 1 + static_cast<std::size_t>(px)] = 0x00U;
            }
        }
    }

    uLongf compBound = compressBound(static_cast<uLong>(raw.size()));
    std::vector<std::uint8_t> compressed(static_cast<std::size_t>(compBound));
    const int zrc = compress2(
        compressed.data(),
        &compBound,
        raw.data(),
        static_cast<uLong>(raw.size()),
        Z_BEST_SPEED);
    if (zrc != Z_OK) {
        return std::unexpected("qr: zlib PNG compression failed");
    }
    compressed.resize(static_cast<std::size_t>(compBound));

    std::vector<std::uint8_t> png;
    static constexpr std::array<std::uint8_t, 8> kPngSig{
        0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A};
    png.insert(png.end(), kPngSig.begin(), kPngSig.end());

    std::vector<std::uint8_t> ihdr;
    writeBe32(ihdr, static_cast<std::uint32_t>(dim));
    writeBe32(ihdr, static_cast<std::uint32_t>(dim));
    ihdr.push_back(8);  // bit depth 8
    ihdr.push_back(0);  // color type 0 (grayscale)
    ihdr.push_back(0);  // compression
    ihdr.push_back(0);  // filter
    ihdr.push_back(0);  // interlace
    writePngChunk(png, "IHDR", ihdr);
    writePngChunk(png, "IDAT", compressed);
    writePngChunk(png, "IEND", {});
    return png;
}

}  // namespace deepsuki::qqnt::util
