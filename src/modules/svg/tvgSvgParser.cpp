/*
 * Copyright (c) 2026 ThorVG project. All rights reserved.

 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:

 * The above copyright notice and this permission notice shall be included in all
 * copies or substantial portions of the Software.

 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */

#include "tvgMath.h"
#include "tvgStr.h"
#include "tvgSvgUtil.h"
#include "tvgCompressor.h"
#include "tvgSvgParser.h"

/************************************************************************/
/* Internal Class Implementation                                        */
/************************************************************************/

/*
 * According to: https://www.w3.org/TR/SVG2/coords.html#Units
 * and: https://www.w3.org/TR/css-values-4/#absolute-lengths
 */
#define PX_PER_IN 96         // 1 in = 96 px
#define PX_PER_PC 16         // 1 pc = 1/6 in  -> PX_PER_IN/6
#define PX_PER_PT 1.333333f  // 1 pt = 1/72 in -> PX_PER_IN/72
#define PX_PER_MM 3.779528f  // 1 in = 25.4 mm -> PX_PER_IN/25.4
#define PX_PER_CM 37.79528f  // 1 in = 2.54 cm -> PX_PER_IN/2.54

static uint8_t _hexCharToDec(const char c)
{
    if (c >= 'a') return c - 'a' + 10;
    else if (c >= 'A') return c - 'A' + 10;
    else return c - '0';
}

static void _hslToRgb(float h, float s, float l, uint8_t& r, uint8_t& g, uint8_t& b)
{
    if (tvg::zero(s)) {
        r = g = b = (uint8_t)nearbyint(l * 255.0f);
        return;
    }

    if (tvg::equal(h, 360.0f)) {
        h = 0.0f;
    } else {
        h = fmod(h, 360.0f);
        if (h < 0.0f) h += 360.0f;
        h /= 60.0f;
    }

    auto v = (l <= 0.5f) ? (l * (1.0f + s)) : (l + s - (l * s));
    auto p = l + l - v;
    auto sv = tvg::zero(v) ? 0.0f : (v - p) / v;
    auto i = static_cast<uint8_t>(h);
    auto f = h - i;
    auto vsf = v * sv * f;
    auto t = p + vsf;
    auto q = v - vsf;
    float tr, tg, tb;

    switch (i) {
        case 0: tr = v; tg = t; tb = p; break;
        case 1: tr = q; tg = v; tb = p; break;
        case 2: tr = p; tg = v; tb = t; break;
        case 3: tr = p; tg = q; tb = v; break;
        case 4: tr = t; tg = p; tb = v; break;
        case 5: tr = v; tg = p; tb = q; break;
        default: tr = tg = tb = 0.0f; break;
    }
    r = (uint8_t)nearbyint(tr * 255.0f);
    g = (uint8_t)nearbyint(tg * 255.0f);
    b = (uint8_t)nearbyint(tb * 255.0f);
}

