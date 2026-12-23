// Portable bounded AC entropy decode, derived from the original 0x659608.
// The measured equivalence corpus covers twelve calls; malformed encodings
// outside this domain are rejected without publishing partial coefficients.

#include "dk2_texture/TqiaAcCoefficients.h"

#include <cstdint>
#include <limits>

namespace dk2 {
namespace native_texture {
namespace detail {

// Exact 224 file-backed algorithm words from logical VA 0x7AF0E0..0x7AF460.
// Lookup bases may precede or cross the named table regions.
static constexpr std::uint32_t kFacts[224] = {
    /* +0   */ 0U,        63U,       55U,       62U,       61U,       54U,       47U,       39U,
    /* +8   */ 46U,       53U,       60U,       59U,       52U,       45U,       38U,       31U,
    /* +16  */ 23U,       30U,       37U,       44U,       51U,       58U,       57U,       50U,
    /* +24  */ 43U,       36U,       29U,       22U,       15U,       7U,        14U,       21U,
    /* +32  */ 28U,       35U,       42U,       49U,       56U,       48U,       41U,       34U,
    /* +40  */ 27U,       20U,       13U,       6U,        5U,        12U,       19U,       26U,
    /* +48  */ 33U,       40U,       32U,       25U,       18U,       11U,       4U,        3U,
    /* +56  */ 10U,       17U,       24U,       16U,       9U,        2U,        1U,        8U,
    /* +64  */ 262402U,   262913U,   197121U,   197121U,   147712U,   147712U,   147712U,   147712U,
    /* +72  */ 131329U,   131329U,   131329U,   131329U,   410112U,   410112U,   410112U,   410112U,
    /* +80  */ 459522U,   459522U,   461313U,   461313U,   459012U,   459012U,   461057U,   461057U,
    /* +88  */ 395265U,   395265U,   395265U,   395265U,   395009U,   395009U,   395009U,   395009U,
    /* +96  */ 393730U,   393730U,   393730U,   393730U,   394753U,   394753U,   394753U,   394753U,
    /* +104 */ 527873U,   524550U,   527617U,   527361U,   525314U,   524803U,   524549U,   527105U,
    /* +112 */ 327939U,   327939U,   327939U,   327939U,   327939U,   327939U,   327939U,   327939U,
    /* +120 */ 328961U,   328961U,   328961U,   328961U,   328961U,   328961U,   328961U,   328961U,
    /* +128 */ 328705U,   328705U,   328705U,   328705U,   328705U,   328705U,   328705U,   328705U,
    /* +136 */ 659713U,   656898U,   655623U,   656131U,   655876U,   659457U,   659201U,   656642U,
    /* +144 */ 786699U,   788738U,   787715U,   786698U,   787204U,   788482U,   792065U,   791809U,
    /* +152 */ 786697U,   791553U,   791297U,   786949U,   787459U,   786696U,   788226U,   791041U,
    /* +160 */ 854786U,   854530U,   853507U,   852996U,   852741U,   852487U,   852486U,   852239U,
    /* +168 */ 852238U,   852237U,   852236U,   858881U,   858625U,   858369U,   858113U,   857857U,
    /* +176 */ 917791U,   917790U,   917789U,   917788U,   917787U,   917786U,   917785U,   917784U,
    /* +184 */ 917783U,   917782U,   917781U,   917780U,   917779U,   917778U,   917777U,   917776U,
    /* +192 */ 983336U,   983335U,   983334U,   983333U,   983332U,   983331U,   983330U,   983329U,
    /* +200 */ 983328U,   983566U,   983565U,   983564U,   983563U,   983562U,   983561U,   983560U,
    /* +208 */ 1049106U,  1049105U,  1049104U,  1049103U,  1050371U,  1052930U,  1052674U,  1052418U,
    /* +216 */ 1052162U,  1051906U,  1051650U,  1056769U,  1056513U,  1056257U,  1056001U,  1055745U,
};

namespace {

constexpr std::uint32_t kScanBase = 0;    // scan target table base
constexpr std::uint32_t kTopBase = (0x7AF1D0U - 0x7AF0E0U) / 4U;    // 0x7AF1D0
constexpr std::uint32_t kLiveWords = 224; // documented facts span in words

// SHLD pair window at a dword-aligned offset: first word shifted in from the
// second; count 0 leaves the first word alone (x86 SHLD semantics).
inline std::uint32_t shldPair(std::uint32_t lo, std::uint32_t hi, std::uint32_t count) noexcept {
    if (count == 0U) {
        return lo;
    }
    return (lo << count) | (hi >> (32U - count));
}

inline std::uint32_t leWord(const std::uint8_t* p) noexcept {
    return std::uint32_t(p[0]) | (std::uint32_t(p[1]) << 8U) |
           (std::uint32_t(p[2]) << 16U) | (std::uint32_t(p[3]) << 24U);
}

// Zero-extend speculative peeks; actual bit consumption is checked separately.
// The original oracle allocated its lookahead explicitly; native code needs none.
inline std::uint32_t gatherWord(const std::uint8_t* p, std::size_t streamBytes, std::size_t off) noexcept {
    std::uint32_t v = 0U;
    for (std::size_t i = 0U; i < 4U && off + i < streamBytes; ++i) {
        v |= static_cast<std::uint32_t>(p[off + i]) << (i * 8U);
    }
    return v;
}

}  // namespace

AcDecodeResult decodeAcCoefficients(const std::uint8_t* stream, std::size_t streamBytes,
                                    std::uint32_t inputBit, std::uint32_t dcWord,
                                    const std::array<std::uint32_t, 64>& quant,
                                    std::array<std::uint32_t, 64>& coefficients) noexcept {
    using St = AcDecodeStatus;

    // ---- environment guards: run BEFORE any read or write; every failure
    // leaves quant, stream and the ENTIRE coefficient array untouched. ----
    if (stream == nullptr || streamBytes == 0U || streamBytes > std::numeric_limits<std::uint32_t>::max() / 8U) {
        return {St::InvalidInput, inputBit};
    }
    const std::uint64_t bitsLimit64 = static_cast<std::uint64_t>(streamBytes) * 8ULL;

    const std::uint32_t bitsLimit = static_cast<std::uint32_t>(bitsLimit64);
    if (inputBit > bitsLimit) {
        return {St::InvalidInput, inputBit};
    }
    // Physical-layout guard for ACTUAL consumption only; speculative peeks may
    // still zero-extend. Bits inside a little-endian DWORD are consumed MSB-
    // first: logical bit b lives in physical byte (b / 32) * 4 + 3 -
    // ((b % 32) / 8). A consumed bit whose physical byte is unbacked is
    // rejected -- zero-extend padding is never manufactured as real input.
    auto canConsume = [&](std::uint32_t start, std::uint32_t count) noexcept -> bool {
        if (start > bitsLimit || count > bitsLimit - start) {
            return false;  // checked addition
        }
        for (std::uint32_t b = start; b < start + count; ++b) {
            const std::size_t phys = (static_cast<std::size_t>(b) / 32U) * 4U + 3U - ((b % 32U) / 8U);
            if (phys >= streamBytes) {
                return false;
            }
        }
        return true;
    };
    // Address-span overlap checks on uintptr_t views before touching anything.
    const std::uintptr_t streamAddr = reinterpret_cast<std::uintptr_t>(stream);
    const std::uintptr_t quantAddr = reinterpret_cast<std::uintptr_t>(&quant[0]);
    const std::uintptr_t outAddr = reinterpret_cast<std::uintptr_t>(&coefficients[0]);
    const std::size_t typedBytes = 64U * sizeof(std::uint32_t);
    constexpr auto addressMax = std::numeric_limits<std::uintptr_t>::max();
    if (streamBytes > addressMax - streamAddr || typedBytes > addressMax - quantAddr || typedBytes > addressMax - outAddr) {
        return {St::InvalidInput, inputBit};
    }
    const bool streamTouchOut = (streamAddr < outAddr + typedBytes) && (outAddr < streamAddr + streamBytes);
    const bool quantTouchOut = (quantAddr < outAddr + typedBytes) && (outAddr < quantAddr + typedBytes);
    if (streamTouchOut || quantTouchOut) {
        return {St::InvalidInput, inputBit};
    }

    // ---- original entry: coeff0 = dc * scan word (low32), other 63 zeroed. ----
    std::uint32_t temp[64];
    for (unsigned i = 0; i < 64U; ++i) {
        temp[i] = 0U;
    }
    temp[kScanBase] = dcWord * quant[kScanBase];  // facts word 0 == 0, so index 0; modulo 2^32

    std::uint32_t cursor = inputBit;
    std::uint32_t remaining = 63U;  // EBX low byte; bounded explicitly below
    unsigned acWrites = 0U;

    auto prefixAt = [&](std::uint32_t bit) noexcept {
        const std::size_t off0 = static_cast<std::size_t>(bit >> 5) * 4U;
        const std::size_t off1 = off0 + 4U;
        const std::uint32_t lo = (off0 + 4U <= streamBytes) ? leWord(stream + off0)
                                                            : gatherWord(stream, streamBytes, off0);
        const std::uint32_t hi = (off1 + 4U <= streamBytes) ? leWord(stream + off1)
                                                            : gatherWord(stream, streamBytes, off1);
        return shldPair(lo, hi, bit & 31U) >> 15;  // 17-bit prefix, observed SHLD order
    };

    std::uint32_t prefix = prefixAt(cursor);

    for (;;) {
        std::uint32_t idx;  // logical facts index of the looked-up word
        if (prefix >= 0x8000U) {
            idx = kTopBase + (prefix >> 13U);
        } else if (prefix >= 0x800U) {
            idx = ((0x7AF200U - 0x7AF0E0U) / 4U) + (prefix >> 9U);
        } else if (prefix >= 0x400U) {
            idx = ((0x7AF2E0U - 0x7AF0E0U) / 4U) + (prefix >> 7U);
        } else if (prefix >= 0x200U) {
            idx = ((0x7AF2E0U - 0x7AF0E0U) / 4U) + (prefix >> 5U);  // shares the 0x400 tier array
        } else if (prefix >= 0x100U) {
            idx = ((0x7AF320U - 0x7AF0E0U) / 4U) + (prefix >> 4U);
        } else if (prefix >= 0x80U) {
            idx = ((0x7AF360U - 0x7AF0E0U) / 4U) + (prefix >> 3U);
        } else if (prefix >= 0x40U) {
            idx = ((0x7AF3A0U - 0x7AF0E0U) / 4U) + (prefix >> 2U);
        } else if (prefix >= 0x20U) {
            idx = ((0x7AF3E0U - 0x7AF0E0U) / 4U) + (prefix >> 1U);
        } else {
            // prefix < 0x20: the original jumps to the EOB tail with a STALE
            // EDX, not a constant zero -- there is no lookup entry here, so the
            // malformed all-zero prefix is rejected without any output write.
            return {St::UnsupportedCode, inputBit};
        }
        // The table index is in words, not bytes.
        if (idx >= kLiveWords) {
            return {St::UnsupportedCode, inputBit};
        }
        std::uint32_t entry = kFacts[idx];

        for (;;) {  // unified entry body: high16 = code length, byte1 = kind/run, low8 = magnitude
            const std::uint32_t len = entry >> 16;   // valid code lengths are positive
            const std::uint32_t kind = (entry >> 8) & 0xFFU;
            if (len == 0U || len > 16U || kind == 0U) {
                return {St::UnsupportedCode, inputBit};
            }
            if (kind == 0x41U) {  // EOB: consumes ONLY the code length, publishes the temp
                if (!canConsume(cursor, len)) {
                    return {St::InvalidInput, inputBit};
                }
                for (unsigned i = 0; i < 64U; ++i) {
                    coefficients[i] = temp[i];
                }
                return {St::Decoded, cursor + len};
            }
            std::uint32_t signPos = 16U - len;  // sign bit position within the 17-bit prefix
            std::uint32_t magnitude;
            if (kind < 0x42U) {  // normal code (CMP DH,0x41; JE EOB, JA escape => >=0x42)
                if (kind > 63U || signPos > 16U) {
                    return {St::UnsupportedCode, inputBit};
                }
                const std::uint32_t sign = (prefix >> signPos) & 1U;  // BT EDI, ESI
                magnitude = (entry & 0xFFU);
                magnitude = (magnitude ^ (0U - sign)) + sign;  // XOR -1, then SUB -1
                if (remaining < kind) {
                    return {St::UnsupportedCode, inputBit};  // no 8-bit wrap onto a target
                }
                remaining -= kind;
                if (!canConsume(cursor, len + 1U)) {
                    return {St::InvalidInput, inputBit};
                }
                cursor += len + 1U;  // consume code length including the sign bit
            } else {
                if (len > 16U || !canConsume(cursor, len)) {
                    return {St::InvalidInput, inputBit};
                }
                const std::uint32_t base2 = cursor + len;  // consume the code length first
                const std::size_t off0 = static_cast<std::size_t>(base2 >> 5) * 4U;
                const std::size_t off1 = off0 + 4U;
                const std::uint32_t lo = (off0 + 4U <= streamBytes) ? leWord(stream + off0)
                                                                    : gatherWord(stream, streamBytes, off0);
                const std::uint32_t hi = (off1 + 4U <= streamBytes) ? leWord(stream + off1)
                                                                    : gatherWord(stream, streamBytes, off1);
                const std::uint32_t field = shldPair(lo, hi, base2 & 31U) >> 18U;  // peek 14 bits
                const std::uint32_t run = (field >> 8U) & 0x3FU;  // high 6 bits, AH
                magnitude = field & 0xFFU;                        // low 8 bits
                if (run > 63U) {
                    return {St::UnsupportedCode, inputBit};
                }
                if (!canConsume(base2, 14U)) {
                    return {St::InvalidInput, inputBit};
                }
                std::uint32_t cursor3 = base2 + 14U;
                std::uint32_t extOff = static_cast<std::size_t>(cursor3 >> 5) * 4U;
                if (magnitude == 0U) {  // mag == 0: next 8 bits, unsigned value
                    if (!canConsume(cursor3, 8U)) {
                        return {St::InvalidInput, inputBit};
                    }
                    const std::size_t o2 = extOff + 4U;
                    const std::uint32_t lo2 = (extOff + 4U <= streamBytes) ? leWord(stream + extOff)
                                                                           : gatherWord(stream, streamBytes, extOff);
                    const std::uint32_t hi2 = (o2 + 4U <= streamBytes) ? leWord(stream + o2)
                                                                       : gatherWord(stream, streamBytes, o2);
                    magnitude = shldPair(lo2, hi2, cursor3 & 31U) >> 24U;
                    cursor3 += 8U;  // optional 8-bit consumption only for 0 or 0x80
                } else if (magnitude == 0x80U) {  // next 8 bits minus 256
                    if (!canConsume(cursor3, 8U)) {
                        return {St::InvalidInput, inputBit};
                    }
                    const std::size_t o2 = extOff + 4U;
                    const std::uint32_t lo2 = (extOff + 4U <= streamBytes) ? leWord(stream + extOff)
                                                                           : gatherWord(stream, streamBytes, extOff);
                    const std::uint32_t hi2 = (o2 + 4U <= streamBytes) ? leWord(stream + o2)
                                                                       : gatherWord(stream, streamBytes, o2);
                    magnitude = shldPair(lo2, hi2, cursor3 & 31U) >> 24U;
                    magnitude -= 256U;  // defined unsigned wrap for the sign representation
                    cursor3 += 8U;
                } else if (magnitude > 0x80U) {
                    magnitude -= 256U;  // >0x80 subtracts 256; <0x80 stays positive
                }
                if (remaining <= run) {
                    return {St::UnsupportedCode, inputBit};  // SUB BL,AH then DEC BL must stay valid
                }
                remaining -= run + 1U;
                cursor = cursor3;
            }
            // Original target address is 0x7AF0E4 + remaining*4.
            if (remaining > 62U) {
                return {St::UnsupportedCode, inputBit};
            }
            const std::uint32_t target = kFacts[kScanBase + remaining + 1U];
            if (target > 63U) {
                return {St::UnsupportedCode, inputBit};
            }
            ++acWrites;
            if (acWrites > 63U) {
                return {St::UnsupportedCode, inputBit};  // at most 63 AC coefficients
            }
            temp[target] = magnitude * quant[target];  // modulo 2^32
            prefix = prefixAt(cursor);
            if (prefix < 0x8000U) {
                break;  // re-enter the tier chain with the fresh prefix
            }
            entry = kFacts[kTopBase + (prefix >> 13U)];  // top tier re-entry
            if (prefix >> 13U > 63U) {
                return {St::UnsupportedCode, inputBit};
            }
        }
        if (prefix < 0x8000U) {  // tier chain re-entry after an escape store
            if (prefix >= 0x800U) {
                entry = kFacts[((0x7AF200U - 0x7AF0E0U) / 4U) + (prefix >> 9U)];
            } else if (prefix >= 0x400U) {
                entry = kFacts[((0x7AF2E0U - 0x7AF0E0U) / 4U) + (prefix >> 7U)];
            } else if (prefix >= 0x200U) {
                entry = kFacts[((0x7AF2E0U - 0x7AF0E0U) / 4U) + (prefix >> 5U)];
            } else if (prefix >= 0x100U) {
                entry = kFacts[((0x7AF320U - 0x7AF0E0U) / 4U) + (prefix >> 4U)];
            } else if (prefix >= 0x80U) {
                entry = kFacts[((0x7AF360U - 0x7AF0E0U) / 4U) + (prefix >> 3U)];
            } else if (prefix >= 0x40U) {
                entry = kFacts[((0x7AF3A0U - 0x7AF0E0U) / 4U) + (prefix >> 2U)];
            } else if (prefix >= 0x20U) {
                entry = kFacts[((0x7AF3E0U - 0x7AF0E0U) / 4U) + (prefix >> 1U)];
            } else {
                return {St::UnsupportedCode, inputBit};  // stale-EDX case: no entry, no writes
            }
        }
    }
}

}  // namespace detail
}  // namespace native_texture
}  // namespace dk2
