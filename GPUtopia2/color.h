#pragma once
#include <algorithm>
#include <cstring>
#include <vector>
#include <iostream>
#include <cmath>
#include <cstdint>
#include <CL/opencl.h>

#include "json.hpp"
using json = nlohmann::ordered_json;

float clamp(const float x);

float sRGBtoLinear(const float x);
float linearToSRGB(const float x);

constexpr float inv255 = 1.f / 255.f;

struct color
{
    float r;
    float g;
    float b;
    float a = 1.f;
    color() : r(0.f), g(0.f), b(0.f), a(1.f) {}
    // color(const float x) : r(x), g(x), b(x), a(1.f) {}
    color(const float c, const float a_) : r(c), g(c), b(c), a(a_) {}
    color(const float r_, const float g_, const float b_)
    {
        r = r_, g = g_, b = b_, a = 1.f;
    }
    color(const float r_, const float g_, const float b_, const float a_)
    {
        r = r_; g = g_; b = b_; a = a_;
    }
    // using Ultra Fractal type integer
    color(const uint32_t UFint) {
        const int ib = UFint / 65536;
        const int ig = (UFint - ib * 65536) / 256;
        const int ir = UFint - ib * 65536 - ig * 256;
        r = (float)ir * inv255;
        g = (float)ig * inv255;
        b = (float)ib * inv255;
    }
    color operator+ (const color& c) {
        return color(r + c.r, g + c.g, b + c.b, a + c.a); }
    color operator* (const float& x) { 
        return color(r * x, g * x, b * x, a * x); }
    color operator/ (const float& x) { 
        const float inv_x = 1.f / x;
        return color(r * inv_x, g * inv_x, b * inv_x, a * inv_x); }
    color& operator= (const color& c)
    {
        if (this != &c) {
            r = c.r; g = c.g; b = c.b; a = c.a;
        }
        return *this;
    }
    cl_float4 to_cl_float4() const { return cl_float4({ r, g, b, a }); }
    uint32_t toUFint() const {
        return 65536 * (int)(b * 255) + 256 * (int)(g * 255) + (int)(r * 255);
    }
    NLOHMANN_DEFINE_TYPE_INTRUSIVE(color, r, g, b, a);
};

inline const bool operator==(const color& lhs, const color& rhs)
{
    return(lhs.r == rhs.r && lhs.g == rhs.g && lhs.b == rhs.b && lhs.a == rhs.a);
}

std::ostream& operator<<(std::ostream& os, const color& c);

color clamp(const color& c);
color sRGBtoLinear(const color& c);
color linearToSRGB(const color& c);

// Table-based sRGB transfer for whole images, where the pow()-based functions
// above are too slow: a 4K image is 25 million channel conversions. 8192 steps
// keep the worst-case error, in the toe where the curve is steepest, below
// half of an 8-bit code value. Alpha is coverage and is passed through.
constexpr int transferLUTSize = 8192;

struct TransferLUT
{
    float toSRGB[transferLUTSize];
    uint8_t toSRGB8[transferLUTSize]; // toSRGB as an 8-bit code value
    float toLinear[transferLUTSize];
    TransferLUT();
};
extern const TransferLUT transferLUT;

inline int transferLUTIndex(const float x)
{
    // Written so that NaN lands on 0: (int)NaN is undefined, in practice
    // INT_MIN, which would read far outside the table.
    if (!(x > 0.f)) return 0;
    if (x >= 1.f) return transferLUTSize - 1;
    return (int)(x * (float)(transferLUTSize - 1) + 0.5f);
}

inline color fastSRGBtoLinear(const color& c)
{
    return color(transferLUT.toLinear[transferLUTIndex(c.r)],
        transferLUT.toLinear[transferLUTIndex(c.g)],
        transferLUT.toLinear[transferLUTIndex(c.b)], c.a);
}

inline color fastLinearToSRGB(const color& c)
{
    return color(transferLUT.toSRGB[transferLUTIndex(c.r)],
        transferLUT.toSRGB[transferLUTIndex(c.g)],
        transferLUT.toSRGB[transferLUTIndex(c.b)], c.a);
}

// Trivially-copyable IEEE 754 binary16 RGBA pixel (8 bytes/pixel) used for
// fast GPU->CPU->GPU transfers (RGBA16F) without CPU default-init overhead.
struct HalfColor
{
    uint16_t r;
    uint16_t g;
    uint16_t b;
    uint16_t a;
};
static_assert(sizeof(HalfColor) == 8, "HalfColor must be tightly packed 8 bytes");

inline float halfToFloat(const uint16_t h)
{
    const uint32_t sign = static_cast<uint32_t>(h & 0x8000u) << 16;
    uint32_t exp = (h >> 10) & 0x1Fu;
    uint32_t mant = h & 0x03FFu;
    uint32_t bits = 0;
    if (exp == 0)
    {
        if (mant == 0)
            bits = sign;
        else
        {
            // Subnormal half -> normal float
            exp = 1;
            while ((mant & 0x0400u) == 0) { mant <<= 1; exp--; }
            mant &= 0x03FFu;
            bits = sign | ((exp + 112u) << 23) | (mant << 13);
        }
    }
    else if (exp == 31)
    {
        bits = sign | 0x7F800000u | (mant << 13);
    }
    else
    {
        bits = sign | ((exp + 112u) << 23) | (mant << 13);
    }
    float out;
    std::memcpy(&out, &bits, sizeof(out));
    return out;
}

inline color halfToColor(const HalfColor& c)
{
    return color(halfToFloat(c.r), halfToFloat(c.g), halfToFloat(c.b), halfToFloat(c.a));
}