// sorted by name
static constexpr struct
{
    const char* name;
    tvg::RGB value;
} colors[] = {
    {"aliceblue", {0xf0, 0xf8, 0xff}},
    {"antiquewhite", {0xfa, 0xeb, 0xd7}},
    {"aqua", {0x00, 0xff, 0xff}},
    {"aquamarine", {0x7f, 0xff, 0xd4}},
    {"azure", {0xf0, 0xff, 0xff}},
    {"beige", {0xf5, 0xf5, 0xdc}},
    {"bisque", {0xff, 0xe4, 0xc4}},
    {"black", {0x00, 0x00, 0x00}},
    {"blanchedalmond", {0xff, 0xeb, 0xcd}},
    {"blue", {0x00, 0x00, 0xff}},
    {"blueviolet", {0x8a, 0x2b, 0xe2}},
    {"brown", {0xa5, 0x2a, 0x2a}},
    {"burlywood", {0xde, 0xb8, 0x87}},
    {"cadetblue", {0x5f, 0x9e, 0xa0}},
    {"chartreuse", {0x7f, 0xff, 0x00}},
    {"chocolate", {0xd2, 0x69, 0x1e}},
    {"coral", {0xff, 0x7f, 0x50}},
    {"cornflowerblue", {0x64, 0x95, 0xed}},
    {"cornsilk", {0xff, 0xf8, 0xdc}},
    {"crimson", {0xdc, 0x14, 0x3c}},
    {"cyan", {0x00, 0xff, 0xff}},
    {"darkblue", {0x00, 0x00, 0x8b}},
    {"darkcyan", {0x00, 0x8b, 0x8b}},
    {"darkgoldenrod", {0xb8, 0x86, 0x0b}},
    {"darkgray", {0xa9, 0xa9, 0xa9}},
    {"darkgreen", {0x00, 0x64, 0x00}},
    {"darkgrey", {0xa9, 0xa9, 0xa9}},
    {"darkkhaki", {0xbd, 0xb7, 0x6b}},
    {"darkmagenta", {0x8b, 0x00, 0x8b}},
    {"darkolivegreen", {0x55, 0x6b, 0x2f}},
    {"darkorange", {0xff, 0x8c, 0x00}},
    {"darkorchid", {0x99, 0x32, 0xcc}},
    {"darkred", {0x8b, 0x00, 0x00}},
    {"darksalmon", {0xe9, 0x96, 0x7a}},
    {"darkseagreen", {0x8f, 0xbc, 0x8f}},
    {"darkslateblue", {0x48, 0x3d, 0x8b}},
    {"darkslategray", {0x2f, 0x4f, 0x4f}},
    {"darkslategrey", {0x2f, 0x4f, 0x4f}},
    {"darkturquoise", {0x00, 0xce, 0xd1}},
    {"darkviolet", {0x94, 0x00, 0xd3}},
    {"deeppink", {0xff, 0x14, 0x93}},
    {"deepskyblue", {0x00, 0xbf, 0xff}},
    {"dimgray", {0x69, 0x69, 0x69}},
    {"dimgrey", {0x69, 0x69, 0x69}},
    {"dodgerblue", {0x1e, 0x90, 0xff}},
    {"firebrick", {0xb2, 0x22, 0x22}},
    {"floralwhite", {0xff, 0xfa, 0xf0}},
    {"forestgreen", {0x22, 0x8b, 0x22}},
    {"fuchsia", {0xff, 0x00, 0xff}},
    {"gainsboro", {0xdc, 0xdc, 0xdc}},
    {"ghostwhite", {0xf8, 0xf8, 0xff}},
    {"gold", {0xff, 0xd7, 0x00}},
    {"goldenrod", {0xda, 0xa5, 0x20}},
    {"gray", {0x80, 0x80, 0x80}},
    {"green", {0x00, 0x80, 0x00}},
    {"greenyellow", {0xad, 0xff, 0x2f}},
    {"grey", {0x80, 0x80, 0x80}},
    {"honeydew", {0xf0, 0xff, 0xf0}},
    {"hotpink", {0xff, 0x69, 0xb4}},
    {"indianred", {0xcd, 0x5c, 0x5c}},
    {"indigo", {0x4b, 0x00, 0x82}},
    {"ivory", {0xff, 0xff, 0xf0}},
    {"khaki", {0xf0, 0xe6, 0x8c}},
    {"lavender", {0xe6, 0xe6, 0xfa}},
    {"lavenderblush", {0xff, 0xf0, 0xf5}},
    {"lawngreen", {0x7c, 0xfc, 0x00}},
    {"lemonchiffon", {0xff, 0xfa, 0xcd}},
    {"lightblue", {0xad, 0xd8, 0xe6}},
    {"lightcoral", {0xf0, 0x80, 0x80}},
    {"lightcyan", {0xe0, 0xff, 0xff}},
    {"lightgoldenrodyellow", {0xfa, 0xfa, 0xd2}},
    {"lightgray", {0xd3, 0xd3, 0xd3}},
    {"lightgreen", {0x90, 0xee, 0x90}},
    {"lightgrey", {0xd3, 0xd3, 0xd3}},
    {"lightpink", {0xff, 0xb6, 0xc1}},
    {"lightsalmon", {0xff, 0xa0, 0x7a}},
    {"lightseagreen", {0x20, 0xb2, 0xaa}},
    {"lightskyblue", {0x87, 0xce, 0xfa}},
    {"lightslategray", {0x77, 0x88, 0x99}},
    {"lightslategrey", {0x77, 0x88, 0x99}},
    {"lightsteelblue", {0xb0, 0xc4, 0xde}},
    {"lightyellow", {0xff, 0xff, 0xe0}},
    {"lime", {0x00, 0xff, 0x00}},
    {"limegreen", {0x32, 0xcd, 0x32}},
    {"linen", {0xfa, 0xf0, 0xe6}},
    {"magenta", {0xff, 0x00, 0xff}},
    {"maroon", {0x80, 0x00, 0x00}},
    {"mediumaquamarine", {0x66, 0xcd, 0xaa}},
    {"mediumblue", {0x00, 0x00, 0xcd}},
    {"mediumorchid", {0xba, 0x55, 0xd3}},
    {"mediumpurple", {0x93, 0x70, 0xdb}},
    {"mediumseagreen", {0x3c, 0xb3, 0x71}},
    {"mediumslateblue", {0x7b, 0x68, 0xee}},
    {"mediumspringgreen", {0x00, 0xfa, 0x9a}},
    {"mediumturquoise", {0x48, 0xd1, 0xcc}},
    {"mediumvioletred", {0xc7, 0x15, 0x85}},
    {"midnightblue", {0x19, 0x19, 0x70}},
    {"mintcream", {0xf5, 0xff, 0xfa}},
    {"mistyrose", {0xff, 0xe4, 0xe1}},
    {"moccasin", {0xff, 0xe4, 0xb5}},
    {"navajowhite", {0xff, 0xde, 0xad}},
    {"navy", {0x00, 0x00, 0x80}},
    {"oldlace", {0xfd, 0xf5, 0xe6}},
    {"olive", {0x80, 0x80, 0x00}},
    {"olivedrab", {0x6b, 0x8e, 0x23}},
    {"orange", {0xff, 0xa5, 0x00}},
    {"orangered", {0xff, 0x45, 0x00}},
    {"orchid", {0xda, 0x70, 0xd6}},
    {"palegoldenrod", {0xee, 0xe8, 0xaa}},
    {"palegreen", {0x98, 0xfb, 0x98}},
    {"paleturquoise", {0xaf, 0xee, 0xee}},
    {"palevioletred", {0xdb, 0x70, 0x93}},
    {"papayawhip", {0xff, 0xef, 0xd5}},
    {"peachpuff", {0xff, 0xda, 0xb9}},
    {"peru", {0xcd, 0x85, 0x3f}},
    {"pink", {0xff, 0xc0, 0xcb}},
    {"plum", {0xdd, 0xa0, 0xdd}},
    {"powderblue", {0xb0, 0xe0, 0xe6}},
    {"purple", {0x80, 0x00, 0x80}},
    {"rebeccapurple", {0x66, 0x33, 0x99}},
    {"red", {0xff, 0x00, 0x00}},
    {"rosybrown", {0xbc, 0x8f, 0x8f}},
    {"royalblue", {0x41, 0x69, 0xe1}},
    {"saddlebrown", {0x8b, 0x45, 0x13}},
    {"salmon", {0xfa, 0x80, 0x72}},
    {"sandybrown", {0xf4, 0xa4, 0x60}},
    {"seagreen", {0x2e, 0x8b, 0x57}},
    {"seashell", {0xff, 0xf5, 0xee}},
    {"sienna", {0xa0, 0x52, 0x2d}},
    {"silver", {0xc0, 0xc0, 0xc0}},
    {"skyblue", {0x87, 0xce, 0xeb}},
    {"slateblue", {0x6a, 0x5a, 0xcd}},
    {"slategray", {0x70, 0x80, 0x90}},
    {"slategrey", {0x70, 0x80, 0x90}},
    {"snow", {0xff, 0xfa, 0xfa}},
    {"springgreen", {0x00, 0xff, 0x7f}},
    {"steelblue", {0x46, 0x82, 0xb4}},
    {"tan", {0xd2, 0xb4, 0x8c}},
    {"teal", {0x00, 0x80, 0x80}},
    {"thistle", {0xd8, 0xbf, 0xd8}},
    {"tomato", {0xff, 0x63, 0x47}},
    {"turquoise", {0x40, 0xe0, 0xd0}},
    {"violet", {0xee, 0x82, 0xee}},
    {"wheat", {0xf5, 0xde, 0xb3}},
    {"white", {0xff, 0xff, 0xff}},
    {"whitesmoke", {0xf5, 0xf5, 0xf5}},
    {"yellow", {0xff, 0xff, 0x00}},
    {"yellowgreen", {0x9a, 0xcd, 0x32}}};

static bool _parseHexColor(const char* str, size_t len, uint8_t& r, uint8_t& g, uint8_t& b, uint8_t* a)
{
    if (len != 4 && len != 5 && len != 7 && len != 9) return false;

    uint8_t hex[8];
    auto count = len - 1;
    for (size_t i = 0; i < count; ++i) {
        if (!isxdigit((unsigned char)str[i + 1])) return false;
        hex[i] = _hexCharToDec(str[i + 1]);
    }

    if (len <= 5) {
        if (a && len == 5) *a = hex[3] * 17;
        r = hex[0] * 17;
        g = hex[1] * 17;
        b = hex[2] * 17;
    } else {
        if (a && len == 9) *a = (hex[6] << 4) | hex[7];
        r = (hex[0] << 4) | hex[1];
        g = (hex[2] << 4) | hex[3];
        b = (hex[4] << 4) | hex[5];
    }
    return true;
}

static bool _parseColor(const char* str, bool hsl, uint8_t& r, uint8_t& g, uint8_t& b, uint8_t* a)
{
    float channels[4] = {0, 0, 0, 1};
    auto comma = false;
    auto percent = false;
    for (int i = 0; i < 4; ++i) {
        str = svgUtilSkipWhiteSpace(str, nullptr);
        char* end;
        auto value = toFloat(str, &end);
        if (end == str || !std::isfinite(value)) return false;
        if (i == 0 && hsl) {
            if (!strncasecmp(end, "deg", 3)) end += 3;
            else if (!strncasecmp(end, "rad", 3)) {
                value = tvg::rad2deg(value);
                end += 3;
            } else if (!strncasecmp(end, "turn", 4)) {
                value *= 360.0f;
                end += 4;
            } else if (!strncasecmp(end, "grad", 4)) {
                value *= 0.9f;
                end += 4;
            }
            if (!std::isfinite(value)) return false;
            channels[i] = value;
        } else {
            if (i == 0) percent = *end == '%';
            if (comma && i < 3 && (hsl || percent) != (*end == '%')) return false;
            if (*end == '%') {
                value /= 100.0f;
                ++end;
            } else if (i < 3) value /= hsl ? 100.0f : 255.0f;
            channels[i] = tvg::clamp(value, 0.0f, 1.0f);
        }
        str = svgUtilSkipWhiteSpace(end, nullptr);
        if (i >= 2 && *str == ')') break;
        if (i == 3) return false;
        if (i == 0) comma = *str == ',';
        if (comma || i == 2) {
            if (*str++ != (comma ? ',' : '/')) return false;
        } else if (str == end) return false;
    }
    if (str[1]) return false;
    if (hsl) _hslToRgb(channels[0], channels[1], channels[2], r, g, b);
    else {
        r = remap255(channels[0]);
        g = remap255(channels[1]);
        b = remap255(channels[2]);
    }
    if (a) *a = remap255(channels[3]);
    return true;
}

enum class MatrixState
{
    Unknown,
    Matrix,
    Translate,
    Rotate,
    Scale,
    SkewX,
    SkewY,
    TranslateX,  // this and the following functions are allowed in CSS only
    TranslateY,
    ScaleX,
    ScaleY,
    Skew
};

static bool _transformUnit(const char* str, char*& end, MatrixState state, int idx, const Box& view, float emBase, float& value)
{
    auto translate = state == MatrixState::Translate || state == MatrixState::TranslateX || state == MatrixState::TranslateY;
    auto scale = state == MatrixState::Scale || state == MatrixState::ScaleX || state == MatrixState::ScaleY;

    if (*end == '%') {
        if (translate) value *= (idx == 1 || state == MatrixState::TranslateY) ? view.h : view.w;
        else if (!scale) return false;
        value *= 0.01f;
        ++end;
        return true;
    }

    auto unit = end;
    while (isalpha((unsigned char)*end))
        ++end;
    while (unit > str && isalpha((unsigned char)unit[-1]))
        --unit;
    if (unit == end) return true;
    if (scale || state == MatrixState::Matrix) return false;

    auto len = end - unit;
    auto ratio = 0.0f;
    if (translate) ratio = svgUnitScale(unit, emBase, 0.0f, end);
    else if (len == 3 && !strncasecmp(unit, "deg", 3)) ratio = 1.0f;
    else if (len == 3 && !strncasecmp(unit, "rad", 3)) ratio = tvg::rad2deg(1.0f);
    else if (len == 4 && !strncasecmp(unit, "grad", 4)) ratio = 0.9f;
    else if (len == 4 && !strncasecmp(unit, "turn", 4)) ratio = 360.0f;
    value *= ratio;
    return ratio > 0.0f;
}

static char* _parseNumbersArray(char* str, float* points, int* ptCount, int len, MatrixState state, const Box* view, float emBase)
{
    int count = 0;

    str = (char*)svgUtilSkipWhiteSpace(str, nullptr);
    while ((count < len) && (isdigit(*str) || *str == '-' || *str == '+' || *str == '.')) {
        char* end = nullptr;
        points[count] = toFloat(str, &end);
        if (view && !_transformUnit(str, end, state, count, *view, emBase, points[count])) break;
        ++count;
        str = end;
        str = (char*)svgSkipWhiteSpaceAndComma(str);
        // Eat the rest of space
        str = (char*)svgUtilSkipWhiteSpace(str, nullptr);
    }
    *ptCount = count;
    return str;
}

#define MATRIX_DEF(Name, Value) \
    {                           \
        #Name, sizeof(#Name), Value}

static constexpr struct
{
    const char* tag;
    int sz;
    MatrixState state;
} matrixTags[] = {
    // compared by prefix: the longer names must come first
    MATRIX_DEF(matrix, MatrixState::Matrix),
    MATRIX_DEF(translateX, MatrixState::TranslateX),
    MATRIX_DEF(translateY, MatrixState::TranslateY),
    MATRIX_DEF(translate, MatrixState::Translate),
    MATRIX_DEF(rotate, MatrixState::Rotate),
    MATRIX_DEF(scaleX, MatrixState::ScaleX),
    MATRIX_DEF(scaleY, MatrixState::ScaleY),
    MATRIX_DEF(scale, MatrixState::Scale),
    MATRIX_DEF(skewX, MatrixState::SkewX),
    MATRIX_DEF(skewY, MatrixState::SkewY),
    MATRIX_DEF(skew, MatrixState::Skew)};

enum class imageMimeTypeEncoding
{
    base64 = 0x1,
    utf8 = 0x2
};

constexpr imageMimeTypeEncoding operator|(imageMimeTypeEncoding a, imageMimeTypeEncoding b)
{
    return static_cast<imageMimeTypeEncoding>(static_cast<int>(a) | static_cast<int>(b));
}

constexpr bool operator&(imageMimeTypeEncoding a, imageMimeTypeEncoding b)
{
    return (static_cast<int>(a) & static_cast<int>(b));
}

static constexpr struct
{
    const char* name;
    int sz;
    imageMimeTypeEncoding encoding;
} imageMimeTypes[] = {
    {"jpeg", sizeof("jpeg"), imageMimeTypeEncoding::base64},
    {"jpg", sizeof("jpg"), imageMimeTypeEncoding::base64},
    {"gif", sizeof("gif"), imageMimeTypeEncoding::base64},
    {"png", sizeof("png"), imageMimeTypeEncoding::base64},
    {"webp", sizeof("webp"), imageMimeTypeEncoding::base64},
    {"svg+xml", sizeof("svg+xml"), imageMimeTypeEncoding::base64 | imageMimeTypeEncoding::utf8},
};

static bool _isValidImageMimeTypeAndEncoding(char** href, const char** mimetype, imageMimeTypeEncoding* encoding)
{
    if (strncasecmp(*href, "image/", sizeof("image/") - 1)) return false;  // not allowed mime type
    *href += sizeof("image/") - 1;

    // RFC2397 data:[<mediatype>][;base64],<data>
    // mediatype  := [ type "/" subtype ] *( ";" parameter )
    // parameter  := attribute "=" value
    for (unsigned int i = 0; i < sizeof(imageMimeTypes) / sizeof(imageMimeTypes[0]); i++) {
        if (strncasecmp(*href, imageMimeTypes[i].name, imageMimeTypes[i].sz - 1)) continue;
        *href += imageMimeTypes[i].sz - 1;
        *mimetype = imageMimeTypes[i].name;

        while (**href && **href != ',') {
            while (**href && **href != ';')
                ++(*href);
            if (!**href) return false;
            ++(*href);

            if (imageMimeTypes[i].encoding & imageMimeTypeEncoding::base64) {
                if (!strncasecmp(*href, "base64,", sizeof("base64,") - 1)) {
                    *href += sizeof("base64,") - 1;
                    *encoding = imageMimeTypeEncoding::base64;
                    return true;  // valid base64
                }
            }
            if (imageMimeTypes[i].encoding & imageMimeTypeEncoding::utf8) {
                if (!strncasecmp(*href, "utf8,", sizeof("utf8,") - 1)) {
                    *href += sizeof("utf8,") - 1;
                    *encoding = imageMimeTypeEncoding::utf8;
                    return true;  // valid utf8
                }
            }
        }
        // no encoding defined
        if (**href == ',' && (imageMimeTypes[i].encoding & imageMimeTypeEncoding::utf8)) {
            ++(*href);
            *encoding = imageMimeTypeEncoding::utf8;
            return true;  // allow no encoding defined if utf8 expected
        }
        return false;
    }
    return false;
}

/************************************************************************/
/* External Class Implementation                                        */
/************************************************************************/

const char* svgSkipWhiteSpaceAndComma(const char* content)
{
    content = svgUtilSkipWhiteSpace(content, nullptr);
    if (*content == ',') return content + 1;
    return content;
}

bool svgParseNumber(const char** content, const char** end, float* number)
{
    auto _end = end ? *end : nullptr;

    *number = toFloat(*content, (char**)&_end);
    // If the start of string is not number
    if ((*content) == _end) {
        if (end) *end = _end;
        return false;
    }
    // Skip comma if any
    *content = svgSkipWhiteSpaceAndComma(_end);
    if (end) *end = _end;

    return true;
}

float svgUnitScale(const char* str, float emBase, float fallback, const char* end)
{
    if (!end) end = svgUtilUnskipWhiteSpace(str + strlen(str), str);
    auto unit = end;
    while (unit > str && isalpha((unsigned char)unit[-1]))
        --unit;
    if (end - unit == 1 && (*unit == 'Q' || *unit == 'q')) return PX_PER_MM / 4;
    if (end - unit != 2) return fallback;
    if (!strncasecmp(unit, "em", 2)) return emBase;
    if (!strncasecmp(unit, "ex", 2)) return emBase * 0.5f;
    if (!strncasecmp(unit, "cm", 2)) return PX_PER_CM;
    if (!strncasecmp(unit, "mm", 2)) return PX_PER_MM;
    if (!strncasecmp(unit, "pt", 2)) return PX_PER_PT;
    if (!strncasecmp(unit, "pc", 2)) return PX_PER_PC;
    if (!strncasecmp(unit, "in", 2)) return PX_PER_IN;
    if (!strncasecmp(unit, "px", 2)) return 1.0f;
    return fallback;
}

/* parse the dash pattern used during stroking a path.
 * Value:   none | <dasharray> | inherit
 * Initial:    none
 * https://www.w3.org/TR/SVG/painting.html
 */
bool svgParseDashArray(SvgParserContext* ctx, const char* str, SvgDash* dash, float emBase)
{
    if (STR_AS(str, "none")) {
        dash->array.clear();
        return true;
    }

    Array<float> values;
    while (*str) {
        char* end;
        auto value = toFloat(str, &end);
        if (end == str || value < 0.0f || !std::isfinite(value)) return false;

        if (*end == '%') {
            // Refers to the diagonal length of the viewport.
            // https://www.w3.org/TR/SVG2/coords.html#Units
            auto& box = ctx->parser->global;
            value *= hypotf(box.w, box.h) / sqrtf(2.0f) * 0.01f;
            ++end;
        } else {
            while (isalpha((unsigned char)*end))
                ++end;
            // check the previous letter since toFloat() may have consumed the unit
            if (isalpha((unsigned char)end[-1])) {
                auto scale = svgUnitScale(str, emBase, 0.0f, end);
                if (scale == 0.0f) return false;
                value *= scale;
            }
        }
        if (*end && *end != ',' && !isspace((unsigned char)*end)) return false;
        values.push(value);
        str = svgUtilSkipWhiteSpace(svgSkipWhiteSpaceAndComma(end), nullptr);
    }
    if (values.empty()) return false;
    values.move(dash->array);
    return true;
}

char* svgDecodeUrl(char* url)
{
    auto dst = url;
    for (auto src = url; *src; ++src, ++dst) {
        if (*src == '%' && isxdigit((unsigned char)src[1]) && isxdigit((unsigned char)src[2])) {
            *dst = (_hexCharToDec(src[1]) << 4) + _hexCharToDec(src[2]);
            src += 2;
        } else *dst = *src;
    }
    *dst = '\0';
    return url;
}

char* svgParseUrlId(const char* url)
{
    auto open = strchr(url, '(');
    auto close = strchr(url, ')');
    if (!open || !close || open >= close) return nullptr;

    open = strchr(url, '#');
    if (!open || open >= close) return nullptr;

    ++open;
    --close;

    // trim the rest of the spaces and the quote marks if any
    while (open < close && (*close == ' ' || *close == '\'' || *close == '\"'))
        --close;

    // quick verification
    for (auto id = open; id < close; id++) {
        if (*id == ' ' || *id == '\'') return nullptr;
    }

    return svgDecodeUrl(duplicate(open, (close - open + 1)));
}

bool svgParseColor(const char* str, uint8_t& r, uint8_t& g, uint8_t& b, uint8_t* a, char** ref)
{
    auto len = strlen(str);

    if (str[0] == '#') {
        return _parseHexColor(str, len, r, g, b, a);
    } else if (!strcasecmp(str, "transparent")) {
        r = g = b = 0;
        if (a) *a = 0;
        return true;
    } else if (!strncasecmp(str, "rgb(", 4) || !strncasecmp(str, "rgba(", 5)) {
        return _parseColor(strchr(str, '(') + 1, false, r, g, b, a);
    } else if (!strncasecmp(str, "hsl(", 4) || !strncasecmp(str, "hsla(", 5)) {
        return _parseColor(strchr(str, '(') + 1, true, r, g, b, a);
    } else if (ref && len >= 3 && !strncmp(str, "url", 3)) {
        tvg::free(*ref);
        *ref = svgParseUrlId((const char*)(str + 3));
        return true;
    } else {
        // Handle named color (binary search) - colors[] must remain sorted
        int low = 0, high = static_cast<int>(sizeof(colors) / sizeof(colors[0])) - 1;
        while (low <= high) {
            auto mid = (low + high) / 2;
            auto cmp = strcasecmp(str, colors[mid].name);
            if (cmp == 0) {
                r = colors[mid].value.r;
                g = colors[mid].value.g;
                b = colors[mid].value.b;
                return true;
            }
            if (cmp < 0) high = mid - 1;
            else low = mid + 1;
        }
    }
    return false;
}

// https://www.w3.org/TR/SVG/coords.html#TransformAttribute
void svgParseTransform(const char* value, Matrix*& transform, const Box* view, float emBase)
{
    const int POINT_CNT = 8;

    auto matrix = tvg::identity();
    auto out = &matrix;

    float points[POINT_CNT];
    int ptCount = 0;
    auto str = (char*)value;
    auto end = str + strlen(str);

    if (view && !strcasecmp(value, "none")) str = end;

    while (str < end) {
        auto state = MatrixState::Unknown;

        if (isspace(*str) || (*str == ',')) {
            ++str;
            continue;
        }
        for (unsigned int i = 0; i < sizeof(matrixTags) / sizeof(matrixTags[0]); i++) {
            if (!(view ? strncasecmp : strncmp)(matrixTags[i].tag, str, matrixTags[i].sz - 1)) {
                state = matrixTags[i].state;
                str += (matrixTags[i].sz - 1);
                break;
            }
        }
        if (state == MatrixState::Unknown || (!view && state >= MatrixState::TranslateX)) return;

        str = (char*)svgUtilSkipWhiteSpace(str, end);
        if (*str != '(') return;
        ++str;
        str = _parseNumbersArray(str, points, &ptCount, POINT_CNT, state, view, emBase);
        if (*str != ')') return;
        ++str;

        if (state == MatrixState::Matrix) {
            if (ptCount != 6) return;
            Matrix tmp = {points[0], points[2], points[4], points[1], points[3], points[5], 0, 0, 1};
            *out *= tmp;
        } else if (state == MatrixState::Translate) {
            if (ptCount == 1) {
                Matrix tmp = {1, 0, points[0], 0, 1, 0, 0, 0, 1};
                *out *= tmp;
            } else if (ptCount == 2) {
                Matrix tmp = {1, 0, points[0], 0, 1, points[1], 0, 0, 1};
                *out *= tmp;
            } else return;
        } else if (state == MatrixState::Rotate) {
            // Transform to signed.
            points[0] = fmodf(points[0], 360.0f);
            if (points[0] < 0) points[0] += 360.0f;
            auto c = cosf(deg2rad(points[0]));
            auto s = sinf(deg2rad(points[0]));
            if (ptCount == 1) {
                Matrix tmp = {c, -s, 0, s, c, 0, 0, 0, 1};
                *out *= tmp;
            } else if (ptCount == 3) {
                Matrix tmp = {1, 0, points[1], 0, 1, points[2], 0, 0, 1};
                *out *= tmp;
                tmp = {c, -s, 0, s, c, 0, 0, 0, 1};
                *out *= tmp;
                tmp = {1, 0, -points[1], 0, 1, -points[2], 0, 0, 1};
                *out *= tmp;
            } else {
                return;
            }
        } else if (state == MatrixState::Scale) {
            if (ptCount < 1 || ptCount > 2) return;
            auto sx = points[0];
            auto sy = sx;
            if (ptCount == 2) sy = points[1];
            Matrix tmp = {sx, 0, 0, 0, sy, 0, 0, 0, 1};
            *out *= tmp;
        } else if (state == MatrixState::SkewX) {
            if (ptCount != 1) return;
            auto deg = tanf(deg2rad(points[0]));
            Matrix tmp = {1, deg, 0, 0, 1, 0, 0, 0, 1};
            *out *= tmp;
        } else if (state == MatrixState::SkewY) {
            if (ptCount != 1) return;
            auto deg = tanf(deg2rad(points[0]));
            Matrix tmp = {1, 0, 0, deg, 1, 0, 0, 0, 1};
            *out *= tmp;
        } else if (state == MatrixState::Skew) {
            if (ptCount < 1 || ptCount > 2) return;
            Matrix tmp = {1, tanf(deg2rad(points[0])), 0, ptCount == 2 ? tanf(deg2rad(points[1])) : 0.0f, 1, 0, 0, 0, 1};
            *out *= tmp;
        } else {
            if (ptCount != 1) return;
            auto tmp = tvg::identity();
            if (state == MatrixState::TranslateX) tmp.e13 = points[0];
            else if (state == MatrixState::TranslateY) tmp.e23 = points[0];
            else if (state == MatrixState::ScaleX) tmp.e11 = points[0];
            else tmp.e22 = points[0];
            *out *= tmp;
        }
    }
    if (!transform) transform = tvg::malloc<Matrix>(sizeof(Matrix));
    *transform = matrix;
}

bool svgParseFilterFunction(char* args, float emBase, SvgGaussianBlurNode& effect)
{
    if (effect.type == SvgFilterEffect::Opacity) {
        char* end;
        auto value = toFloat(args, &end);
        if (end == args) value = 1.0f;
        else if (*end == '%') {
            value /= 100.0f;
            ++end;
        }
        if (!(value >= 0.0f) || *svgUtilSkipWhiteSpace(end, nullptr)) return false;
        effect.opacity = remap255(std::min(value, 1.0f));
        return true;
    }
    float lengths[3] = {};
    unsigned count = 0;
    bool color = false;
    auto shadow = effect.type == SvgFilterEffect::DropShadow;
    effect.curColor = true;
    effect.opacity = effect.color.a = 255;
    for (auto p = (char*)svgUtilSkipWhiteSpace(args, nullptr); *p; p = (char*)svgUtilSkipWhiteSpace(p, nullptr)) {
        auto token = p;
        while (*p && !isspace((unsigned char)*p)) {
            if (*p == '(') {
                p = strchr(p, ')');
                if (!p) return false;
            }
            ++p;
        }
        if (*p) *p++ = 0;
        char* end;
        auto value = toFloat(token, &end);
        if (end == token) {
            if (!shadow || color) return false;
            auto& c = effect.color;
            effect.curColor = !strcasecmp(token, "currentColor");
            if (!effect.curColor && !svgParseColor(token, c.r, c.g, c.b, &c.a)) return false;
            if (count && *svgUtilSkipWhiteSpace(p, nullptr)) return false;
            color = true;
            continue;
        }
        if (count == 3) return false;
        while (end > token && isalpha((unsigned char)end[-1]))
            --end;
        if (*end) {
            auto scale = svgUnitScale(end, emBase, 0.0f);
            if (scale <= 0.0f) return false;
            value *= scale;
        }
        if (!std::isfinite(value)) return false;
        lengths[count++] = value;
    }
    if (shadow) {
        if (count < 2) return false;
        effect.dx = lengths[0];
        effect.dy = lengths[1];
    } else if (count != 1) return false;
    effect.stdDevX = effect.stdDevY = lengths[shadow ? 2 : 0];
    return effect.stdDevX >= 0.0f;
}

void svgParseGaussianBlurStdDeviation(const char** content, float* x, float* y)
{
    auto str = *content;
    float dx, dy;
    if (!svgParseNumber(&str, nullptr, &dx) || dx < 0.0f || !std::isfinite(dx)) return;
    dy = dx;
    if (*str && (!svgParseNumber(&str, nullptr, &dy) || dy < 0.0f || !std::isfinite(dy) || *str)) return;
    *x = dx;
    *y = dy;
}

const char* svgParseFontFamily(const char* p, char* dst)
{
    p = svgUtilSkipWhiteSpace(p, nullptr);
    if (!*p || *p == ',') return nullptr;

    auto quoted = *p == '\'' || *p == '"';
    auto delim = quoted ? *p++ : ',';
    while (*p && *p != delim) {
        auto c = *p++;
        if (c == '\\') {
            if (!*p) return nullptr;
            if (!isxdigit(static_cast<unsigned char>(*p))) c = *p++;
        } else if (!quoted && isspace(static_cast<unsigned char>(c))) {
            p = svgUtilSkipWhiteSpace(p, nullptr);
            if (!*p || *p == ',') break;
            c = ' ';
        } else if (!quoted && (c == '\'' || c == '"')) return nullptr;
        *dst++ = c;
    }
    *dst = '\0';
    if (quoted) {
        if (!*p) return nullptr;
        p = svgUtilSkipWhiteSpace(p + 1, nullptr);
        if (*p && *p != ',') return nullptr;
    }
    return p;
}

// Strip the white space in place, b64Decode() accepts it only between the groups of four characters
static size_t _decodeBase64(char* src, char** decoded)
{
    auto end = src;
    for (auto p = src; *p; ++p) {
        if (!isspace((unsigned char)*p)) *end++ = *p;
    }
    *end = '\0';
    return b64Decode(src, end - src, decoded);
}

const char* svgParseImageDataUri(char* href, char** decoded, size_t& size)
{
    if (!strncasecmp(href, ";base64,", sizeof(";base64,") - 1)) {
        size = _decodeBase64(href + sizeof(";base64,") - 1, decoded);
        return "";
    }

    const char* mimetype;
    imageMimeTypeEncoding encoding;
    if (!_isValidImageMimeTypeAndEncoding(&href, &mimetype, &encoding)) return nullptr;
    if (encoding == imageMimeTypeEncoding::utf8) {
        *decoded = svgDecodeUrl(duplicate(href));
        size = strlen(*decoded) + 1;
    } else size = _decodeBase64(href, decoded);
    return mimetype;
}

const char* svgParseFontDataUri(const FontFace& font, char** decoded, size_t& size)
{
    constexpr size_t MAX_SCAN = 40;
    constexpr size_t KEY_LEN = 10;  // "ttf;base64" / "otf;base64"
    auto limit = (font.srcLen < MAX_SCAN) ? font.srcLen : MAX_SCAN;

    for (size_t i = 0; i + KEY_LEN <= limit; ++i) {
        const char* type;
        if (!memcmp(font.src + i, "ttf;base64", KEY_LEN)) type = "ttf";
        else if (!memcmp(font.src + i, "otf;base64", KEY_LEN)) type = "otf";
        else continue;

        auto shift = i + KEY_LEN + 1;  // skip ","
        if (shift > font.srcLen || font.src[shift - 1] != ',') return nullptr;
        size = _decodeBase64(font.src + shift, decoded);
        return type;
    }
    return nullptr;
}
