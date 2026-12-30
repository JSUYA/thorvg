/*
 * Copyright (c) 2020 - 2026 ThorVG project. All rights reserved.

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

#include "tvgStr.h"
#include "tvgMath.h"
#include "tvgColor.h"
#include "tvgLoaderMgr.h"
#include "tvgXmlParser.h"
#include "tvgSvgLoader.h"
#include "tvgSvgBuilder.h"
#include "tvgSvgCssStyle.h"
#include "tvgSvgParser.h"
#include "tvgSvgUtil.h"

/************************************************************************/
/* Internal Class Implementation                                        */
/************************************************************************/

// TODO: support the def font and size as used in a system?
#define DEFAULT_FONT_SIZE 10.0f

typedef bool (*parseAttributes)(const char* buf, unsigned bufLength, xmlAttributeCb func, const void* data);
typedef SvgNode* (*FactoryMethod)(SvgParserContext* ctx, SvgNode* parent, const char* buf, unsigned bufLength, parseAttributes func);
typedef SvgStyleGradient* (*GradientFactoryMethod)(SvgParserContext* ctx, const char* buf, unsigned bufLength);
static bool _parseStyleAttr(void* data, const char* key, const char* value);
static bool _parseStyleAttr(void* data, const char* key, const char* value, bool style);

static constexpr struct {
    const char* tag;
    int sz;
    size_t offset;
} boxTags[] = {
    {"x", sizeof("x"), offsetof(Box, x)},
    {"y", sizeof("y"), offsetof(Box, y)},
    {"width", sizeof("width"), offsetof(Box, w)},
    {"height", sizeof("height"), offsetof(Box, h)}};

static void _copyId(char** to, const char* from)
{
    tvg::free(*to);
    if (from) {
        if (*from == '\0') *to = nullptr;
        else *to = duplicate(from);
    } else {
        *to = nullptr;
    }
}


static constexpr struct
{
    AspectRatioAlign align;
    const char* tag;
} alignTags[] = {
    { AspectRatioAlign::XMinYMin, "xMinYMin" },
    { AspectRatioAlign::XMidYMin, "xMidYMin" },
    { AspectRatioAlign::XMaxYMin, "xMaxYMin" },
    { AspectRatioAlign::XMinYMid, "xMinYMid" },
    { AspectRatioAlign::XMidYMid, "xMidYMid" },
    { AspectRatioAlign::XMaxYMid, "xMaxYMid" },
    { AspectRatioAlign::XMinYMax, "xMinYMax" },
    { AspectRatioAlign::XMidYMax, "xMidYMax" },
    { AspectRatioAlign::XMaxYMax, "xMaxYMax" },
};


static void _parseAspectRatio(const char** content, AspectRatioAlign* align, AspectRatioMeetOrSlice* meetOrSlice)
{
    if (STR_AS(*content, "none")) {
        *align = AspectRatioAlign::None;
        return;
    }

    for (unsigned int i = 0; i < sizeof(alignTags) / sizeof(alignTags[0]); i++) {
        if (!strncmp(*content, alignTags[i].tag, 8)) {
            *align = alignTags[i].align;
            *content += 8;
            *content = svgUtilSkipWhiteSpace(*content, nullptr);
            break;
        }
    }

    if (STR_AS(*content, "meet")) {
        *meetOrSlice = AspectRatioMeetOrSlice::Meet;
    } else if (STR_AS(*content, "slice")) {
        *meetOrSlice = AspectRatioMeetOrSlice::Slice;
    }
}

static float _findEmBaseFontSize(const SvgNode* from)
{
    for (auto n = from; n; n = n->parent) {
        if (n->style->flags & SvgStyleFlags::FontSize) return n->style->fontSize < 0.0f ? -n->style->fontSize * _findEmBaseFontSize(n->parent) : n->style->fontSize;
    }
    return DEFAULT_FONT_SIZE;
}

static bool _isNumber(const char* str)
{
    char* end = nullptr;
    toFloat(str, &end);
    return end != str;
}

static bool _isPercentage(const char* end)
{
    end = svgUtilSkipWhiteSpace(end, nullptr);
    return *end == '%';
}

// According to https://www.w3.org/TR/SVG/coords.html#Units
static float _toFloat(const SvgParser* parser, const char* str, SvgParserLengthType type, bool* percentage = nullptr)
{
    char* end = nullptr;
    auto parsedValue = toFloat(str, &end);

    auto relative = _isPercentage(end);
    if (percentage) *percentage = relative;
    if (relative) {
        if (percentage) return parsedValue / 100.0f;
        if (type == SvgParserLengthType::Vertical) return (parsedValue / 100.0f) * parser->global.h;
        if (type == SvgParserLengthType::Horizontal) return (parsedValue / 100.0f) * parser->global.w;
        if (type == SvgParserLengthType::Diagonal) return (sqrtf(powf(parser->global.w, 2) + powf(parser->global.h, 2)) / sqrtf(2.0f)) * (parsedValue / 100.0f);
        auto max = parser->global.w;
        if (max < parser->global.h) max = parser->global.h;
        return (parsedValue / 100.0f) * max;
    }
    if (!std::isfinite(parsedValue)) return 0.0f;
    // toFloat() consumes em and the first letter of ex
    while (end > str && isalpha((unsigned char)end[-1]))
        --end;
    auto unit = svgUtilSkipWhiteSpace(end, nullptr);
    auto len = 0;
    while (isalpha((unsigned char)unit[len]))
        ++len;
    if (len == 0) return parsedValue;
    if (len == 2 && !strncasecmp(unit, "vw", 2)) return parsedValue * parser->global.w * 0.01f;
    if (len == 2 && !strncasecmp(unit, "vh", 2)) return parsedValue * parser->global.h * 0.01f;
    if (len == 3 && !strncasecmp(unit, "rem", 3)) {
        auto root = parser->node;
        while (root && root->parent)
            root = root->parent;
        return parsedValue * _findEmBaseFontSize(root);
    }
    return parsedValue * svgUnitScale(unit, _findEmBaseFontSize(parser->node), 0.0f, unit + len);
}

static float _toFontSize(const SvgParser* parser, const char* str)
{
    char* end = nullptr;
    auto parsedValue = toFloat(str, &end);
    if (parsedValue < 0.0f || !std::isfinite(parsedValue)) return NAN;

    if (end == str) {
        static constexpr struct
        {
            const char* name;
            float scale;
        } sizes[] = {{"xx-small", 0.6f}, {"x-small", 0.75f}, {"small", 8.0f / 9.0f}, {"medium", 1.0f}, {"large", 1.2f}, {"x-large", 1.5f}, {"xx-large", 2.0f}, {"xxx-large", 3.0f}};
        for (auto& size : sizes) {
            if (!strcasecmp(str, size.name)) return DEFAULT_FONT_SIZE * size.scale;
        }
        if (!strcasecmp(str, "larger")) return -1.2f;
        if (!strcasecmp(str, "smaller")) return -1.0f / 1.2f;
        return !strcasecmp(str, "inherit") ? -1.0f : NAN;
    }
    if (_isPercentage(end)) return -parsedValue / 100.0f;
    if (svgUnitScale(str, 0.0f) == 0.0f) return -parsedValue * svgUnitScale(str, 1.0f);  // em or ex
    auto size = _toFloat(parser, str, SvgParserLengthType::Other);
    return size > 0.0f || parsedValue <= 0.0f ? size : NAN;
}

static float _gradientToFloat(const SvgParser* parser, const char* str, bool& isPercentage)
{
    char* end = nullptr;
    auto parsedValue = toFloat(str, &end);

    if (_isPercentage(end)) {
        isPercentage = true;
        return parsedValue / 100.0f;
    }
    isPercentage = false;
    return parsedValue * svgUnitScale(str, _findEmBaseFontSize(parser ? parser->node : nullptr));
}


static float _toOffset(const char* str)
{
    char* end = nullptr;
    auto strEnd = str + strlen(str);

    auto parsedValue = toFloat(str, &end);

    end = (char*)svgUtilSkipWhiteSpace(end, nullptr);
    auto ptr = strchr(str, '%');

    if (ptr) {
        parsedValue = parsedValue / 100.0f;
        if (end != ptr || (end + 1) != strEnd) return 0;
    } else if (end != strEnd) return 0;

    return parsedValue;
}

static int _toOpacity(const char* str, int fallback = 255)
{
    char* end = nullptr;
    auto opacity = toFloat(str, &end);

    if (end != str && std::isfinite(opacity)) {
        if (*end == '%') {
            opacity /= 100.0f;
            ++end;
        }
        if (!*end) return remap255<int>(tvg::clamp(opacity, 0.0f, 1.0f));
    }
    return fallback;
}

static SvgFontWeight _toFontWeight(const char* str)
{
    if (!strcasecmp(str, "normal")) return SvgFontWeight::Normal;
    if (!strcasecmp(str, "bold")) return SvgFontWeight::Bold;
    if (!strcasecmp(str, "inherit")) return SvgFontWeight::Inherit;
    if (!strcasecmp(str, "bolder")) return SvgFontWeight::Bolder;
    if (!strcasecmp(str, "lighter")) return SvgFontWeight::Lighter;

    char* end = nullptr;
    auto weight = strtol(str, &end, 10);
    end = (char*)svgUtilSkipWhiteSpace(end, nullptr);
    if (*end) return SvgFontWeight::Invalid;

    switch (weight) {
        case 100: return SvgFontWeight::Weight100;
        case 200: return SvgFontWeight::Weight200;
        case 300: return SvgFontWeight::Weight300;
        case 400: return SvgFontWeight::Normal;
        case 500: return SvgFontWeight::Weight500;
        case 600: return SvgFontWeight::Weight600;
        case 700: return SvgFontWeight::Bold;
        case 800: return SvgFontWeight::Weight800;
        case 900: return SvgFontWeight::Weight900;
        default: return SvgFontWeight::Invalid;
    }
}

static SvgMaskType _toMaskType(const char* str)
{
    return STR_AS(str, "alpha") ? SvgMaskType::Alpha : SvgMaskType::Luminance;
}


//The default rendering order: fill, stroke, markers
//If any is omitted, will be rendered in its default order after the specified ones.
static SvgPaintOrder _toPaintOrder(const char* str)
{
    auto position = 1;
    auto strokePosition = 0;
    auto fillPosition = 0;
    uint8_t markersPosition = 0;

    while (*(str = svgUtilSkipWhiteSpace(str, nullptr))) {
        if (!fillPosition && !strncmp(str, "fill", 4)) {
            fillPosition = position++;
            str += 4;
        } else if (!strokePosition && !strncmp(str, "stroke", 6)) {
            strokePosition = position++;
            str += 6;
        } else if (!markersPosition && !strncmp(str, "markers", 7)) {
            markersPosition = position++;
            str += 7;
        } else {
            return _toPaintOrder("fill stroke");
        }
        if (*str && !isspace((unsigned char)*str)) return _toPaintOrder("fill stroke");
    }

    if (fillPosition == 0) fillPosition = position++;
    if (strokePosition == 0) strokePosition = position++;
    if (markersPosition == 0) markersPosition = position;

    return {strokePosition < fillPosition, markersPosition};
}

#define _PARSE_TAG(Type, Name, Name1, Tags_Array, Default)                      \
    static Type _to##Name1(const char* str)                                     \
    {                                                                           \
        unsigned int i;                                                         \
                                                                                \
        for (i = 0; i < sizeof(Tags_Array) / sizeof(Tags_Array[0]); i++) {      \
            if (!strcasecmp(str, Tags_Array[i].tag)) return Tags_Array[i].Name; \
        }                                                                       \
        return Default;                                                         \
    }

/* parse the line cap used during stroking a path.
 * Value:    butt | round | square | inherit
 * Initial:    butt
 * https://www.w3.org/TR/SVG/painting.html
 */
static constexpr struct
{
    StrokeCap lineCap;
    const char* tag;
} lineCapTags[] = {
    { StrokeCap::Butt, "butt" },
    { StrokeCap::Round, "round" },
    { StrokeCap::Square, "square" }
};


_PARSE_TAG(StrokeCap, lineCap, LineCap, lineCapTags, StrokeCap::Butt)


/* parse the line join used during stroking a path.
 * Value:   miter | round | bevel | inherit
 * Initial:    miter
 * https://www.w3.org/TR/SVG/painting.html
 */
static constexpr struct
{
    StrokeJoin lineJoin;
    const char* tag;
} lineJoinTags[] = {
    { StrokeJoin::Miter, "miter" },
    { StrokeJoin::Round, "round" },
    { StrokeJoin::Bevel, "bevel" }
};


_PARSE_TAG(StrokeJoin, lineJoin, LineJoin, lineJoinTags, StrokeJoin::Miter)


/* parse the fill rule used during filling a path.
 * Value:   nonzero | evenodd | inherit
 * Initial:    nonzero
 * https://www.w3.org/TR/SVG/painting.html
 */
static constexpr struct
{
    FillRule fillRule;
    const char* tag;
} fillRuleTags[] = {
    { FillRule::EvenOdd, "evenodd" }
};


_PARSE_TAG(FillRule, fillRule, FillRule, fillRuleTags, FillRule::NonZero)


/* parse the blend mode applied to an element.
 * https://www.w3.org/TR/compositing-1/#mix-blend-mode
 */
static constexpr struct
{
    BlendMethod blendMode;
    const char* tag;
} blendModeTags[] = {
    { BlendMethod::Multiply,   "multiply" },
    { BlendMethod::Screen,     "screen" },
    { BlendMethod::Overlay,    "overlay" },
    { BlendMethod::Darken,     "darken" },
    { BlendMethod::Lighten,    "lighten" },
    { BlendMethod::ColorDodge, "color-dodge" },
    { BlendMethod::ColorBurn,  "color-burn" },
    { BlendMethod::HardLight,  "hard-light" },
    { BlendMethod::SoftLight,  "soft-light" },
    { BlendMethod::Difference, "difference" },
    { BlendMethod::Exclusion,  "exclusion" },
    { BlendMethod::Hue,        "hue" },
    { BlendMethod::Saturation, "saturation" },
    { BlendMethod::Color,      "color" },
    { BlendMethod::Luminosity, "luminosity" }
};


_PARSE_TAG(BlendMethod, blendMode, BlendMode, blendModeTags, BlendMethod::Normal)

static size_t _srcFromUrl(const char* url, const char*& src)
{
    if (strncasecmp(url, "url(", 4)) return 0;
    auto close = strchr(url + 4, ')');
    if (!close) return 0;

    constexpr auto trim = " \t\r\n'\"";
    src = url + 4 + strspn(url + 4, trim);
    while (close > src && strchr(trim, close[-1]))
        --close;
    return close - src;
}


#define LENGTH_DEF(Name, Value)     \
    {                               \
#Name, sizeof(#Name), Value \
    }


static bool _attrParseSvgNode(void* data, const char* key, const char* value)
{
    SvgParserContext* ctx = (SvgParserContext*)data;
    SvgNode* node = ctx->parser->node;
    SvgDocNode* doc = &(node->node.doc);

    if (STR_AS(key, "id")) _copyId(&node->id, value);
    else if (STR_AS(key, "class")) _copyId(&node->style->cssClass, value);
    else if (STR_AS(key, "width")) {
        if (!_isNumber(value)) return true;
        doc->w = _toFloat(ctx->parser, value, SvgParserLengthType::Horizontal);
        if (strpbrk(value, "%vV") && !(doc->viewFlag & SvgViewFlag::Viewbox)) {
            doc->viewFlag = (doc->viewFlag | SvgViewFlag::WidthInPercent);
        } else {
            doc->viewFlag = (doc->viewFlag | SvgViewFlag::Width);
        }
    } else if (STR_AS(key, "height")) {
        if (!_isNumber(value)) return true;
        doc->h = _toFloat(ctx->parser, value, SvgParserLengthType::Vertical);
        if (strpbrk(value, "%vV") && !(doc->viewFlag & SvgViewFlag::Viewbox)) {
            doc->viewFlag = (doc->viewFlag | SvgViewFlag::HeightInPercent);
        } else {
            doc->viewFlag = (doc->viewFlag | SvgViewFlag::Height);
        }
    } else if (STR_AS(key, "viewBox")) {
        if (svgParseNumber(&value, nullptr, &doc->vbox.x)) {
            if (svgParseNumber(&value, nullptr, &doc->vbox.y)) {
                if (svgParseNumber(&value, nullptr, &doc->vbox.w)) {
                    if (svgParseNumber(&value, nullptr, &doc->vbox.h)) {
                        doc->viewFlag = (doc->viewFlag | SvgViewFlag::Viewbox);
                        ctx->parser->global.h = doc->vbox.h;
                    }
                    ctx->parser->global.w = doc->vbox.w;
                }
                ctx->parser->global.y = doc->vbox.y;
            }
            ctx->parser->global.x = doc->vbox.x;
        }
        if ((doc->viewFlag & SvgViewFlag::Viewbox) && (doc->vbox.w < 0.0f || doc->vbox.h < 0.0f)) {
            doc->viewFlag = (SvgViewFlag)((uint32_t)doc->viewFlag & ~(uint32_t)SvgViewFlag::Viewbox);
            TVGLOG("SVG", "Negative values of the <viewBox> width and/or height - the attribute invalidated.");
        }
        if (!(doc->viewFlag & SvgViewFlag::Viewbox)) {
            ctx->parser->global.x = ctx->parser->global.y = 0.0f;
            ctx->parser->global.w = ctx->parser->global.h = 1.0f;
        }
    } else if (STR_AS(key, "preserveAspectRatio")) {
        _parseAspectRatio(&value, &doc->align, &doc->meetOrSlice);
    } else if (STR_AS(key, "style")) {
        return xmlParseW3CAttribute(value, strlen(value), _parseStyleAttr, ctx);
#ifdef THORVG_LOG_ENABLED
    } else if ((STR_AS(key, "x") || STR_AS(key, "y")) && fabsf(toFloat(value, nullptr)) > FLOAT_EPSILON) {
        TVGLOG("SVG", "Unsupported attributes used [Elements type: Svg][Attribute: %s][Value: %s]", key, value);
#endif
    } else {
        return _parseStyleAttr(ctx, key, value, false);
    }
    return true;
}


//https://www.w3.org/TR/SVGTiny12/painting.html#SpecifyingPaint
static void _handlePaintAttr(SvgPaint* paint, const char* value)
{
    paint->context = SvgContextPaint::None;
    if (!strcasecmp(value, "context-fill")) paint->context = SvgContextPaint::Fill;
    else if (!strcasecmp(value, "context-stroke")) paint->context = SvgContextPaint::Stroke;
    if (!strcasecmp(value, "none")) {
        //No paint property
        paint->none = true;
        return;
    }
    if (paint->context != SvgContextPaint::None || !strcasecmp(value, "currentColor")) {
        paint->curColor = (paint->context == SvgContextPaint::None);
        paint->none = false;
        tvg::free(paint->url);
        paint->url = nullptr;
        return;
    }
    paint->color.a = 255;
    if (svgParseColor(value, paint->color.r, paint->color.g, paint->color.b, &paint->color.a, &paint->url)) {
        paint->none = false;
        paint->curColor = false;
        if (paint->url && !strncmp(value, "url", 3)) {
            auto fallback = svgUtilSkipWhiteSpace(strchr(value, ')') + 1, nullptr);
            paint->curColor = !strcasecmp(fallback, "currentColor");
            if (!paint->curColor && !svgParseColor(fallback, paint->color.r, paint->color.g, paint->color.b, &paint->color.a)) paint->color.a = 0;
        } else {
            tvg::free(paint->url);
            paint->url = nullptr;
        }
    }
}

static void _handleColorAttr(TVG_UNUSED SvgParserContext* ctx, SvgNode* node, const char* value)
{
    auto style = node->style;
    style->color.a = 255;
    if (svgParseColor(value, style->color.r, style->color.g, style->color.b, &style->color.a)) {
        style->curColorSet = true;
    }
}

static void _handleFillAttr(TVG_UNUSED SvgParserContext* ctx, SvgNode* node, const char* value)
{
    auto style = node->style;
    style->fill.flags = (style->fill.flags | SvgFillFlags::Paint);
    _handlePaintAttr(&style->fill.paint, value);
}

static void _handleStrokeAttr(TVG_UNUSED SvgParserContext* ctx, SvgNode* node, const char* value)
{
    auto style = node->style;
    style->stroke.flags = (style->stroke.flags | SvgStrokeFlags::Paint);
    _handlePaintAttr(&style->stroke.paint, value);
}

static void _handleStrokeOpacityAttr(TVG_UNUSED SvgParserContext* ctx, SvgNode* node, const char* value)
{
    node->style->stroke.flags = (node->style->stroke.flags | SvgStrokeFlags::Opacity);
    node->style->stroke.opacity = _toOpacity(value);
}

static void _handleStrokeDashArrayAttr(SvgParserContext* ctx, SvgNode* node, const char* value)
{
    if (svgParseDashArray(ctx, value, &node->style->stroke.dash, _findEmBaseFontSize(node))) {
        node->style->stroke.flags = (node->style->stroke.flags | SvgStrokeFlags::Dash);
    }
}

static void _handleStrokeDashOffsetAttr(SvgParserContext* ctx, SvgNode* node, const char* value)
{
    node->style->stroke.flags = (node->style->stroke.flags | SvgStrokeFlags::DashOffset);
    node->style->stroke.dash.offset = _toFloat(ctx->parser, value, SvgParserLengthType::Diagonal);
}

static void _handleStrokeWidthAttr(SvgParserContext* ctx, SvgNode* node, const char* value)
{
    node->style->stroke.flags = (node->style->stroke.flags | SvgStrokeFlags::Width);
    node->style->stroke.width = _toFloat(ctx->parser, value, SvgParserLengthType::Diagonal);
}

static void _handleStrokeLineCapAttr(TVG_UNUSED SvgParserContext* ctx, SvgNode* node, const char* value)
{
    node->style->stroke.flags = (node->style->stroke.flags | SvgStrokeFlags::Cap);
    node->style->stroke.cap = _toLineCap(value);
}

static void _handleStrokeLineJoinAttr(TVG_UNUSED SvgParserContext* ctx, SvgNode* node, const char* value)
{
    node->style->stroke.flags = (node->style->stroke.flags | SvgStrokeFlags::Join);
    node->style->stroke.join = _toLineJoin(value);
}

static void _handleStrokeMiterlimitAttr(SvgParserContext* ctx, SvgNode* node, const char* value)
{
    char* end = nullptr;
    const float miterlimit = toFloat(value, &end);

    // https://www.w3.org/TR/SVG2/painting.html#LineJoin
    // - A value less than 1 for stroke-miterlimit must be treated as an illegal value.
    if (miterlimit < 1.0f || !std::isfinite(miterlimit) || *svgUtilSkipWhiteSpace(end, nullptr)) {
        TVGERR("SVG", "A stroke-miterlimit change (%f <- %s) with an illegal value is omitted.", node->style->stroke.miterlimit, value);
        return;
    }

    node->style->stroke.flags = (node->style->stroke.flags | SvgStrokeFlags::Miterlimit);
    node->style->stroke.miterlimit = miterlimit;
}

static void _handleFillRuleAttr(TVG_UNUSED SvgParserContext* ctx, SvgNode* node, const char* value)
{
    node->style->fill.flags = (node->style->fill.flags | SvgFillFlags::FillRule);
    node->style->fill.fillRule = _toFillRule(value);
}

static void _handleOpacityAttr(TVG_UNUSED SvgParserContext* ctx, SvgNode* node, const char* value)
{
    node->style->flags = (node->style->flags | SvgStyleFlags::Opacity);
    node->style->opacity = _toOpacity(value);
}

static void _handleFillOpacityAttr(TVG_UNUSED SvgParserContext* ctx, SvgNode* node, const char* value)
{
    node->style->fill.flags = (node->style->fill.flags | SvgFillFlags::Opacity);
    node->style->fill.opacity = _toOpacity(value);
}

static Point _transformOrigin(const SvgParser* parser, const char* value, Point* ratio = nullptr)
{
    auto resolve = [&](const char* str, const char* edge, float size, SvgParserLengthType type, float& fraction) {
        if (STR_AS(str, "center")) fraction = 0.5f;
        else if (STR_AS(str, edge)) fraction = 1.0f;
        else if (strchr(str, '%')) fraction = toFloat(str, nullptr) / 100.0f;
        else return _toFloat(parser, str, type);
        return size * fraction;
    };

    Point origin = {}, fractions = {};
    auto copy = duplicate(value);
    char* save = nullptr;
    const char* x = strtok_r(copy, " \t\r\n", &save);
    const char* y = strtok_r(nullptr, " \t\r\n", &save);
    if (x) {
        if (!y) y = "center";
        if (STR_AS(x, "top") || STR_AS(x, "bottom") || STR_AS(y, "left") || STR_AS(y, "right")) std::swap(x, y);
        origin = {resolve(x, "right", parser->global.w, SvgParserLengthType::Horizontal, fractions.x), resolve(y, "bottom", parser->global.h, SvgParserLengthType::Vertical, fractions.y)};
    }
    tvg::free(copy);
    if (ratio) *ratio = fractions;
    return origin;
}

static void _applyOrigin(Matrix* matrix, const Point& origin)
{
    if (!matrix) return;
    translate(matrix, origin);
    translateR(matrix, -origin);
}

static void _handleTransformOriginAttr(SvgParserContext* ctx, SvgNode* node, const char* value)
{
    node->style->origin = _transformOrigin(ctx->parser, value, &node->style->originRatio);
}

static void _handleTransformBoxAttr(TVG_UNUSED SvgParserContext* ctx, SvgNode* node, const char* value)
{
    node->style->fillBox = !strcasecmp(value, "fill-box") || !strcasecmp(value, "content-box");
}

static void _handleTransformAttr(SvgParserContext* ctx, SvgNode* node, const char* value)
{
    svgParseTransform(value, node->transform, &ctx->parser->global, _findEmBaseFontSize(node));
}

static void _handleClipPathAttr(TVG_UNUSED SvgParserContext* ctx, SvgNode* node, const char* value)
{
    auto style = node->style;
    int len = strlen(value);
    if (len >= 3 && !strncmp(value, "url", 3)) {
        tvg::free(style->clipPath.url);
        style->clipPath.url = svgParseUrlId((const char*)(value + 3));
    } else if (STR_AS(value, "none")) {
        tvg::free(style->clipPath.url);
        style->clipPath.url = nullptr;
    }
}

static void _handleMaskAttr(TVG_UNUSED SvgParserContext* ctx, SvgNode* node, const char* value)
{
    auto style = node->style;
    int len = strlen(value);
    if (len >= 3 && !strncmp(value, "url", 3)) {
        tvg::free(style->mask.url);
        style->mask.url = svgParseUrlId((const char*)(value + 3));
    } else if (STR_AS(value, "none")) {
        tvg::free(style->mask.url);
        style->mask.url = nullptr;
    }
}

static void _handleFloodColorAttr(TVG_UNUSED SvgParserContext* ctx, SvgNode* node, const char* value)
{
    auto& color = node->style->floodColor;
    node->style->floodCurrent = !strcasecmp(value, "currentColor");
    color = {0, 0, 0, 255};
    if (!strcasecmp(value, "inherit")) {
        if (node->parent && (node->parent->style->flags & SvgStyleFlags::FloodColor)) {
            color = node->parent->style->floodColor;
            node->style->floodCurrent = node->parent->style->floodCurrent;
        }
    } else if (!node->style->floodCurrent) svgParseColor(value, color.r, color.g, color.b, &color.a);
}

static void _handleFloodOpacityAttr(TVG_UNUSED SvgParserContext* ctx, SvgNode* node, const char* value)
{
    node->style->floodOpacity = _toOpacity(value);
}

static void _handleColorInterpolationFiltersAttr(TVG_UNUSED SvgParserContext* ctx, SvgNode* node, const char* value)
{
    node->style->filterSRGB = !strcasecmp(value, "sRGB");
}

static void _handleStopColorAttr(TVG_UNUSED SvgParserContext* ctx, SvgNode* node, const char* value)
{
    auto& color = node->style->stopColor;
    node->style->stopCurrent = !strcasecmp(value, "currentColor");
    color.a = 255;
    if (!node->style->stopCurrent) svgParseColor(value, color.r, color.g, color.b, &color.a);
}

static void _handleStopOpacityAttr(TVG_UNUSED SvgParserContext* ctx, SvgNode* node, const char* value)
{
    node->style->stopOpacity = _toOpacity(value);
}

static void _handleFilterAttr(SvgParserContext* ctx, SvgNode* node, const char* value)
{
    auto& functions = ctx->filterFunctions;
    auto first = functions.count;
    if (STR_AS(value, "none")) value += 4;
    else if (!*value) return;
    for (value = svgUtilSkipWhiteSpace(value, nullptr); *value; value = svgUtilSkipWhiteSpace(value, nullptr)) {
        SvgFilterFunction function = {};
        auto& type = function.effect.type;
        if (!strncasecmp(value, "url(", 4)) type = SvgFilterEffect::Reference;
        else if (!strncasecmp(value, "drop-shadow(", 12)) type = SvgFilterEffect::DropShadow;
        else if (!strncasecmp(value, "opacity(", 8)) type = SvgFilterEffect::Opacity;
        else if (strncasecmp(value, "blur(", 5)) break;
        value = strchr(value, '(') + 1;
        auto end = value;
        for (auto depth = 1; *end; ++end) {
            if (*end == '(') ++depth;
            else if (*end == ')' && --depth == 0) break;
        }
        if (!*end) break;
        if (type == SvgFilterEffect::Reference) function.url = svgParseUrlId(value - 1);
        else {
            auto args = tvg::duplicate(value, end - value);
            auto valid = svgParseFilterFunction(args, _findEmBaseFontSize(node), function.effect);
            tvg::free(args);
            if (!valid) break;
        }
        functions.push(function);
        value = end + 1;
    }
    if (!*value) node->style->filter = {first, functions.count - first};
}

static void _handleMaskTypeAttr(TVG_UNUSED SvgParserContext* ctx, SvgNode* node, const char* value)
{
    node->style->maskType = _toMaskType(value);
}

static void _handleOverflowAttr(TVG_UNUSED SvgParserContext* ctx, SvgNode* node, const char* value)
{
    if (STR_AS(value, "inherit")) node->style->overflowHidden = node->parent && node->parent->style->overflowHidden;
    else node->style->overflowHidden = !STR_AS(value, "visible") && !STR_AS(value, "auto");
}

template<int index>
static void _handleMarkerAttr(SvgParserContext* ctx, SvgNode* node, const char* value)
{
    auto id = svgParseUrlId(value);
    if (id) ctx->markers.push({nullptr, id});
    node->style->markers[index] = id ? ctx->markers.count : 0;
}

static void _handleVisibilityAttr(TVG_UNUSED SvgParserContext* ctx, SvgNode* node, const char* value)
{
    node->style->hidden = STR_AS(value, "hidden") || STR_AS(value, "collapse");
}

static void _handleClipRuleAttr(TVG_UNUSED SvgParserContext* ctx, SvgNode* node, const char* value)
{
    node->style->clipRule = _toFillRule(value);
}

static void _handleDisplayAttr(TVG_UNUSED SvgParserContext* ctx, SvgNode* node, const char* value)
{
    //TODO : The display attribute can have various values as well as "none".
    //       The default is "inline" which means visible and "none" means invisible.
    //       Depending on the type of node, additional functionality may be required.
    //       refer to https://developer.mozilla.org/en-US/docs/Web/SVG/Attribute/display
    node->style->flags = (node->style->flags | SvgStyleFlags::Display);
    if (STR_AS(value, "none")) node->style->display = false;
    else node->style->display = true;
}

static void _handlePaintOrderAttr(TVG_UNUSED SvgParserContext* ctx, SvgNode* node, const char* value)
{
    node->style->flags = (node->style->flags | SvgStyleFlags::PaintOrder);
    node->style->paintOrder = _toPaintOrder(value);
}

static void _handleMixBlendModeAttr(TVG_UNUSED SvgParserContext* ctx, SvgNode* node, const char* value)
{
    node->style->blendMode = _toBlendMode(value);
    node->style->flags |= SvgStyleFlags::BlendMode;
}

static void _handleIsolationAttr(TVG_UNUSED SvgParserContext* ctx, SvgNode* node, const char* value)
{
    node->style->isolate = !strcasecmp(value, "isolate");
}

static void _handleImageRenderingAttr(TVG_UNUSED SvgParserContext* ctx, SvgNode* node, const char* value)
{
    auto nearest = STR_AS(value, "pixelated") || STR_AS(value, "crisp-edges") || STR_AS(value, "optimizeSpeed");
    node->style->imageRendering = nearest ? FilterMethod::Nearest : FilterMethod::Bilinear;
    node->style->flags |= SvgStyleFlags::ImageRendering;
}

static void _handleTextAnchorAttr(TVG_UNUSED SvgParserContext* ctx, SvgNode* node, const char* value)
{
    node->style->flags |= SvgStyleFlags::TextAnchor;
    if (STR_AS(value, "middle")) node->style->textAnchor = 0.5f;
    else if (STR_AS(value, "end")) node->style->textAnchor = 1.0f;
    else node->style->textAnchor = 0.0f;
}

static void _handleFontSizeAttr(SvgParserContext* ctx, SvgNode* node, const char* value)
{
    node->style->fontSize = _toFontSize(ctx->parser, value);
}

static void _handleFontFamilyAttr(TVG_UNUSED SvgParserContext* ctx, SvgNode* node, const char* value)
{
    svgUtilReplace(&node->style->fontFamily, value);
}

static void _handleFontStyleAttr(TVG_UNUSED SvgParserContext* ctx, SvgNode* node, const char* value)
{
    node->style->italic = strcasecmp(value, "normal");
}

static void _handleFontWeightAttr(TVG_UNUSED SvgParserContext* ctx, SvgNode* node, const char* value)
{
    node->style->fontWeight = _toFontWeight(value);
    node->style->flags |= SvgStyleFlags::FontWeight;
}

static SvgBaseline _toBaseline(const char* str)
{
    if (STR_AS(str, "alphabetic")) return SvgBaseline::Alphabetic;
    if (STR_AS(str, "before-edge") || STR_AS(str, "text-before-edge") || STR_AS(str, "text-top")) return SvgBaseline::BeforeEdge;
    if (STR_AS(str, "after-edge") || STR_AS(str, "text-after-edge") || STR_AS(str, "ideographic") || STR_AS(str, "text-bottom")) return SvgBaseline::AfterEdge;
    if (STR_AS(str, "central")) return SvgBaseline::Central;
    if (STR_AS(str, "middle")) return SvgBaseline::Middle;
    if (STR_AS(str, "hanging")) return SvgBaseline::Hanging;
    if (STR_AS(str, "mathematical")) return SvgBaseline::Mathematical;
    return SvgBaseline::Auto;
}

static void _handleAlignmentBaselineAttr(TVG_UNUSED SvgParserContext* ctx, SvgNode* node, const char* value)
{
    node->style->flags |= SvgStyleFlags::AlignmentBaseline;
    node->style->alignmentBaseline = _toBaseline(value);
}

static void _handleDominantBaselineAttr(TVG_UNUSED SvgParserContext* ctx, SvgNode* node, const char* value)
{
    node->style->flags |= SvgStyleFlags::DominantBaseline;
    node->style->dominantBaseline = _toBaseline(value);
}

static float _toSpacing(const char* value, bool& relative)
{
    char* end = nullptr;
    auto parsed = toFloat(value, &end);
    auto percentage = _isPercentage(end);
    relative = percentage || svgUnitScale(value, 0.0f) == 0.0f;  // em or ex
    return parsed * (percentage ? 0.01f : svgUnitScale(value, 1.0f));
}

static void _handleBaselineShiftAttr(TVG_UNUSED SvgParserContext* ctx, SvgNode* node, const char* value)
{
    node->style->baselineShiftBase = SvgFontBase::Parent;
    // default offsets: https://www.w3.org/TR/css-inline-3/#baseline-shift-property
    if (STR_AS(value, "sub")) node->style->baselineShift = -0.2f;
    else if (STR_AS(value, "super")) node->style->baselineShift = 1.0f / 3.0f;
    else {
        bool relative;
        node->style->baselineShift = _toSpacing(value, relative);
        node->style->baselineShiftBase = relative ? SvgFontBase::Own : SvgFontBase::None;
    }
}

static void _handleLetterSpacingAttr(TVG_UNUSED SvgParserContext* ctx, SvgNode* node, const char* value)
{
    node->style->flags |= SvgStyleFlags::LetterSpacing;
    node->style->letterSpacing = _toSpacing(value, node->style->letterSpacingRelative);
}

static void _handleWordSpacingAttr(TVG_UNUSED SvgParserContext* ctx, SvgNode* node, const char* value)
{
    node->style->flags |= SvgStyleFlags::WordSpacing;
    node->style->wordSpacing = _toSpacing(value, node->style->wordSpacingRelative);
}

typedef void (*styleMethod)(SvgParserContext* ctx, SvgNode* node, const char* value);

#define STYLE_DEF(Name, Name1, Flag) { #Name, sizeof(#Name), _handle##Name1##Attr, Flag }


static constexpr struct
{
    const char* tag;
    int sz;
    styleMethod tagHandler;
    SvgStyleFlags flag;
} styleTags[] = {
    // hyphenated names below are macro identifiers, not subtraction; keep them intact
    // clang-format off
    STYLE_DEF(color, Color, SvgStyleFlags::Color),
    STYLE_DEF(fill, Fill, SvgStyleFlags::Fill),
    STYLE_DEF(fill-rule, FillRule, SvgStyleFlags::FillRule),
    STYLE_DEF(fill-opacity, FillOpacity, SvgStyleFlags::FillOpacity),
    STYLE_DEF(opacity, Opacity, SvgStyleFlags::Opacity),
    STYLE_DEF(stroke, Stroke, SvgStyleFlags::Stroke),
    STYLE_DEF(stroke-width, StrokeWidth, SvgStyleFlags::StrokeWidth),
    STYLE_DEF(stroke-linejoin, StrokeLineJoin, SvgStyleFlags::StrokeLineJoin),
    STYLE_DEF(stroke-miterlimit, StrokeMiterlimit, SvgStyleFlags::StrokeMiterlimit),
    STYLE_DEF(stroke-linecap, StrokeLineCap, SvgStyleFlags::StrokeLineCap),
    STYLE_DEF(stroke-opacity, StrokeOpacity, SvgStyleFlags::StrokeOpacity),
    STYLE_DEF(stroke-dasharray, StrokeDashArray, SvgStyleFlags::StrokeDashArray),
    STYLE_DEF(stroke-dashoffset, StrokeDashOffset, SvgStyleFlags::StrokeDashOffset),
    STYLE_DEF(transform, Transform, SvgStyleFlags::Transform),
    STYLE_DEF(transform-box, TransformBox, SvgStyleFlags::TransformBox),
    STYLE_DEF(transform-origin, TransformOrigin, SvgStyleFlags::TransformOrigin),
    STYLE_DEF(clip-path, ClipPath, SvgStyleFlags::ClipPath),
    STYLE_DEF(mask, Mask, SvgStyleFlags::Mask),
    STYLE_DEF(mask-type, MaskType, SvgStyleFlags::MaskType),
    STYLE_DEF(overflow, Overflow, SvgStyleFlags::Overflow),
    {"marker-start", sizeof("marker-start"), _handleMarkerAttr<0>, SvgStyleFlags::MarkerStart},
    {"marker-mid", sizeof("marker-mid"), _handleMarkerAttr<1>, SvgStyleFlags::MarkerMid},
    {"marker-end", sizeof("marker-end"), _handleMarkerAttr<2>, SvgStyleFlags::MarkerEnd},
    STYLE_DEF(visibility, Visibility, SvgStyleFlags::Visibility),
    STYLE_DEF(clip-rule, ClipRule, SvgStyleFlags::ClipRule),
    STYLE_DEF(display, Display, SvgStyleFlags::Display),
    STYLE_DEF(paint-order, PaintOrder, SvgStyleFlags::PaintOrder),
    STYLE_DEF(flood-color, FloodColor, SvgStyleFlags::FloodColor),
    STYLE_DEF(flood-opacity, FloodOpacity, SvgStyleFlags::FloodOpacity),
    STYLE_DEF(color-interpolation-filters, ColorInterpolationFilters, SvgStyleFlags::ColorInterpolationFilters),
    STYLE_DEF(stop-color, StopColor, SvgStyleFlags::StopColor),
    STYLE_DEF(stop-opacity, StopOpacity, SvgStyleFlags::StopOpacity),
    STYLE_DEF(filter, Filter, SvgStyleFlags::Filter),
    STYLE_DEF(mix-blend-mode, MixBlendMode, SvgStyleFlags::BlendMode),
    STYLE_DEF(isolation, Isolation, SvgStyleFlags::Isolation),
    STYLE_DEF(image-rendering, ImageRendering, SvgStyleFlags::ImageRendering),
    STYLE_DEF(text-anchor, TextAnchor, SvgStyleFlags::TextAnchor),
    STYLE_DEF(alignment-baseline, AlignmentBaseline, SvgStyleFlags::AlignmentBaseline),
    STYLE_DEF(dominant-baseline, DominantBaseline, SvgStyleFlags::DominantBaseline),
    STYLE_DEF(baseline-shift, BaselineShift, SvgStyleFlags::BaselineShift),
    STYLE_DEF(font-size, FontSize, SvgStyleFlags::FontSize),
    STYLE_DEF(font-family, FontFamily, SvgStyleFlags::FontFamily),
    STYLE_DEF(font-style, FontStyle, SvgStyleFlags::FontStyle),
    STYLE_DEF(font-weight, FontWeight, SvgStyleFlags::FontWeight),
    STYLE_DEF(letter-spacing, LetterSpacing, SvgStyleFlags::LetterSpacing),
    STYLE_DEF(word-spacing, WordSpacing, SvgStyleFlags::WordSpacing)
};
// clang-format on

static SvgXmlSpace _toXmlSpace(const char* str)
{
    if (STR_AS(str, "default")) return SvgXmlSpace::Default;
    if (STR_AS(str, "preserve")) return SvgXmlSpace::Preserve;
    return SvgXmlSpace::None;
}

// The language of the user is unknown, English is assumed.
static bool _matchesLanguage(const char* value)
{
    for (; value; value = strchr(value, ',')) {
        value = svgUtilSkipWhiteSpace(svgSkipWhiteSpaceAndComma(value), nullptr);
        if (!strncasecmp(value, "en", 2) && !isalnum((unsigned char)value[2])) return true;
    }
    return false;
}

static const char* _findImportant(const char* value)
{
    auto ptr = strrchr(value, '!');
    if (!ptr) return nullptr;
    auto word = svgUtilSkipWhiteSpace(ptr + 1, nullptr);
    return strncasecmp(word, "important", 9) || *svgUtilSkipWhiteSpace(word + 9, nullptr) ? nullptr : ptr;
}

static bool _parseFont(SvgParserContext* ctx, const char* value)
{
    string weight = "normal", style = "normal", size;
    while (*value) {
        auto end = value + strcspn(value, " \t\r\n/");
        if (end == value) return false;
        size.assign(value, end - value);
        value = svgUtilSkipWhiteSpace(end, nullptr);
        if (!strcasecmp(size.c_str(), "normal") || !strcasecmp(size.c_str(), "small-caps")) continue;
        if (!strcasecmp(size.c_str(), "italic") || !strcasecmp(size.c_str(), "oblique")) style = size;
        else if (_toFontWeight(size.c_str()) != SvgFontWeight::Invalid) weight = size;
        else break;
    }

    if (!*value || (isdigit((unsigned char)size.back()) && toFloat(size.c_str(), nullptr) != 0.0f) || std::isnan(_toFontSize(ctx->parser, size.c_str()))) return false;
    if (*value == '/') {
        value = svgUtilSkipWhiteSpace(value + 1, nullptr);
        value = svgUtilSkipWhiteSpace(value + strcspn(value, " \t\r\n"), nullptr);
    }
    if (!*value || *value == ',' || *value == '!') return false;
    auto important = _findImportant(value) ? "!important" : "";
    _parseStyleAttr(ctx, "font-style", (style + important).c_str(), true);
    _parseStyleAttr(ctx, "font-weight", (weight + important).c_str(), true);
    _parseStyleAttr(ctx, "font-size", (size + important).c_str(), true);
    return _parseStyleAttr(ctx, "font-family", value, true);
}

static bool _isPaint(const char* value)
{
    if (!strncmp(value, "url", 3)) {
        auto end = strchr(value, ')');
        if (!end) return false;
        value = svgUtilSkipWhiteSpace(end + 1, nullptr);
        if (!*value) return true;
    } else if (!strcasecmp(value, "context-fill") || !strcasecmp(value, "context-stroke")) return true;

    uint8_t c;
    return !strcasecmp(value, "none") || !strcasecmp(value, "currentColor") || svgParseColor(value, c, c, c, nullptr);
}

static bool _parseStyleAttr(void* data, const char* key, const char* value, bool style)
{
    if (!key || !value) return false;

    //Trim the white space
    key = svgUtilSkipWhiteSpace(key, nullptr);
    value = svgUtilSkipWhiteSpace(value, nullptr);

    auto ctx = (SvgParserContext*)data;
    auto node = ctx->parser->node;

    if (style && node->type == SvgNodeType::Doc && (STR_AS(key, "background-color") || STR_AS(key, "background"))) {
        RGBA color = {0, 0, 0, 255};
        if (!svgParseColor(value, color.r, color.g, color.b, &color.a)) return false;
        node->node.doc.background = color;
        return true;
    }
    if (!style && STR_AS(key, "systemLanguage")) {
        node->excluded |= !_matchesLanguage(value);
        return true;
    }
    if (!style && STR_AS(key, "requiredExtensions")) {
        node->excluded = true;
        return true;
    }
    if (style && STR_AS(key, "font")) return _parseFont(ctx, value);
    if (!style && STR_AS(key, "transform")) {
        if (!(node->style->flags & SvgStyleFlags::Transform)) svgParseTransform(value, node->transform);
        return true;
    }
    if (style && STR_AS(key, "marker")) {
        _parseStyleAttr(ctx, "marker-start", value, true);
        _parseStyleAttr(ctx, "marker-mid", value, true);
        return _parseStyleAttr(ctx, "marker-end", value, true);
    }
    if (!style && STR_AS(key, "pathLength")) {
        node->style->stroke.dash.pathLength = toFloat(value, nullptr);
        return true;
    }
    if (!style && STR_AS(key, "xml:space")) {
        node->xmlSpace = _toXmlSpace(value);
        return true;
    }

    int sz = strlen(key);
    for (unsigned int i = 0; i < sizeof(styleTags) / sizeof(styleTags[0]); i++) {
        if (styleTags[i].sz - 1 == sz && !strncmp(styleTags[i].tag, key, sz)) {
            bool importance = false;
            auto ptr = style ? _findImportant(value) : nullptr;
            if (ptr) {
                size_t size = ptr - value;
                while (size > 0 && isspace(value[size - 1])) {
                    size--;
                }
                value = duplicate(value, size);
                importance = true;
            }
            auto valid = true;
            if (!strcasecmp(value, "inherit") && styleTags[i].flag != SvgStyleFlags::FontSize && styleTags[i].flag != SvgStyleFlags::FontWeight && styleTags[i].flag != SvgStyleFlags::Display && styleTags[i].flag != SvgStyleFlags::Overflow && styleTags[i].flag != SvgStyleFlags::FloodColor) {
                valid = false;  // keep the inherited value
            } else if (styleTags[i].flag == SvgStyleFlags::BlendMode || styleTags[i].flag == SvgStyleFlags::Isolation) {
                valid = style;
            } else if (styleTags[i].flag == SvgStyleFlags::Overflow) {
                valid = STR_AS(value, "visible") || STR_AS(value, "auto") || STR_AS(value, "hidden") || STR_AS(value, "scroll") || STR_AS(value, "inherit");
            } else if (styleTags[i].flag == SvgStyleFlags::FontSize) {
                valid = !std::isnan(_toFontSize(ctx->parser, value));
            } else if (styleTags[i].flag == SvgStyleFlags::FontStyle) {
                valid = !strcasecmp(value, "italic") || !strcasecmp(value, "oblique") || !strcasecmp(value, "normal");
            } else if (styleTags[i].flag == SvgStyleFlags::StopColor || styleTags[i].flag == SvgStyleFlags::FloodColor) {
                uint8_t c;
                valid = !strcasecmp(value, "currentColor") || !strcasecmp(value, "inherit") || !strcasecmp(value, "initial") || svgParseColor(value, c, c, c, nullptr);
            } else if (styleTags[i].flag == SvgStyleFlags::FontWeight) {
                valid = _toFontWeight(value) != SvgFontWeight::Invalid;
            } else if (styleTags[i].flag == SvgStyleFlags::DominantBaseline) {
                // svg 1.1 keyword set only (https://www.w3.org/TR/SVG11/text.html#DominantBaselineProperty):
                // browsers drop the css-level text-top/text-bottom (https://www.w3.org/TR/css-inline-3/#dominant-baseline-property)
                if (STR_AS(value, "text-top") || STR_AS(value, "text-bottom")) valid = false;
                else valid = _toBaseline(value) != SvgBaseline::Auto || STR_AS(value, "auto");
            } else if (styleTags[i].flag == SvgStyleFlags::BaselineShift) {
                valid = _isNumber(value) || STR_AS(value, "sub") || STR_AS(value, "super") || STR_AS(value, "baseline");
            } else if (styleTags[i].flag == SvgStyleFlags::LetterSpacing || styleTags[i].flag == SvgStyleFlags::WordSpacing) {
                char* end = nullptr;
                toFloat(value, &end);
                valid = end != value || STR_AS(value, "normal");
            } else if (!strcasecmp(value, "initial")) {
                valid = true;
            } else if (styleTags[i].flag == SvgStyleFlags::Fill || styleTags[i].flag == SvgStyleFlags::Stroke) {
                valid = _isPaint(value);
            } else if (styleTags[i].flag == SvgStyleFlags::StrokeLineCap) {
                valid = !strcasecmp(value, "butt") || _toLineCap(value) != StrokeCap::Butt;
            } else if (styleTags[i].flag == SvgStyleFlags::StrokeLineJoin) {
                valid = !strcasecmp(value, "miter") || _toLineJoin(value) != StrokeJoin::Miter;
            } else if (styleTags[i].flag == SvgStyleFlags::FillRule || styleTags[i].flag == SvgStyleFlags::ClipRule) {
                valid = !strcasecmp(value, "nonzero") || _toFillRule(value) != FillRule::NonZero;
            } else if (styleTags[i].flag == SvgStyleFlags::TextAnchor) {
                valid = STR_AS(value, "start") || STR_AS(value, "middle") || STR_AS(value, "end");
            } else if (styleTags[i].flag & (markerFlags[0] | markerFlags[1] | markerFlags[2])) {
                valid = STR_AS(value, "none") || !strncmp(value, "url", 3);
            } else if (styleTags[i].flag & (SvgStyleFlags::Opacity | SvgStyleFlags::FillOpacity | SvgStyleFlags::StrokeOpacity | SvgStyleFlags::StopOpacity | SvgStyleFlags::FloodOpacity)) {
                valid = _toOpacity(value, -1) >= 0;
            } else if (styleTags[i].flag & (SvgStyleFlags::StrokeWidth | SvgStyleFlags::StrokeDashOffset)) {
                char* end = nullptr;
                auto number = toFloat(value, &end);
                valid = end != value && (number >= 0.0f || styleTags[i].flag != SvgStyleFlags::StrokeWidth);
            }
            if (!valid) {
                if (importance) tvg::free(const_cast<char*>(value));
                return true;
            }
            if (style ? (importance || !(node->style->flagsImportance & styleTags[i].flag)) : !(node->style->flags & styleTags[i].flag)) {
                styleTags[i].tagHandler(ctx, node, value);
                node->style->flags |= styleTags[i].flag;
                if (style) node->style->inlineFlags |= styleTags[i].flag;
            }
            if (importance) {
                node->style->flagsImportance |= styleTags[i].flag;
                tvg::free(const_cast<char*>(value));
            }
            return true;
        }
    }

    return false;
}


static bool _parseStyleAttr(void* data, const char* key, const char* value)
{
    return _parseStyleAttr(data, key, value, true);
}


/* parse g node
 * https://www.w3.org/TR/SVG/struct.html#Groups
 */
static bool _attrParseGNode(void* data, const char* key, const char* value)
{
    auto ctx = (SvgParserContext*)data;
    auto node = ctx->parser->node;

    if (STR_AS(key, "style")) return xmlParseW3CAttribute(value, strlen(value), _parseStyleAttr, ctx);
    else if (STR_AS(key, "id")) _copyId(&node->id, value);
    else if (STR_AS(key, "class")) _copyId(&node->style->cssClass, value);
    else if (STR_AS(key, "filter")) _handleFilterAttr(ctx, node, value);
    else return _parseStyleAttr(ctx, key, value, false);

    return true;
}


/* parse clipPath node
 * https://www.w3.org/TR/SVG/struct.html#Groups
 */
static bool _attrParseClipPathNode(void* data, const char* key, const char* value)
{
    auto ctx = (SvgParserContext*)data;
    auto node = ctx->parser->node;
    auto clip = &node->node.clip;

    if (STR_AS(key, "style")) {
        return xmlParseW3CAttribute(value, strlen(value), _parseStyleAttr, ctx);
    } else if (STR_AS(key, "id")) {
        _copyId(&node->id, value);
    } else if (STR_AS(key, "class")) {
        _copyId(&node->style->cssClass, value);
    } else if (STR_AS(key, "clipPathUnits")) {
        if (STR_AS(value, "objectBoundingBox")) clip->userSpace = false;
    } else {
        return _parseStyleAttr(ctx, key, value, false);
    }
    return true;
}

static bool _parseBox(const char* key, const char* value, Box* box, bool (&isPercentage)[4], bool* present = nullptr)
{
    auto array = (unsigned char*)box;
    int sz = strlen(key);
    for (unsigned int i = 0; i < sizeof(boxTags) / sizeof(boxTags[0]); i++) {
        if (boxTags[i].sz - 1 == sz && !strncmp(boxTags[i].tag, key, sz)) {
            if (present) present[i] = true;
            *(float*)(array + boxTags[i].offset) = _gradientToFloat(nullptr, value, isPercentage[i]);
            return true;
        }
    }
    return false;
}

static bool _attrParseMaskNode(void* data, const char* key, const char* value)
{
    auto ctx = (SvgParserContext*)data;
    auto node = ctx->parser->node;
    auto mask = &node->node.mask;

    if (_parseBox(key, value, &mask->box, mask->isPercentage)) return true;

    if (STR_AS(key, "style")) return xmlParseW3CAttribute(value, strlen(value), _parseStyleAttr, ctx);
    else if (STR_AS(key, "id")) _copyId(&node->id, value);
    else if (STR_AS(key, "class")) _copyId(&node->style->cssClass, value);
    else if (STR_AS(key, "maskUnits")) { if (STR_AS(value, "userSpaceOnUse")) mask->userSpace = true; }
    else if (STR_AS(key, "maskContentUnits")) { if (STR_AS(value, "objectBoundingBox")) mask->maskContentUserSpace = false; }
    else return _parseStyleAttr(ctx, key, value, false);

    return true;
}


static bool _attrParseCssStyleNode(void* data, const char* key, const char* value)
{
    auto ctx = (SvgParserContext*)data;
    auto node = ctx->parser->node;

    if (STR_AS(key, "id")) _copyId(&node->id, value);
    else return _parseStyleAttr(ctx, key, value);
    return true;
}


static bool _attrParseSymbolNode(void* data, const char* key, const char* value)
{
    auto ctx = (SvgParserContext*)data;
    auto node = ctx->parser->node;
    auto symbol = node->type == SvgNodeType::Marker ? &node->node.marker.view : &node->node.symbol;

    if (STR_AS(key, "x")) symbol->x = _toFloat(ctx->parser, value, SvgParserLengthType::Horizontal, &symbol->isPercentage[0]);
    else if (STR_AS(key, "y")) symbol->y = _toFloat(ctx->parser, value, SvgParserLengthType::Vertical, &symbol->isPercentage[1]);
    else if (STR_AS(key, "viewBox")) {
        if (!svgParseNumber(&value, nullptr, &symbol->vx) || !svgParseNumber(&value, nullptr, &symbol->vy)) return false;
        if (!svgParseNumber(&value, nullptr, &symbol->vw) || !svgParseNumber(&value, nullptr, &symbol->vh) || symbol->vw < 0.0f || symbol->vh < 0.0f) return false;
        symbol->hasViewBox = true;
    } else if (STR_AS(key, "width")) {
        symbol->w = _toFloat(ctx->parser, value, SvgParserLengthType::Horizontal, &symbol->isPercentage[2]);
    } else if (STR_AS(key, "height")) {
        symbol->h = _toFloat(ctx->parser, value, SvgParserLengthType::Vertical, &symbol->isPercentage[3]);
    } else if (STR_AS(key, "preserveAspectRatio")) {
        _parseAspectRatio(&value, &symbol->align, &symbol->meetOrSlice);
    } else {
        return _attrParseGNode(data, key, value);
    }
    return true;
}

static char* _idFromHref(const char* href);

static bool _attrParseFilterNode(void* data, const char* key, const char* value)
{
    auto ctx = (SvgParserContext*)data;
    auto node = ctx->parser->node;
    auto filter = &node->node.filter;

    if (_parseBox(key, value, &filter->box, filter->isPercentage, filter->hasBox)) return true;

    if (xmlIsHref(ctx, key, filter->href)) {
        tvg::free(filter->href);
        filter->href = _idFromHref(value);
    } else if (STR_AS(key, "primitiveUnits")) {
        filter->hasPrimitiveUnits = true;
        filter->primitiveUserSpace = !STR_AS(value, "objectBoundingBox");
    } else if (STR_AS(key, "filterUnits")) {
        filter->hasUnits = true;
        filter->filterUserSpace = STR_AS(value, "userSpaceOnUse");
    } else return _attrParseGNode(data, key, value);
    return true;
}


static bool _attrParseGaussianBlurNode(void* data, const char* key, const char* value)
{
    SvgParserContext* ctx = (SvgParserContext*)data;
    SvgNode* node = ctx->parser->node;
    SvgGaussianBlurNode* gaussianBlur = &node->node.gaussianBlur;

    if (_parseBox(key, value, &gaussianBlur->box, gaussianBlur->isPercentage, gaussianBlur->hasBox)) return true;

    if (STR_AS(key, "dx") || STR_AS(key, "dy")) {
        float offset;
        if (svgParseNumber(&value, nullptr, &offset) && !*value && std::isfinite(offset)) {
            if (key[1] == 'x') gaussianBlur->dx = offset;
            else gaussianBlur->dy = offset;
        }
    } else if (STR_AS(key, "stdDeviation")) {
        svgParseGaussianBlurStdDeviation(&value, &gaussianBlur->stdDevX, &gaussianBlur->stdDevY);
    } else if (STR_AS(key, "edgeMode")) {
        if (STR_AS(value, "wrap")) gaussianBlur->edgeModeWrap = true;
    } else if (STR_AS(key, "mode")) {
        gaussianBlur->blend = _toBlendMode(value);
    } else return _attrParseGNode(data, key, value);
    return true;
}


static SvgNode* _createNode(SvgNode* parent, SvgNodeType type)
{
    SvgNode* node = tvg::calloc<SvgNode>(1, sizeof(SvgNode));

    //Default fill property
    node->style = tvg::calloc<SvgStyleProperty>(1, sizeof(SvgStyleProperty));

    //Set the default values other than 0/false: https://www.w3.org/TR/SVGTiny12/painting.html#SpecifyingPaint
    node->style->opacity = 255;
    node->style->color.a = 255;
    node->style->fill.opacity = 255;
    node->style->fill.paint.color.a = 255;
    node->style->fill.fillRule = FillRule::NonZero;
    node->style->stroke.paint.none = true;
    node->style->stroke.paint.color.a = 255;
    node->style->stroke.opacity = 255;
    node->style->stroke.width = 1;
    node->style->stroke.cap = StrokeCap::Butt;
    node->style->stroke.join = StrokeJoin::Miter;
    node->style->stroke.miterlimit = 4.0f;
    node->style->stroke.scale = 1.0;
    node->style->paintOrder = _toPaintOrder("fill stroke");
    node->style->display = true;
    node->style->fontWeight = SvgFontWeight::Normal;
    node->parent = parent;
    node->type = type;
    node->xmlSpace = SvgXmlSpace::None;

    if (parent) parent->child.push(node);
    return node;
}

static SvgNode* _createDefsNode(TVG_UNUSED SvgParserContext* ctx, TVG_UNUSED SvgNode* parent, const char* buf, unsigned bufLength, TVG_UNUSED parseAttributes func)
{
    if (ctx->def && ctx->doc->node.doc.defs) return ctx->def;
    ctx->def = ctx->doc->node.doc.defs = _createNode(nullptr, SvgNodeType::Defs);
    return ctx->def;
}

static SvgNode* _createGNode(TVG_UNUSED SvgParserContext* ctx, SvgNode* parent, const char* buf, unsigned bufLength, parseAttributes func)
{
    ctx->parser->node = _createNode(parent, SvgNodeType::G);
    func(buf, bufLength, _attrParseGNode, ctx);
    return ctx->parser->node;
}

static SvgNode* _createSvgNode(SvgParserContext* ctx, SvgNode* parent, const char* buf, unsigned bufLength, parseAttributes func)
{
    ctx->parser->node = _createNode(parent, SvgNodeType::Doc);
    auto doc = &ctx->parser->node->node.doc;

    ctx->parser->global.w = 1.0f;
    ctx->parser->global.h = 1.0f;

    doc->align = AspectRatioAlign::XMidYMid;
    doc->meetOrSlice = AspectRatioMeetOrSlice::Meet;
    doc->viewFlag = SvgViewFlag::None;
    func(buf, bufLength, _attrParseSvgNode, ctx);

    if (!(doc->viewFlag & SvgViewFlag::Viewbox)) {
        if (doc->viewFlag & SvgViewFlag::Width) {
            ctx->parser->global.w = doc->w;
        }
        if (doc->viewFlag & SvgViewFlag::Height) {
            ctx->parser->global.h = doc->h;
        }
    }
    return ctx->parser->node;
}

static SvgNode* _createMaskNode(SvgParserContext* ctx, SvgNode* parent, TVG_UNUSED const char* buf, TVG_UNUSED unsigned bufLength, parseAttributes func)
{
    ctx->parser->node = _createNode(parent, SvgNodeType::Mask);
    if (!ctx->parser->node) return nullptr;

    auto& mask = ctx->parser->node->node.mask;
    mask.maskContentUserSpace = true;
    // default region per https://www.w3.org/TR/SVG11/masking.html#MaskElement (x/y=-10%, width/height=120%)
    mask.box = {-0.1f, -0.1f, 1.2f, 1.2f};
    mask.isPercentage[0] = mask.isPercentage[1] = mask.isPercentage[2] = mask.isPercentage[3] = true;
    func(buf, bufLength, _attrParseMaskNode, ctx);

    return ctx->parser->node;
}

static SvgNode* _createClipPathNode(SvgParserContext* ctx, SvgNode* parent, const char* buf, unsigned bufLength, parseAttributes func)
{
    ctx->parser->node = _createNode(parent, SvgNodeType::ClipPath);
    if (!ctx->parser->node) return nullptr;

    ctx->parser->node->style->display = false;
    ctx->parser->node->node.clip.userSpace = true;

    func(buf, bufLength, _attrParseClipPathNode, ctx);

    return ctx->parser->node;
}

static SvgNode* _createCssStyleNode(SvgParserContext* ctx, SvgNode* parent, const char* buf, unsigned bufLength, parseAttributes func)
{
    ctx->parser->node = _createNode(parent, SvgNodeType::CssStyle);
    if (!ctx->parser->node) return nullptr;

    func(buf, bufLength, _attrParseCssStyleNode, ctx);

    return ctx->parser->node;
}

static SvgNode* _createSymbolNode(SvgParserContext* ctx, SvgNode* parent, const char* buf, unsigned bufLength, parseAttributes func)
{
    ctx->parser->node = _createNode(parent, SvgNodeType::Symbol);
    if (!ctx->parser->node) return nullptr;

    auto& symbol = ctx->parser->node->node.symbol;
    symbol.align = AspectRatioAlign::XMidYMid;
    symbol.meetOrSlice = AspectRatioMeetOrSlice::Meet;
    symbol.w = symbol.h = 1.0f;
    symbol.isPercentage[2] = symbol.isPercentage[3] = true;
    ctx->parser->node->style->overflowHidden = true;

    func(buf, bufLength, _attrParseSymbolNode, ctx);

    return ctx->parser->node;
}

static bool _attrParseMarkerNode(void* data, const char* key, const char* value)
{
    auto ctx = static_cast<SvgParserContext*>(data);
    auto& marker = ctx->parser->node->node.marker;
    if (STR_AS(key, "markerUnits")) marker.userSpace = STR_AS(value, "userSpaceOnUse");
    else if (STR_AS(key, "markerWidth")) marker.view.w = _toFloat(ctx->parser, value, SvgParserLengthType::Horizontal);
    else if (STR_AS(key, "markerHeight")) marker.view.h = _toFloat(ctx->parser, value, SvgParserLengthType::Vertical);
    else if (STR_AS(key, "refX")) marker.view.x = _toFloat(ctx->parser, value, SvgParserLengthType::Horizontal);
    else if (STR_AS(key, "refY")) marker.view.y = _toFloat(ctx->parser, value, SvgParserLengthType::Vertical);
    else if (STR_AS(key, "orient")) {
        marker.reverse = STR_AS(value, "auto-start-reverse");
        marker.autoOrient = marker.reverse || STR_AS(value, "auto");
        if (!marker.autoOrient) {
            char* unit;
            auto angle = toFloat(value, &unit);
            if (STR_AS(unit, "rad")) angle = tvg::rad2deg(angle);
            else if (STR_AS(unit, "turn")) angle *= 360.0f;
            else if (STR_AS(unit, "grad")) angle *= 0.9f;
            if (std::isfinite(angle)) marker.angle = angle;
        }
    } else if (STR_AS(key, "viewBox") || STR_AS(key, "preserveAspectRatio")) {
        return _attrParseSymbolNode(data, key, value);
    } else return _attrParseGNode(data, key, value);
    return true;
}

static SvgNode* _createMarkerNode(SvgParserContext* ctx, SvgNode* parent, const char* buf, unsigned bufLength, parseAttributes func)
{
    auto node = ctx->parser->node = _createNode(parent, SvgNodeType::Marker);
    auto& view = node->node.marker.view;
    view.w = view.h = 3.0f;
    view.align = AspectRatioAlign::XMidYMid;
    view.meetOrSlice = AspectRatioMeetOrSlice::Meet;
    node->style->overflowHidden = true;
    func(buf, bufLength, _attrParseMarkerNode, ctx);
    return node;
}

static void _filterInput(const SvgFilterNode& filter, uint32_t count, const char* value, SvgFilterNode::Result& input, bool single = false)
{
    if (STR_AS(value, "SourceGraphic")) input = {};
    else if (STR_AS(value, "SourceAlpha")) input = {nullptr, SvgFilterInput::SourceAlpha, true};
    else if (STR_AS(value, "BackgroundAlpha") || STR_AS(value, "BackgroundImage") || STR_AS(value, "FillPaint") || STR_AS(value, "StrokePaint")) {
        // The first effect with a single input falls back to its default one, the source graphic.
        if (!single || input.output != SvgFilterInput::SourceGraphic) input = {nullptr, SvgFilterInput::Unsupported};
    } else {
        for (auto i = count; i > 0; --i) {
            if (!filter.results[i - 1].name || !STR_AS(value, filter.results[i - 1].name)) continue;
            input = filter.results[i - 1];
            break;
        }
    }
}

// Only a constant color or the original one can be kept while scaling the alpha. The color factors don't matter for a black input.
static bool _colorMatrix(const float* m, bool black, SvgGaussianBlurNode& effect)
{
    if (m[15] != 0.0f || m[16] != 0.0f || m[17] != 0.0f || m[19] != 0.0f || !(m[18] >= 0.0f && m[18] <= 1.0f)) return false;
    effect.opacity = remap255(m[18]);

    constexpr float identity[] = {1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0, 0};
    if (!memcmp(m, identity, sizeof(identity))) {
        effect.type = SvgFilterEffect::Opacity;
        return true;
    }

    for (int i = 0; i < 3; ++i, m += 5) {
        if (!black && (m[0] != 0.0f || m[1] != 0.0f || m[2] != 0.0f)) return false;
        // A color depending on the alpha isn't constant, unless it always clamps to zero, as Inkscape writes it.
        if (!std::isfinite(m[4]) || m[3] > 0.0f || (m[3] < 0.0f && m[4] > 0.0f)) return false;
        effect.rgb[i] = tvg::clamp(m[4], 0.0f, 1.0f);
    }
    return true;
}

static unsigned _parseValues(const char* str, float* values, unsigned size)
{
    float value;
    unsigned count = 0;
    for (; svgParseNumber(&str, nullptr, &value); ++count) {
        if (count < size) values[count] = value;
    }
    return count;
}

static int32_t _blurInput(const SvgNode* filter, int32_t input)
{
    if (input > 0) {
        auto& effect = filter->child[input - 1]->node.gaussianBlur;
        if (effect.type == SvgFilterEffect::Blur && effect.input == SvgFilterInput::SourceGraphic) return input;
    }
    return SvgFilterInput::Unsupported;
}

static void _createTransferNode(SvgNode* parent, const char* tag, const char* buf, unsigned length)
{
    struct Transfer
    {
        float slope = 1.0f, intercept = 0.0f, table[2] = {};
        unsigned count = 0;
        char type = 'i';
    } transfer;

    xmlParseAttributes(buf, length, [](void* data, const char* key, const char* value) {
        auto& p = *static_cast<Transfer*>(data);
        if (STR_AS(key, "type")) p.type = *value;
        else if (STR_AS(key, "slope")) svgParseNumber(&value, nullptr, &p.slope);
        else if (STR_AS(key, "intercept")) svgParseNumber(&value, nullptr, &p.intercept);
        else if (STR_AS(key, "tableValues")) p.count = _parseValues(value, p.table, 2);
        return true; }, &transfer);

    if (transfer.type == 'i') return;

    if (transfer.type == 't' && transfer.count == 2) {
        transfer.intercept = transfer.table[0];
        transfer.slope = transfer.table[1] - transfer.table[0];
        transfer.type = 'l';
    }

    auto alpha = STR_AS(tag, "feFuncA");
    if (transfer.type != 'l' || transfer.intercept != 0.0f || !(alpha ? (transfer.slope >= 0.0f && transfer.slope <= 1.0f) : transfer.slope == 1.0f)) {
        parent->parent->node.filter.results.last().output = _blurInput(parent->parent, parent->node.gaussianBlur.input);
    } else if (alpha) parent->node.gaussianBlur.opacity = remap255(transfer.slope);
}

static SvgNode* _createFilterPrimitive(SvgParserContext* ctx, SvgNode* parent, const char* tag, const char* buf, unsigned length)
{
    auto& filter = parent->node.filter;
    auto node = ctx->parser->node = _createNode(parent, SvgNodeType::GaussianBlur);
    node->style->display = false;
    auto& effect = node->node.gaussianBlur;
    effect.opacity = node->style->floodColor.a = node->style->floodOpacity = 255;

    auto supported = true;
    if (STR_AS(tag, "feDropShadow")) {
        effect.type = SvgFilterEffect::DropShadow;
        effect.stdDevX = effect.stdDevY = effect.dx = effect.dy = 2.0f;
    } else if (STR_AS(tag, "feOffset")) effect.type = SvgFilterEffect::Offset;
    else if (STR_AS(tag, "feFlood")) effect.type = SvgFilterEffect::Flood;
    else if (STR_AS(tag, "feMerge")) effect.type = SvgFilterEffect::Merge;
    else if (STR_AS(tag, "feColorMatrix")) effect.type = SvgFilterEffect::Fill;
    else if (STR_AS(tag, "feComponentTransfer")) effect.type = SvgFilterEffect::Opacity;
    else if (STR_AS(tag, "feBlend") || STR_AS(tag, "feComposite")) effect.type = SvgFilterEffect::Blend;
    else if (!STR_AS(tag, "feGaussianBlur")) {
        TVGLOG("SVG", "Unsupported elements used [Elements: %s]", tag);
        supported = false;
    }

    auto last = filter.results.empty() ? SvgFilterNode::Result{} : filter.results.last();
    struct Primitive
    {
        SvgParserContext* ctx;
        SvgFilterNode& filter;
        SvgFilterNode::Result in, in2;
        char* name;
        bool single, over;  // over: the operator of a composite or a color matrix given by its values
        float matrix[20];
        unsigned count;
    } primitive{ctx, filter, last, last, nullptr, effect.type <= SvgFilterEffect::Offset, true};

    xmlParseAttributes(buf, length, [](void* data, const char* key, const char* value) {
        auto& p = *static_cast<Primitive*>(data);
        if (STR_AS(key, "result")) svgUtilReplace(&p.name, value);
        else if (STR_AS(key, "in")) _filterInput(p.filter, p.filter.results.count, value, p.in, p.single);
        else if (STR_AS(key, "in2")) _filterInput(p.filter, p.filter.results.count, value, p.in2);
        else if (STR_AS(key, "operator")) p.over = STR_AS(value, "over");
        else if (STR_AS(key, "type")) p.over = !STR_AS(value, "saturate") && !STR_AS(value, "hueRotate") && !STR_AS(value, "luminanceToAlpha");
        else if (STR_AS(key, "values")) p.count = _parseValues(value, p.matrix, 20);
        else _attrParseGaussianBlurNode(p.ctx, key, value);
        return true; }, &primitive);

    auto blend = effect.type == SvgFilterEffect::Blend;
    auto standalone = effect.type == SvgFilterEffect::Flood || effect.type == SvgFilterEffect::Merge;
    if (!standalone && primitive.in.output == SvgFilterInput::Unsupported) supported = false;
    if (blend && (!primitive.over || primitive.in2.output == SvgFilterInput::Unsupported)) supported = false;
    if (effect.type == SvgFilterEffect::Fill) {
        if (primitive.over && primitive.count != 20) effect.type = SvgFilterEffect::Opacity;
        else if (!primitive.over || !_colorMatrix(primitive.matrix, primitive.in.black, effect)) supported = false;
    }
    effect.input = primitive.in.output;
    effect.input2 = primitive.in2.output;

    SvgFilterNode::Result result = {primitive.name, supported ? int32_t(parent->child.count) : SvgFilterInput::Unsupported, primitive.in.black};
    if (!supported && effect.type == SvgFilterEffect::Fill) result.output = _blurInput(parent, effect.input);
    else if (effect.type == SvgFilterEffect::Fill) result.black = effect.rgb[0] == 0.0f && effect.rgb[1] == 0.0f && effect.rgb[2] == 0.0f;
    else if (blend) result.black &= primitive.in2.black && effect.blend == BlendMethod::Normal;
    else if (standalone || effect.type == SvgFilterEffect::DropShadow) result.black = false;
    filter.results.push(result);

    return node;
}

static void _createMergeNode(SvgParserContext* ctx, SvgNode* parent, const char* buf, unsigned length)
{
    auto& filter = parent->parent->node.filter;
    struct Input
    {
        SvgFilterNode& filter;
        SvgFilterNode::Result in;
    } input{filter, {nullptr, parent->node.gaussianBlur.input}};

    xmlParseAttributes(buf, length, [](void* data, const char* key, const char* value) {
        auto& p = *static_cast<Input*>(data);
        if (STR_AS(key, "in")) _filterInput(p.filter, p.filter.results.count - 1, value, p.in);
        return true; }, &input);

    auto node = ctx->parser->node = _createNode(parent, SvgNodeType::GaussianBlur);
    node->node.gaussianBlur.input = input.in.output;
    if (input.in.output == SvgFilterInput::Unsupported) filter.results.last().output = SvgFilterInput::Unsupported;
}

static SvgNode* _createFilterNode(SvgParserContext* ctx, SvgNode* parent, const char* buf, unsigned bufLength, parseAttributes func)
{
    ctx->parser->node = _createNode(parent, SvgNodeType::Filter);
    if (!ctx->parser->node) return nullptr;
    SvgFilterNode& filter = ctx->parser->node->node.filter;

    ctx->parser->node->style->display = false;
    filter.box = {-0.1f, -0.1f, 1.2f, 1.2f};
    filter.isPercentage[0] = filter.isPercentage[1] = filter.isPercentage[2] = filter.isPercentage[3] = true;
    filter.primitiveUserSpace = true;

    func(buf, bufLength, _attrParseFilterNode, ctx);

    return ctx->parser->node;
}

static bool _attrParsePatternNode(void* data, const char* key, const char* value)
{
    auto ctx = (SvgParserContext*)data;
    auto node = ctx->parser->node;
    auto pattern = &node->node.pattern;

    if (_parseBox(key, value, &pattern->box, pattern->isPercentage, pattern->hasBox)) return true;

    if (xmlIsHref(ctx, key, pattern->href)) {
        tvg::free(pattern->href);
        pattern->href = _idFromHref(value);
    } else if (STR_AS(key, "preserveAspectRatio")) {
        pattern->hasAspectRatio = true;
        _parseAspectRatio(&value, &pattern->align, &pattern->meetOrSlice);
    } else if (STR_AS(key, "patternUnits")) {
        pattern->hasUnits = true;
        if (STR_AS(value, "userSpaceOnUse")) pattern->patternUserSpace = true;
    } else if (STR_AS(key, "patternContentUnits")) {
        pattern->hasContentUnits = true;
        if (STR_AS(value, "objectBoundingBox")) pattern->contentUserSpace = false;
    } else if (STR_AS(key, "viewBox")) {
        if (!svgParseNumber(&value, nullptr, &pattern->vbox.x) || !svgParseNumber(&value, nullptr, &pattern->vbox.y)) return false;
        if (!svgParseNumber(&value, nullptr, &pattern->vbox.w) || !svgParseNumber(&value, nullptr, &pattern->vbox.h)) return false;
        if (pattern->vbox.w >= 0.0f && pattern->vbox.h >= 0.0f) pattern->hasViewBox = true;
    } else if (STR_AS(key, "patternTransform")) {
        svgParseTransform(value, pattern->transform);
    } else return _attrParseGNode(data, key, value);
    return true;
}

static SvgNode* _createPatternNode(SvgParserContext* ctx, SvgNode* parent, const char* buf, unsigned bufLength, parseAttributes func)
{
    ctx->parser->node = _createNode(parent, SvgNodeType::Pattern);
    if (!ctx->parser->node) return nullptr;
    SvgPatternNode& pattern = ctx->parser->node->node.pattern;

    ctx->parser->node->style->display = false;
    pattern.align = AspectRatioAlign::XMidYMid;
    pattern.meetOrSlice = AspectRatioMeetOrSlice::Meet;
    pattern.patternUserSpace = false;
    pattern.contentUserSpace = true;

    func(buf, bufLength, _attrParsePatternNode, ctx);

    return ctx->parser->node;
}

static bool _attrParsePathNode(void* data, const char* key, const char* value)
{
    auto ctx = (SvgParserContext*)data;
    auto node = ctx->parser->node;
    auto path = &node->node.path;

    if (STR_AS(key, "d")) _copyId(&path->path, value);  // Temporary: need to copy
    else if (STR_AS(key, "style")) return xmlParseW3CAttribute(value, strlen(value), _parseStyleAttr, ctx);
    else if (STR_AS(key, "filter")) _handleFilterAttr(ctx, node, value);
    else if (STR_AS(key, "id")) _copyId(&node->id, value);
    else if (STR_AS(key, "class")) _copyId(&node->style->cssClass, value);
    else return _parseStyleAttr(ctx, key, value, false);
    return true;
}

static SvgNode* _createPathNode(SvgParserContext* ctx, SvgNode* parent, const char* buf, unsigned bufLength, parseAttributes func)
{
    ctx->parser->node = _createNode(parent, SvgNodeType::Path);

    if (!ctx->parser->node) return nullptr;

    func(buf, bufLength, _attrParsePathNode, ctx);

    return ctx->parser->node;
}


static constexpr struct
{
    const char* tag;
    SvgParserLengthType type;
    int sz;
    size_t offset;
} circleTags[] = {
    {"cx", SvgParserLengthType::Horizontal, sizeof("cx"), offsetof(SvgCircleNode, cx)},
    {"cy", SvgParserLengthType::Vertical, sizeof("cy"), offsetof(SvgCircleNode, cy)},
    {"r", SvgParserLengthType::Diagonal, sizeof("r"), offsetof(SvgCircleNode, r)}
};


/* parse the attributes for a circle element.
 * https://www.w3.org/TR/SVG/shapes.html#CircleElement
 */
static bool _attrParseCircleNode(void* data, const char* key, const char* value)
{
    auto ctx = (SvgParserContext*)data;
    auto node = ctx->parser->node;
    auto circle = &node->node.circle;
    unsigned char* array;
    int sz = strlen(key);

    array = (unsigned char*)circle;
    for (unsigned int i = 0; i < sizeof(circleTags) / sizeof(circleTags[0]); i++) {
        if (circleTags[i].sz - 1 == sz && !strncmp(circleTags[i].tag, key, sz)) {
            *((float*)(array + circleTags[i].offset)) = _toFloat(ctx->parser, value, circleTags[i].type, &circle->isPercentage[i]);
            return true;
        }
    }

    if (STR_AS(key, "style")) return xmlParseW3CAttribute(value, strlen(value), _parseStyleAttr, ctx);
    else if (STR_AS(key, "filter")) _handleFilterAttr(ctx, node, value);
    else if (STR_AS(key, "id")) _copyId(&node->id, value);
    else if (STR_AS(key, "class")) _copyId(&node->style->cssClass, value);
    else return _parseStyleAttr(ctx, key, value, false);
    return true;
}

static SvgNode* _createCircleNode(SvgParserContext* ctx, SvgNode* parent, const char* buf, unsigned bufLength, parseAttributes func)
{
    ctx->parser->node = _createNode(parent, SvgNodeType::Circle);

    if (!ctx->parser->node) return nullptr;

    func(buf, bufLength, _attrParseCircleNode, ctx);
    return ctx->parser->node;
}


static constexpr struct
{
    const char* tag;
    SvgParserLengthType type;
    int sz;
    size_t offset;
} ellipseTags[] = {
    {"cx", SvgParserLengthType::Horizontal, sizeof("cx"), offsetof(SvgEllipseNode, cx)},
    {"cy", SvgParserLengthType::Vertical, sizeof("cy"), offsetof(SvgEllipseNode, cy)},
    {"rx", SvgParserLengthType::Horizontal, sizeof("rx"), offsetof(SvgEllipseNode, rx)},
    {"ry", SvgParserLengthType::Vertical, sizeof("ry"), offsetof(SvgEllipseNode, ry)}
};


/* parse the attributes for an ellipse element.
 * https://www.w3.org/TR/SVG/shapes.html#EllipseElement
 */
static bool _attrParseEllipseNode(void* data, const char* key, const char* value)
{
    SvgParserContext* ctx = (SvgParserContext*)data;
    SvgNode* node = ctx->parser->node;
    SvgEllipseNode* ellipse = &(node->node.ellipse);
    unsigned char* array;
    int sz = strlen(key);

    array = (unsigned char*)ellipse;
    for (unsigned int i = 0; i < sizeof(ellipseTags) / sizeof(ellipseTags[0]); i++) {
        if (ellipseTags[i].sz - 1 == sz && !strncmp(ellipseTags[i].tag, key, sz)) {
            *((float*)(array + ellipseTags[i].offset)) = _toFloat(ctx->parser, value, ellipseTags[i].type, &ellipse->isPercentage[i]);
            return true;
        }
    }

    if (STR_AS(key, "id")) _copyId(&node->id, value);
    else if (STR_AS(key, "class")) _copyId(&node->style->cssClass, value);
    else if (STR_AS(key, "style")) return xmlParseW3CAttribute(value, strlen(value), _parseStyleAttr, ctx);
    else if (STR_AS(key, "filter")) _handleFilterAttr(ctx, node, value);
    else return _parseStyleAttr(ctx, key, value, false);
    return true;
}

static SvgNode* _createEllipseNode(SvgParserContext* ctx, SvgNode* parent, const char* buf, unsigned bufLength, parseAttributes func)
{
    ctx->parser->node = _createNode(parent, SvgNodeType::Ellipse);

    if (!ctx->parser->node) return nullptr;

    // Unspecified radii default to 'auto(-1)'; resolved when building the path.
    ctx->parser->node->node.ellipse.rx = ctx->parser->node->node.ellipse.ry = -1.0f;

    func(buf, bufLength, _attrParseEllipseNode, ctx);
    return ctx->parser->node;
}


static bool _attrParsePolygonPoints(const char* str, SvgPolygonNode* polygon)
{
    float num_x, num_y;
    while (svgParseNumber(&str, nullptr, &num_x) && svgParseNumber(&str, nullptr, &num_y)) {
        polygon->pts.push(num_x);
        polygon->pts.push(num_y);
    }
    return true;
}


/* parse the attributes for a polygon element.
 * https://www.w3.org/TR/SVG/shapes.html#PolylineElement
 */
static bool _attrParsePolygonNode(void* data, const char* key, const char* value)
{
    auto ctx = (SvgParserContext*)data;
    auto node = ctx->parser->node;
    SvgPolygonNode* polygon = nullptr;

    if (node->type == SvgNodeType::Polygon) polygon = &node->node.polygon;
    else polygon = &node->node.polyline;

    if (STR_AS(key, "points")) return _attrParsePolygonPoints(value, polygon);
    else if (STR_AS(key, "style")) return xmlParseW3CAttribute(value, strlen(value), _parseStyleAttr, ctx);
    else if (STR_AS(key, "filter")) _handleFilterAttr(ctx, node, value);
    else if (STR_AS(key, "id")) _copyId(&node->id, value);
    else if (STR_AS(key, "class")) _copyId(&node->style->cssClass, value);
    else return _parseStyleAttr(ctx, key, value, false);
    return true;
}

static SvgNode* _createPolygonNode(SvgParserContext* ctx, SvgNode* parent, const char* buf, unsigned bufLength, parseAttributes func)
{
    ctx->parser->node = _createNode(parent, SvgNodeType::Polygon);

    if (!ctx->parser->node) return nullptr;

    func(buf, bufLength, _attrParsePolygonNode, ctx);
    return ctx->parser->node;
}

static SvgNode* _createPolylineNode(SvgParserContext* ctx, SvgNode* parent, const char* buf, unsigned bufLength, parseAttributes func)
{
    ctx->parser->node = _createNode(parent, SvgNodeType::Polyline);

    if (!ctx->parser->node) return nullptr;

    func(buf, bufLength, _attrParsePolygonNode, ctx);
    return ctx->parser->node;
}

static constexpr struct
{
    const char* tag;
    SvgParserLengthType type;
    int sz;
    size_t offset;
} rectTags[] = {
    {"x", SvgParserLengthType::Horizontal, sizeof("x"), offsetof(SvgRectNode, x)},
    {"y", SvgParserLengthType::Vertical, sizeof("y"), offsetof(SvgRectNode, y)},
    {"width", SvgParserLengthType::Horizontal, sizeof("width"), offsetof(SvgRectNode, w)},
    {"height", SvgParserLengthType::Vertical, sizeof("height"), offsetof(SvgRectNode, h)},
    {"rx", SvgParserLengthType::Horizontal, sizeof("rx"), offsetof(SvgRectNode, rx)},
    {"ry", SvgParserLengthType::Vertical, sizeof("ry"), offsetof(SvgRectNode, ry)}
};


/* parse the attributes for a rect element.
 * https://www.w3.org/TR/SVG/shapes.html#RectElement
 */
static bool _attrParseRectNode(void* data, const char* key, const char* value)
{
    auto ctx = (SvgParserContext*)data;
    auto node = ctx->parser->node;
    auto rect = &node->node.rect;
    unsigned char* array;
    bool ret = true;
    int sz = strlen(key);

    array = (unsigned char*)rect;
    for (unsigned int i = 0; i < sizeof(rectTags) / sizeof(rectTags[0]); i++) {
        if (rectTags[i].sz - 1 == sz && !strncmp(rectTags[i].tag, key, sz)) {
            auto length = _toFloat(ctx->parser, value, rectTags[i].type, &rect->isPercentage[i]);
            if (STR_AS(key, "rx") || STR_AS(key, "ry")) {
                if (length < 0 || STR_AS(value, "auto")) return ret;
                if (STR_AS(key, "rx")) rect->hasRx = true;
                else rect->hasRy = true;
            }
            *((float*)(array + rectTags[i].offset)) = length;
            return ret;
        }
    }

    if (STR_AS(key, "id")) _copyId(&node->id, value);
    else if (STR_AS(key, "class")) _copyId(&node->style->cssClass, value);
    else if (STR_AS(key, "style")) ret = xmlParseW3CAttribute(value, strlen(value), _parseStyleAttr, ctx);
    else if (STR_AS(key, "filter")) _handleFilterAttr(ctx, node, value);
    else ret = _parseStyleAttr(ctx, key, value, false);

    return ret;
}

static SvgNode* _createRectNode(SvgParserContext* ctx, SvgNode* parent, const char* buf, unsigned bufLength, parseAttributes func)
{
    ctx->parser->node = _createNode(parent, SvgNodeType::Rect);

    if (!ctx->parser->node) return nullptr;

    func(buf, bufLength, _attrParseRectNode, ctx);
    return ctx->parser->node;
}


static constexpr struct
{
    const char* tag;
    SvgParserLengthType type;
    int sz;
    size_t offset;
} lineTags[] = {
    {"x1", SvgParserLengthType::Horizontal, sizeof("x1"), offsetof(SvgLineNode, x1)},
    {"y1", SvgParserLengthType::Vertical, sizeof("y1"), offsetof(SvgLineNode, y1)},
    {"x2", SvgParserLengthType::Horizontal, sizeof("x2"), offsetof(SvgLineNode, x2)},
    {"y2", SvgParserLengthType::Vertical, sizeof("y2"), offsetof(SvgLineNode, y2)}
};


/* parse the attributes for a line element.
 * https://www.w3.org/TR/SVG/shapes.html#LineElement
 */
static bool _attrParseLineNode(void* data, const char* key, const char* value)
{
    auto ctx = (SvgParserContext*)data;
    auto node = ctx->parser->node;
    auto line = &node->node.line;
    unsigned char* array;
    int sz = strlen(key);

    array = (unsigned char*)line;
    for (unsigned int i = 0; i < sizeof(lineTags) / sizeof(lineTags[0]); i++) {
        if (lineTags[i].sz - 1 == sz && !strncmp(lineTags[i].tag, key, sz)) {
            *((float*)(array + lineTags[i].offset)) = _toFloat(ctx->parser, value, lineTags[i].type, &line->isPercentage[i]);
            return true;
        }
    }

    if (STR_AS(key, "id")) _copyId(&node->id, value);
    else if (STR_AS(key, "class")) _copyId(&node->style->cssClass, value);
    else if (STR_AS(key, "style")) return xmlParseW3CAttribute(value, strlen(value), _parseStyleAttr, ctx);
    else if (STR_AS(key, "filter")) _handleFilterAttr(ctx, node, value);
    else return _parseStyleAttr(ctx, key, value, false);

    return true;
}

static SvgNode* _createLineNode(SvgParserContext* ctx, SvgNode* parent, const char* buf, unsigned bufLength, parseAttributes func)
{
    ctx->parser->node = _createNode(parent, SvgNodeType::Line);

    if (!ctx->parser->node) return nullptr;

    func(buf, bufLength, _attrParseLineNode, ctx);
    return ctx->parser->node;
}


static char* _idFromHref(const char* href)
{
    href = svgUtilSkipWhiteSpace(href, nullptr);
    if ((*href) == '#') return svgDecodeUrl(duplicate(href + 1));
    return duplicate(href);
}


static constexpr struct
{
    const char* tag;
    SvgParserLengthType type;
    int sz;
    size_t offset;
} imageTags[] = {
    {"x", SvgParserLengthType::Horizontal, sizeof("x"), offsetof(SvgRectNode, x)},
    {"y", SvgParserLengthType::Vertical, sizeof("y"), offsetof(SvgRectNode, y)},
    {"width", SvgParserLengthType::Horizontal, sizeof("width"), offsetof(SvgRectNode, w)},
    {"height", SvgParserLengthType::Vertical, sizeof("height"), offsetof(SvgRectNode, h)},
};


/* parse the attributes for a image element.
 * https://www.w3.org/TR/SVG/embedded.html#ImageElement
 */
static bool _attrParseImageNode(void* data, const char* key, const char* value)
{
    SvgParserContext* ctx = (SvgParserContext*)data;
    SvgNode* node = ctx->parser->node;
    SvgImageNode* image = &(node->node.image);
    unsigned char* array;
    int sz = strlen(key);

    array = (unsigned char*)image;
    for (unsigned int i = 0; i < sizeof(imageTags) / sizeof(imageTags[0]); i++) {
        if (imageTags[i].sz - 1 == sz && !strncmp(imageTags[i].tag, key, sz)) {
            if (STR_AS(key, "width")) image->hasWidth = !STR_AS(value, "auto");
            if (STR_AS(key, "height")) image->hasHeight = !STR_AS(value, "auto");
            *((float*)(array + imageTags[i].offset)) = _toFloat(ctx->parser, value, imageTags[i].type, &image->isPercentage[i]);
            return true;
        }
    }

    if (STR_AS(key, "preserveAspectRatio")) {
        _parseAspectRatio(&value, &image->align, &image->meetOrSlice);
    } else if (xmlIsHref(ctx, key, image->href)) {
        if (value) tvg::free(image->href);
        image->href = _idFromHref(value);
    } else if (STR_AS(key, "id")) _copyId(&node->id, value);
    else if (STR_AS(key, "class")) _copyId(&node->style->cssClass, value);
    else if (STR_AS(key, "style")) return xmlParseW3CAttribute(value, strlen(value), _parseStyleAttr, ctx);
    else if (STR_AS(key, "filter")) _handleFilterAttr(ctx, node, value);
    else return _parseStyleAttr(ctx, key, value, false);

    return true;
}

static SvgNode* _createImageNode(SvgParserContext* ctx, SvgNode* parent, const char* buf, unsigned bufLength, parseAttributes func)
{
    ctx->parser->node = _createNode(parent, SvgNodeType::Image);

    if (!ctx->parser->node) return nullptr;

    ctx->parser->node->node.image.align = AspectRatioAlign::XMidYMid;
    func(buf, bufLength, _attrParseImageNode, ctx);
    return ctx->parser->node;
}


static bool _attrParseFontFace(void* data, const char* key, const char* value)
{
    if (!key || !value) return false;

    key = svgUtilSkipWhiteSpace(key, nullptr);
    value = svgUtilSkipWhiteSpace(value, nullptr);

    auto ctx = (SvgParserContext*)data;
    auto& font = ctx->fonts.last();

    if (STR_AS(key, "font-family")) {
        tvg::free(font.name);
        font.name = tvg::malloc<char>(strlen(value) + 1);
        if (!svgParseFontFamily(value, font.name)) {
            tvg::free(font.name);
            font.name = nullptr;
        }
    } else if (STR_AS(key, "src")) {
        for (auto p = value; *p; ++p) {
            const char* src;
            auto len = _srcFromUrl(p, src);
            if (len < 5 || strncasecmp(src, "data:", 5)) continue;
            tvg::free(font.src);
            font.src = duplicate(src, len);
            break;
        }
    } else if (STR_AS(key, "font-weight")) {
        auto weight = _toFontWeight(value);
        font.weight = weight > SvgFontWeight::Invalid ? weight : SvgFontWeight::Normal;
    } else if (STR_AS(key, "font-style")) {
        font.italic = !strcasecmp(value, "italic") || !strcasecmp(value, "oblique");
    }

    return true;
}

static void _createFontFace(SvgParserContext* ctx, const char* buf, unsigned bufLength, parseAttributes func)
{
    ctx->fonts.push(FontFace());
    func(buf, bufLength, _attrParseFontFace, ctx);
}


static SvgNode* _getDefsNode(SvgNode* node)
{
    if (!node) return nullptr;

    while (node->parent) {
        node = node->parent;
    }

    if (node->type == SvgNodeType::Doc) return node->node.doc.defs;
    if (node->type == SvgNodeType::Defs) return node;

    return nullptr;
}


static SvgNode* _findNodeById(SvgNode *node, const char* id)
{
    if (!node) return nullptr;

    if (node->id && STR_AS(node->id, id)) return node;

    if (node->child.count > 0) {
        for (auto& p : node->child) {
            if (auto result = _findNodeById(p, id)) return result;
        }
    }
    return nullptr;
}

static SvgNode* _findParentById(SvgNode* node, char* id)
{
    SvgNode *parent = node->parent;
    while (parent) {
        if (parent->id && STR_AS(parent->id, id)) {
            return parent;
        }
        parent = parent->parent;
    }
    return nullptr;
}


static bool _checkPostponed(SvgNode* node, SvgNode* cloneNode, int depth)
{
    if (node == cloneNode) return true;

    if (depth == 512) {
        TVGERR("SVG", "Infinite recursive call - stopped after %d calls! Svg file may be incorrectly formatted.", depth);
        return false;
    }

    for (auto& p : node->child) {
        if (_checkPostponed(p, cloneNode, depth + 1)) return true;
    }

    return false;
}


static constexpr struct
{
    const char* tag;
    SvgParserLengthType type;
    int sz;
    size_t offset;
} useTags[] = {
    {"x", SvgParserLengthType::Horizontal, sizeof("x"), offsetof(SvgUseNode, x)},
    {"y", SvgParserLengthType::Vertical, sizeof("y"), offsetof(SvgUseNode, y)},
    {"width", SvgParserLengthType::Horizontal, sizeof("width"), offsetof(SvgUseNode, w)},
    {"height", SvgParserLengthType::Vertical, sizeof("height"), offsetof(SvgUseNode, h)}
};


static bool _attrParseUseNode(void* data, const char* key, const char* value)
{
    SvgParserContext* ctx = (SvgParserContext*)data;
    auto node = ctx->parser->node;

    SvgUseNode* use = &(node->node.use);
    int sz = strlen(key);
    unsigned char* array = (unsigned char*)use;
    for (unsigned int i = 0; i < sizeof(useTags) / sizeof(useTags[0]); i++) {
        if (useTags[i].sz - 1 == sz && !strncmp(useTags[i].tag, key, sz)) {
            *((float*)(array + useTags[i].offset)) = _toFloat(ctx->parser, value, useTags[i].type, &use->isPercentage[i]);

            if (useTags[i].offset == offsetof(SvgUseNode, w)) use->isWidthSet = true;
            else if (useTags[i].offset == offsetof(SvgUseNode, h)) use->isHeightSet = true;

            return true;
        }
    }

    auto pair = ctx->cloneNodes.tail;
    if (pair && pair->node != node) pair = nullptr;
    if (xmlIsHref(ctx, key, pair ? pair->id : nullptr)) {
        if (pair) {
            tvg::free(pair->id);
            pair->id = _idFromHref(value);
        } else {
            ctx->cloneNodes.back(new (tvg::malloc<SvgNodeIdPair>(sizeof(SvgNodeIdPair))) SvgNodeIdPair(node, _idFromHref(value)));
        }
    } else {
        return _attrParseGNode(data, key, value);
    }
    return true;
}

static SvgNode* _createUseNode(SvgParserContext* ctx, SvgNode* parent, const char* buf, unsigned bufLength, parseAttributes func)
{
    ctx->parser->node = _createNode(parent, SvgNodeType::Use);

    if (!ctx->parser->node) return nullptr;

    func(buf, bufLength, _attrParseUseNode, ctx);
    return ctx->parser->node;
}


static constexpr struct
{
    const char* tag;
    SvgParserLengthType type;
    int sz;
    size_t offset;
} textTags[] = {
    {"x", SvgParserLengthType::Horizontal, sizeof("x"), offsetof(SvgTextNode, x)},
    {"y", SvgParserLengthType::Vertical, sizeof("y"), offsetof(SvgTextNode, y)},
    {"dx", SvgParserLengthType::Horizontal, sizeof("dx"), offsetof(SvgTextNode, dx)},
    {"dy", SvgParserLengthType::Vertical, sizeof("dy"), offsetof(SvgTextNode, dy)},
    {"textLength", SvgParserLengthType::Horizontal, sizeof("textLength"), offsetof(SvgTextNode, textLength)}};

static bool _attrPrescanTextFontSize(void* data, const char* key, const char* value)
{
    if (STR_AS(key, "style")) {
        return xmlParseW3CAttribute(value, strlen(value), [](void* data, const char* key, const char* value) { return !(STR_AS(key, "font-size") || STR_AS(key, "font")) || _parseStyleAttr(data, key, value, true); }, data);
    }
    if (STR_AS(key, "font-size")) return _parseStyleAttr(data, key, value, false);
    return true;
}

static bool _attrParseTextNode(void* data, const char* key, const char* value)
{
    auto ctx = (SvgParserContext*)data;
    auto node = ctx->parser->node;
    auto text = &node->node.text;

    unsigned char* array;
    int sz = strlen(key);

    array = (unsigned char*)text;
    for (unsigned int i = 0; i < sizeof(textTags) / sizeof(textTags[0]); i++) {
        if (textTags[i].sz - 1 == sz && !strncmp(textTags[i].tag, key, sz)) {
            *((float*)(array + textTags[i].offset)) = _toFloat(ctx->parser, value, textTags[i].type, &text->isPercentage[i]);
            if (i < 4) {
                auto p = svgUtilSkipWhiteSpace(value, nullptr);
                for (uint32_t j = 0; *p; ++j) {
                    p += strcspn(p, " ,\t\r\n");
                    if (!*p) break;
                    p = svgUtilSkipWhiteSpace(svgSkipWhiteSpaceAndComma(p), nullptr);
                    if (!*p || *p == ',') break;
                    if (j == text->positions.count) text->positions.push({{FLT_MAX, FLT_MAX, 0, 0}, {}});
                    auto& pos = text->positions[j];
                    pos.values[i] = _toFloat(ctx->parser, p, textTags[i].type, &pos.isPercentage[i]);
                }
            }
            return true;
        }
    }

    if (STR_AS(key, "style")) return xmlParseW3CAttribute(value, strlen(value), _parseStyleAttr, ctx);
    else if (STR_AS(key, "filter")) _handleFilterAttr(ctx, node, value);
    else if (STR_AS(key, "id")) _copyId(&node->id, value);
    else if (STR_AS(key, "class")) _copyId(&node->style->cssClass, value);
    else if (STR_AS(key, "lengthAdjust")) text->spacingAndGlyphs = STR_AS(value, "spacingAndGlyphs");
    else return _parseStyleAttr(ctx, key, value, false);

    return true;
}

static SvgNode* _createTextNode(SvgParserContext* ctx, SvgNode* parent, const char* buf, unsigned bufLength, parseAttributes func)
{
    ctx->parser->node = _createNode(parent, SvgNodeType::Text);
    if (!ctx->parser->node) return nullptr;

    func(buf, bufLength, _attrPrescanTextFontSize, ctx);
    func(buf, bufLength, _attrParseTextNode, ctx);

    return ctx->parser->node;
}

static SvgNode* _createTspanNode(SvgParserContext* ctx, SvgNode* parent, const char* buf, unsigned bufLength, parseAttributes func)
{
    ctx->parser->node = _createNode(parent, SvgNodeType::Tspan);
    if (!ctx->parser->node) return nullptr;

    ctx->parser->node->node.text.x = FLT_MAX;
    ctx->parser->node->node.text.y = FLT_MAX;

    func(buf, bufLength, _attrPrescanTextFontSize, ctx);
    func(buf, bufLength, _attrParseTextNode, ctx);

    return ctx->parser->node;
}

static constexpr struct
{
    const char* tag;
    int sz;
    FactoryMethod tagHandler;
} graphicsTags[] = {
    {"use", sizeof("use"), _createUseNode},
    {"circle", sizeof("circle"), _createCircleNode},
    {"ellipse", sizeof("ellipse"), _createEllipseNode},
    {"path", sizeof("path"), _createPathNode},
    {"polygon", sizeof("polygon"), _createPolygonNode},
    {"rect", sizeof("rect"), _createRectNode},
    {"polyline", sizeof("polyline"), _createPolylineNode},
    {"line", sizeof("line"), _createLineNode},
    {"image", sizeof("image"), _createImageNode},
    {"text", sizeof("text"), _createTextNode}};

static constexpr struct
{
    const char* tag;
    int sz;
    FactoryMethod tagHandler;
} groupTags[] = {
    {"defs", sizeof("defs"), _createDefsNode},
    {"g", sizeof("g"), _createGNode},
    {"a", sizeof("a"), _createGNode},
    {"switch", sizeof("switch"), _createGNode},
    {"svg", sizeof("svg"), _createSvgNode},
    {"mask", sizeof("mask"), _createMaskNode},
    {"clipPath", sizeof("clipPath"), _createClipPathNode},
    {"style", sizeof("style"), _createCssStyleNode},
    {"marker", sizeof("marker"), _createMarkerNode},
    {"symbol", sizeof("symbol"), _createSymbolNode},
    {"filter", sizeof("filter"), _createFilterNode},
    {"pattern", sizeof("pattern"), _createPatternNode}};

#define FIND_FACTORY(Short_Name, Tags_Array)                                           \
    static FactoryMethod                                                               \
        _find##Short_Name##Factory(const char* name)                                   \
    {                                                                                  \
        unsigned int i;                                                                \
        int sz = strlen(name);                                                         \
                                                                                       \
        for (i = 0; i < sizeof(Tags_Array) / sizeof(Tags_Array[0]); i++) {             \
            if (Tags_Array[i].sz - 1 == sz && !strncmp(Tags_Array[i].tag, name, sz)) { \
                return Tags_Array[i].tagHandler;                                       \
            }                                                                          \
        }                                                                              \
        return nullptr;                                                                \
    }

FIND_FACTORY(Group, groupTags)
FIND_FACTORY(Graphics, graphicsTags)


FillSpread _parseSpreadValue(const char* value)
{
    auto spread = FillSpread::Pad;

    if (STR_AS(value, "reflect")) {
        spread = FillSpread::Reflect;
    } else if (STR_AS(value, "repeat")) {
        spread = FillSpread::Repeat;
    }

    return spread;
}

static void _handleRadialCxAttr(SvgParserContext* ctx, SvgRadialGradient* radial, const char* value)
{
    radial->cx = _gradientToFloat(ctx->parser, value, radial->isCxPercentage);
    if (!ctx->parser->gradient.parsedFx) {
        radial->fx = radial->cx;
        radial->isFxPercentage = radial->isCxPercentage;
    }
}

static void _handleRadialCyAttr(SvgParserContext* ctx, SvgRadialGradient* radial, const char* value)
{
    radial->cy = _gradientToFloat(ctx->parser, value, radial->isCyPercentage);
    if (!ctx->parser->gradient.parsedFy) {
        radial->fy = radial->cy;
        radial->isFyPercentage = radial->isCyPercentage;
    }
}

static void _handleRadialFxAttr(SvgParserContext* ctx, SvgRadialGradient* radial, const char* value)
{
    radial->fx = _gradientToFloat(ctx->parser, value, radial->isFxPercentage);
    ctx->parser->gradient.parsedFx = true;
}

static void _handleRadialFyAttr(SvgParserContext* ctx, SvgRadialGradient* radial, const char* value)
{
    radial->fy = _gradientToFloat(ctx->parser, value, radial->isFyPercentage);
    ctx->parser->gradient.parsedFy = true;
}

static void _handleRadialFrAttr(SvgParserContext* ctx, SvgRadialGradient* radial, const char* value)
{
    radial->fr = _gradientToFloat(ctx->parser, value, radial->isFrPercentage);
}

static void _handleRadialRAttr(SvgParserContext* ctx, SvgRadialGradient* radial, const char* value)
{
    radial->r = _gradientToFloat(ctx->parser, value, radial->isRPercentage);
}

static void _recalcRadialCxAttr(SvgParserContext* ctx, SvgRadialGradient* radial, bool userSpace)
{
    if (userSpace && !radial->isCxPercentage) radial->cx = radial->cx / ctx->parser->global.w;
}

static void _recalcRadialCyAttr(SvgParserContext* ctx, SvgRadialGradient* radial, bool userSpace)
{
    if (userSpace && !radial->isCyPercentage) radial->cy = radial->cy / ctx->parser->global.h;
}

static void _recalcRadialFxAttr(SvgParserContext* ctx, SvgRadialGradient* radial, bool userSpace)
{
    if (userSpace && !radial->isFxPercentage) radial->fx = radial->fx / ctx->parser->global.w;
}

static void _recalcRadialFyAttr(SvgParserContext* ctx, SvgRadialGradient* radial, bool userSpace)
{
    if (userSpace && !radial->isFyPercentage) radial->fy = radial->fy / ctx->parser->global.h;
}

static void _recalcRadialFrAttr(SvgParserContext* ctx, SvgRadialGradient* radial, bool userSpace)
{
    // scaling factor based on the Units paragraph from : https://www.w3.org/TR/2015/WD-SVG2-20150915/coords.html
    if (userSpace && !radial->isFrPercentage) radial->fr = radial->fr / (sqrtf(powf(ctx->parser->global.h, 2) + powf(ctx->parser->global.w, 2)) / sqrtf(2.0));
}

static void _recalcRadialRAttr(SvgParserContext* ctx, SvgRadialGradient* radial, bool userSpace)
{
    // scaling factor based on the Units paragraph from : https://www.w3.org/TR/2015/WD-SVG2-20150915/coords.html
    if (userSpace && !radial->isRPercentage) radial->r = radial->r / (sqrtf(powf(ctx->parser->global.h, 2) + powf(ctx->parser->global.w, 2)) / sqrtf(2.0));
}

static void _recalcInheritedRadialCxAttr(SvgParserContext* ctx, SvgRadialGradient* radial, bool userSpace)
{
    if (!radial->isCxPercentage) {
        if (userSpace) radial->cx /= ctx->parser->global.w;
        else radial->cx *= ctx->parser->global.w;
    }
}

static void _recalcInheritedRadialCyAttr(SvgParserContext* ctx, SvgRadialGradient* radial, bool userSpace)
{
    if (!radial->isCyPercentage) {
        if (userSpace) radial->cy /= ctx->parser->global.h;
        else radial->cy *= ctx->parser->global.h;
    }
}

static void _recalcInheritedRadialFxAttr(SvgParserContext* ctx, SvgRadialGradient* radial, bool userSpace)
{
    if (!radial->isFxPercentage) {
        if (userSpace) radial->fx /= ctx->parser->global.w;
        else radial->fx *= ctx->parser->global.w;
    }
}

static void _recalcInheritedRadialFyAttr(SvgParserContext* ctx, SvgRadialGradient* radial, bool userSpace)
{
    if (!radial->isFyPercentage) {
        if (userSpace) radial->fy /= ctx->parser->global.h;
        else radial->fy *= ctx->parser->global.h;
    }
}

static void _recalcInheritedRadialFrAttr(SvgParserContext* ctx, SvgRadialGradient* radial, bool userSpace)
{
    if (!radial->isFrPercentage) {
        if (userSpace) radial->fr /= sqrtf(powf(ctx->parser->global.h, 2) + powf(ctx->parser->global.w, 2)) / sqrtf(2.0);
        else radial->fr *= sqrtf(powf(ctx->parser->global.h, 2) + powf(ctx->parser->global.w, 2)) / sqrtf(2.0);
    }
}

static void _recalcInheritedRadialRAttr(SvgParserContext* ctx, SvgRadialGradient* radial, bool userSpace)
{
    if (!radial->isRPercentage) {
        if (userSpace) radial->r /= sqrtf(powf(ctx->parser->global.h, 2) + powf(ctx->parser->global.w, 2)) / sqrtf(2.0);
        else radial->r *= sqrtf(powf(ctx->parser->global.h, 2) + powf(ctx->parser->global.w, 2)) / sqrtf(2.0);
    }
}


static void _inheritRadialCxAttr(SvgStyleGradient* to, SvgStyleGradient* from)
{
    to->radial.cx = from->radial.cx;
    to->radial.isCxPercentage = from->radial.isCxPercentage;
    to->flags = (to->flags | SvgGradientFlags::Cx);
}


static void _inheritRadialCyAttr(SvgStyleGradient* to, SvgStyleGradient* from)
{
    to->radial.cy = from->radial.cy;
    to->radial.isCyPercentage = from->radial.isCyPercentage;
    to->flags = (to->flags | SvgGradientFlags::Cy);
}


static void _inheritRadialFxAttr(SvgStyleGradient* to, SvgStyleGradient* from)
{
    to->radial.fx = from->radial.fx;
    to->radial.isFxPercentage = from->radial.isFxPercentage;
    to->flags = (to->flags | SvgGradientFlags::Fx);
}


static void _inheritRadialFyAttr(SvgStyleGradient* to, SvgStyleGradient* from)
{
    to->radial.fy = from->radial.fy;
    to->radial.isFyPercentage = from->radial.isFyPercentage;
    to->flags = (to->flags | SvgGradientFlags::Fy);
}


static void _inheritRadialFrAttr(SvgStyleGradient* to, SvgStyleGradient* from)
{
    to->radial.fr = from->radial.fr;
    to->radial.isFrPercentage = from->radial.isFrPercentage;
    to->flags = (to->flags | SvgGradientFlags::Fr);
}


static void _inheritRadialRAttr(SvgStyleGradient* to, SvgStyleGradient* from)
{
    to->radial.r = from->radial.r;
    to->radial.isRPercentage = from->radial.isRPercentage;
    to->flags = (to->flags | SvgGradientFlags::R);
}

typedef void (*radialMethod)(SvgParserContext* ctx, SvgRadialGradient* radial, const char* value);
typedef void (*radialInheritMethod)(SvgStyleGradient* to, SvgStyleGradient* from);
typedef void (*radialMethodRecalc)(SvgParserContext* ctx, SvgRadialGradient* radial, bool userSpace);

#define RADIAL_DEF(Name, Name1, Flag)                                                    \
    {                                                                                    \
#Name, sizeof(#Name), _handleRadial##Name1##Attr, _inheritRadial##Name1##Attr, _recalcRadial##Name1##Attr, _recalcInheritedRadial##Name1##Attr, Flag \
    }


static constexpr struct
{
    const char* tag;
    int sz;
    radialMethod tagHandler;
    radialInheritMethod tagInheritHandler;
    radialMethodRecalc tagRecalc;
    radialMethodRecalc tagInheritedRecalc;
    SvgGradientFlags flag;
} radialTags[] = {
    RADIAL_DEF(cx, Cx, SvgGradientFlags::Cx),
    RADIAL_DEF(cy, Cy, SvgGradientFlags::Cy),
    RADIAL_DEF(fx, Fx, SvgGradientFlags::Fx),
    RADIAL_DEF(fy, Fy, SvgGradientFlags::Fy),
    RADIAL_DEF(r, R, SvgGradientFlags::R),
    RADIAL_DEF(fr, Fr, SvgGradientFlags::Fr)
};


static bool _attrParseRadialGradientNode(void* data, const char* key, const char* value)
{
    auto ctx = (SvgParserContext*)data;
    auto grad = ctx->parser->styleGrad;
    int sz = strlen(key);

    for (unsigned int i = 0; i < sizeof(radialTags) / sizeof(radialTags[0]); i++) {
        if (radialTags[i].sz - 1 == sz && !strncmp(radialTags[i].tag, key, sz)) {
            radialTags[i].tagHandler(ctx, &grad->radial, value);
            grad->flags = (grad->flags | radialTags[i].flag);
            return true;
        }
    }

    if (STR_AS(key, "id")) {
        _copyId(&grad->id, value);
    } else if (STR_AS(key, "spreadMethod")) {
        grad->spread = _parseSpreadValue(value);
        grad->flags = (grad->flags | SvgGradientFlags::SpreadMethod);
    } else if (STR_AS(key, "color") || STR_AS(key, "stop-color")) {
        RGBA c = {0, 0, 0, 255};
        if (svgParseColor(value, c.r, c.g, c.b, &c.a)) (*key == 'c' ? grad->color : grad->stopColor) = c;
    } else if (xmlIsHref(ctx, key, grad->ref)) {
        if (value) tvg::free(grad->ref);
        grad->ref = _idFromHref(value);
    } else if (STR_AS(key, "gradientUnits")) {
        if (STR_AS(value, "userSpaceOnUse")) grad->userSpace = true;
        grad->flags = (grad->flags | SvgGradientFlags::GradientUnits);
    } else if (STR_AS(key, "gradientTransform")) {
        svgParseTransform(value, grad->transform);
    } else if (STR_AS(key, "transform-origin")) {
        ctx->parser->gradient.origin = _transformOrigin(ctx->parser, value);
    } else {
        return false;
    }

    return true;
}

static RGBA _findLatestColor(const SvgParserContext* ctx)
{
    for (auto i = ctx->stack.count; i > 0; --i) {
        auto style = ctx->stack[i - 1]->style;
        if (style->curColorSet) return style->color;
    }
    return {0, 0, 0, 255};
}

static SvgStyleGradient* _createRadialGradient(SvgParserContext* ctx, const char* buf, unsigned bufLength)
{
    auto grad = tvg::calloc<SvgStyleGradient>(1, sizeof(SvgStyleGradient));
    grad->color = _findLatestColor(ctx);
    grad->stopColor.a = 255;
    ctx->parser->styleGrad = grad;

    grad->flags = SvgGradientFlags::None;
    grad->type = SvgGradientType::Radial;

    // default values of gradient transformed into global percentage
    grad->radial.cx = 0.5f;
    grad->radial.cy = 0.5f;
    grad->radial.fx = 0.5f;
    grad->radial.fy = 0.5f;
    grad->radial.r = 0.5f;
    grad->radial.isCxPercentage = true;
    grad->radial.isCyPercentage = true;
    grad->radial.isFxPercentage = true;
    grad->radial.isFyPercentage = true;
    grad->radial.isRPercentage = true;
    grad->radial.isFrPercentage = true;

    ctx->parser->gradient = {};
    xmlParseAttributes(buf, bufLength, _attrParseRadialGradientNode, ctx);
    _applyOrigin(grad->transform, ctx->parser->gradient.origin);

    for (unsigned int i = 0; i < sizeof(radialTags) / sizeof(radialTags[0]); i++) {
        radialTags[i].tagRecalc(ctx, &grad->radial, grad->userSpace);
    }

    return ctx->parser->styleGrad;
}


static bool _attrParseStops(void* data, const char* key, const char* value)
{
    auto parser = static_cast<SvgParserContext*>(data)->parser;
    if (STR_AS(key, "offset")) parser->styleGrad->stops.last().offset = _toOffset(value);
    else if (STR_AS(key, "stop-color") && !strcasecmp(value, "inherit") && !(parser->node->style->flags & SvgStyleFlags::StopColor)) parser->node->style->stopColor = parser->styleGrad->stopColor;
    else return _attrParseGNode(data, key, value);
    return true;
}

static void _handleLinearX1Attr(SvgParserContext* ctx, SvgLinearGradient* linear, const char* value)
{
    linear->x1 = _gradientToFloat(ctx->parser, value, linear->isX1Percentage);
}

static void _handleLinearY1Attr(SvgParserContext* ctx, SvgLinearGradient* linear, const char* value)
{
    linear->y1 = _gradientToFloat(ctx->parser, value, linear->isY1Percentage);
}

static void _handleLinearX2Attr(SvgParserContext* ctx, SvgLinearGradient* linear, const char* value)
{
    linear->x2 = _gradientToFloat(ctx->parser, value, linear->isX2Percentage);
}

static void _handleLinearY2Attr(SvgParserContext* ctx, SvgLinearGradient* linear, const char* value)
{
    linear->y2 = _gradientToFloat(ctx->parser, value, linear->isY2Percentage);
}

static void _recalcLinearX1Attr(SvgParserContext* ctx, SvgLinearGradient* linear, bool userSpace)
{
    if (userSpace && !linear->isX1Percentage) linear->x1 = linear->x1 / ctx->parser->global.w;
}

static void _recalcLinearY1Attr(SvgParserContext* ctx, SvgLinearGradient* linear, bool userSpace)
{
    if (userSpace && !linear->isY1Percentage) linear->y1 = linear->y1 / ctx->parser->global.h;
}

static void _recalcLinearX2Attr(SvgParserContext* ctx, SvgLinearGradient* linear, bool userSpace)
{
    if (userSpace && !linear->isX2Percentage) linear->x2 = linear->x2 / ctx->parser->global.w;
}

static void _recalcLinearY2Attr(SvgParserContext* ctx, SvgLinearGradient* linear, bool userSpace)
{
    if (userSpace && !linear->isY2Percentage) linear->y2 = linear->y2 / ctx->parser->global.h;
}

static void _recalcInheritedLinearX1Attr(SvgParserContext* ctx, SvgLinearGradient* linear, bool userSpace)
{
    if (!linear->isX1Percentage) {
        if (userSpace) linear->x1 /= ctx->parser->global.w;
        else linear->x1 *= ctx->parser->global.w;
    }
}

static void _recalcInheritedLinearX2Attr(SvgParserContext* ctx, SvgLinearGradient* linear, bool userSpace)
{
    if (!linear->isX2Percentage) {
        if (userSpace) linear->x2 /= ctx->parser->global.w;
        else linear->x2 *= ctx->parser->global.w;
    }
}

static void _recalcInheritedLinearY1Attr(SvgParserContext* ctx, SvgLinearGradient* linear, bool userSpace)
{
    if (!linear->isY1Percentage) {
        if (userSpace) linear->y1 /= ctx->parser->global.h;
        else linear->y1 *= ctx->parser->global.h;
    }
}

static void _recalcInheritedLinearY2Attr(SvgParserContext* ctx, SvgLinearGradient* linear, bool userSpace)
{
    if (!linear->isY2Percentage) {
        if (userSpace) linear->y2 /= ctx->parser->global.h;
        else linear->y2 *= ctx->parser->global.h;
    }
}


static void _inheritLinearX1Attr(SvgStyleGradient* to, SvgStyleGradient* from)
{
    to->linear.x1 = from->linear.x1;
    to->linear.isX1Percentage = from->linear.isX1Percentage;
    to->flags = (to->flags | SvgGradientFlags::X1);
}


static void _inheritLinearX2Attr(SvgStyleGradient* to, SvgStyleGradient* from)
{
    to->linear.x2 = from->linear.x2;
    to->linear.isX2Percentage = from->linear.isX2Percentage;
    to->flags = (to->flags | SvgGradientFlags::X2);
}


static void _inheritLinearY1Attr(SvgStyleGradient* to, SvgStyleGradient* from)
{
    to->linear.y1 = from->linear.y1;
    to->linear.isY1Percentage = from->linear.isY1Percentage;
    to->flags = (to->flags | SvgGradientFlags::Y1);
}


static void _inheritLinearY2Attr(SvgStyleGradient* to, SvgStyleGradient* from)
{
    to->linear.y2 = from->linear.y2;
    to->linear.isY2Percentage = from->linear.isY2Percentage;
    to->flags = (to->flags | SvgGradientFlags::Y2);
}

typedef void (*Linear_Method)(SvgParserContext* ctx, SvgLinearGradient* linear, const char* value);
typedef void (*Linear_Inherit_Method)(SvgStyleGradient* to, SvgStyleGradient* from);
typedef void (*Linear_Method_Recalc)(SvgParserContext* ctx, SvgLinearGradient* linear, bool userSpace);

#define LINEAR_DEF(Name, Name1, Flag)                                                    \
    {                                                                                    \
#Name, sizeof(#Name), _handleLinear##Name1##Attr, _inheritLinear##Name1##Attr, _recalcLinear##Name1##Attr, _recalcInheritedLinear##Name1##Attr, Flag \
    }


static constexpr struct
{
    const char* tag;
    int sz;
    Linear_Method tagHandler;
    Linear_Inherit_Method tagInheritHandler;
    Linear_Method_Recalc tagRecalc;
    Linear_Method_Recalc tagInheritedRecalc;
    SvgGradientFlags flag;
} linear_tags[] = {
    LINEAR_DEF(x1, X1, SvgGradientFlags::X1),
    LINEAR_DEF(y1, Y1, SvgGradientFlags::Y1),
    LINEAR_DEF(x2, X2, SvgGradientFlags::X2),
    LINEAR_DEF(y2, Y2, SvgGradientFlags::Y2)
};


static bool _attrParseLinearGradientNode(void* data, const char* key, const char* value)
{
    auto ctx = (SvgParserContext*)data;
    auto grad = ctx->parser->styleGrad;
    int sz = strlen(key);

    for (unsigned int i = 0; i < sizeof(linear_tags) / sizeof(linear_tags[0]); i++) {
        if (linear_tags[i].sz - 1 == sz && !strncmp(linear_tags[i].tag, key, sz)) {
            linear_tags[i].tagHandler(ctx, &grad->linear, value);
            grad->flags = (grad->flags | linear_tags[i].flag);
            return true;
        }
    }

    if (STR_AS(key, "id")) {
        _copyId(&grad->id, value);
    } else if (STR_AS(key, "spreadMethod")) {
        grad->spread = _parseSpreadValue(value);
        grad->flags = (grad->flags | SvgGradientFlags::SpreadMethod);
    } else if (STR_AS(key, "color") || STR_AS(key, "stop-color")) {
        RGBA c = {0, 0, 0, 255};
        if (svgParseColor(value, c.r, c.g, c.b, &c.a)) (*key == 'c' ? grad->color : grad->stopColor) = c;
    } else if (xmlIsHref(ctx, key, grad->ref)) {
        if (value) tvg::free(grad->ref);
        grad->ref = _idFromHref(value);
    } else if (STR_AS(key, "gradientUnits")) {
        if (STR_AS(value, "userSpaceOnUse")) grad->userSpace = true;
        grad->flags = (grad->flags | SvgGradientFlags::GradientUnits);
    } else if (STR_AS(key, "gradientTransform")) {
        svgParseTransform(value, grad->transform);
    } else if (STR_AS(key, "transform-origin")) {
        ctx->parser->gradient.origin = _transformOrigin(ctx->parser, value);
    } else {
        return false;
    }

    return true;
}

static SvgStyleGradient* _createLinearGradient(SvgParserContext* ctx, const char* buf, unsigned bufLength)
{
    auto grad = tvg::calloc<SvgStyleGradient>(1, sizeof(SvgStyleGradient));
    grad->color = _findLatestColor(ctx);
    grad->stopColor.a = 255;
    ctx->parser->styleGrad = grad;

    grad->flags = SvgGradientFlags::None;
    grad->type = SvgGradientType::Linear;

    // default value of x2 is 100% - transformed to the global percentage
    grad->linear.x2 = 1.0f;
    grad->linear.isX2Percentage = true;

    ctx->parser->gradient = {};
    xmlParseAttributes(buf, bufLength, _attrParseLinearGradientNode, ctx);
    _applyOrigin(grad->transform, ctx->parser->gradient.origin);

    for (unsigned int i = 0; i < sizeof(linear_tags) / sizeof(linear_tags[0]); i++) {
        linear_tags[i].tagRecalc(ctx, &grad->linear, grad->userSpace);
    }

    return ctx->parser->styleGrad;
}


#define GRADIENT_DEF(Name, Name1)            \
    {                                        \
#Name, sizeof(#Name), _create##Name1         \
    }


/**
 * In the case when the gradients lengths are given as numbers (not percentages)
 * in the current user coordinate system, they are recalculated into percentages
 * related to the canvas width and height.
 */
static constexpr struct
{
    const char* tag;
    int sz;
    GradientFactoryMethod tagHandler;
} gradientTags[] = {
    GRADIENT_DEF(linearGradient, LinearGradient),
    GRADIENT_DEF(radialGradient, RadialGradient)
};


static GradientFactoryMethod _findGradientFactory(const char* name)
{
    int sz = strlen(name);

    for (unsigned int i = 0; i < sizeof(gradientTags) / sizeof(gradientTags[0]); i++) {
        if (gradientTags[i].sz - 1 == sz && !strncmp(gradientTags[i].tag, name, sz)) {
            return gradientTags[i].tagHandler;
        }
    }
    return nullptr;
}


static void _cloneGradStops(Array<Fill::ColorStop>& dst, const Array<Fill::ColorStop>& src)
{
    for (auto& p : src) {
        dst.push(p);
    }
}

static void _inheritGradient(SvgParserContext* ctx, SvgStyleGradient* to, SvgStyleGradient* from)
{
    if (!to || !from) return;

    if (!(to->flags & SvgGradientFlags::SpreadMethod) && (from->flags & SvgGradientFlags::SpreadMethod)) {
        to->spread = from->spread;
        to->flags = (to->flags | SvgGradientFlags::SpreadMethod);
    }
    bool gradUnitSet = (to->flags & SvgGradientFlags::GradientUnits);
    if (!(to->flags & SvgGradientFlags::GradientUnits) && (from->flags & SvgGradientFlags::GradientUnits)) {
        to->userSpace = from->userSpace;
        to->flags = (to->flags | SvgGradientFlags::GradientUnits);
    }

    if (!to->transform && from->transform) {
        to->transform = tvg::malloc<Matrix>(sizeof(Matrix));
        *to->transform = *from->transform;
    }

    if (to->type == SvgGradientType::Linear) {
        for (unsigned int i = 0; i < sizeof(linear_tags) / sizeof(linear_tags[0]); i++) {
            bool coordSet = to->flags & linear_tags[i].flag;
            if (!(to->flags & linear_tags[i].flag) && (from->flags & linear_tags[i].flag)) linear_tags[i].tagInheritHandler(to, from);
            //GradUnits not set directly, coord set
            if (!gradUnitSet && coordSet) linear_tags[i].tagRecalc(ctx, &to->linear, to->userSpace);
            //GradUnits set, coord not set directly
            if (to->userSpace == from->userSpace) continue;
            if (gradUnitSet && !coordSet) linear_tags[i].tagInheritedRecalc(ctx, &to->linear, to->userSpace);
        }
    } else if (to->type == SvgGradientType::Radial) {
        for (unsigned int i = 0; i < sizeof(radialTags) / sizeof(radialTags[0]); i++) {
            bool coordSet = (to->flags & radialTags[i].flag);
            if (!(to->flags & radialTags[i].flag) && (from->flags & radialTags[i].flag)) {
                radialTags[i].tagInheritHandler(to, from);
            }

            //GradUnits not set directly, coord set
            if (!gradUnitSet && coordSet) radialTags[i].tagRecalc(ctx, &to->radial, to->userSpace);
            //GradUnits set, coord not set directly
            if (to->userSpace == from->userSpace) continue;
            if (gradUnitSet && !coordSet) radialTags[i].tagInheritedRecalc(ctx, &to->radial, to->userSpace);
        }
        // If fx and fy are not set, set cx and cy.
        if (!(to->flags & SvgGradientFlags::Fx)) {
            to->radial.fx = to->radial.cx;
            to->radial.isFxPercentage = to->radial.isCxPercentage;
        }
        if (!(to->flags & SvgGradientFlags::Fy)) {
            to->radial.fy = to->radial.cy;
            to->radial.isFyPercentage = to->radial.isCyPercentage;
        }
    }

    if (to->stops.empty()) _cloneGradStops(to->stops, from->stops);
}


static SvgStyleGradient* _cloneGradient(SvgStyleGradient* from)
{
    if (!from) return nullptr;

    auto grad = tvg::calloc<SvgStyleGradient>(1, sizeof(SvgStyleGradient));
    grad->type = from->type;
    _copyId(&grad->id, from->id);
    _copyId(&grad->ref, from->ref);
    grad->spread = from->spread;
    grad->userSpace = from->userSpace;
    grad->flags = from->flags;

    if (from->transform) {
        grad->transform = tvg::calloc<Matrix>(1, sizeof(Matrix));
        *grad->transform = *from->transform;
    }

    if (grad->type == SvgGradientType::Linear) grad->linear = from->linear;
    else if (grad->type == SvgGradientType::Radial) grad->radial = from->radial;

    _cloneGradStops(grad->stops, from->stops);

    return grad;
}


static void _styleInherit(SvgStyleProperty* child, const SvgStyleProperty* parent)
{
    auto parentWeight = parent ? parent->fontWeight : SvgFontWeight::Normal;
    if (!(child->flags & SvgStyleFlags::FontWeight) || child->fontWeight == SvgFontWeight::Inherit) child->fontWeight = parentWeight;
    else if (child->fontWeight == SvgFontWeight::Bolder) child->fontWeight = parentWeight <= SvgFontWeight::Weight300 ? SvgFontWeight::Normal : parentWeight <= SvgFontWeight::Weight500 ? SvgFontWeight::Bold
                                                                                                                                                                                         : SvgFontWeight::Weight900;
    else if (child->fontWeight == SvgFontWeight::Lighter) child->fontWeight = parentWeight <= SvgFontWeight::Weight500 ? SvgFontWeight::Weight100 : parentWeight <= SvgFontWeight::Bold ? SvgFontWeight::Normal
                                                                                                                                                                                        : SvgFontWeight::Bold;

    if (!parent) return;

    //Inherit the property of parent if not present in child.
    if (!child->curColorSet) {
        child->color = parent->color;
        child->curColorSet = parent->curColorSet;
    }
    for (int i = 0; i < 3; ++i) {
        if (!(child->flags & markerFlags[i])) child->markers[i] = parent->markers[i];
    }
    if (!(child->flags & SvgStyleFlags::FontStyle)) child->italic = parent->italic;
    if (!(child->flags & SvgStyleFlags::FontFamily)) svgUtilReplace(&child->fontFamily, parent->fontFamily);
    if (!(child->flags & SvgStyleFlags::Visibility)) child->hidden = parent->hidden;
    if (!(child->flags & SvgStyleFlags::ClipRule)) child->clipRule = parent->clipRule;
    if (!(child->flags & SvgStyleFlags::PaintOrder)) child->paintOrder = parent->paintOrder;

    //Fill
    if (!(child->fill.flags & SvgFillFlags::Paint)) {
        child->fill.paint.color = parent->fill.paint.color;
        child->fill.paint.none = parent->fill.paint.none;
        child->fill.paint.curColor = parent->fill.paint.curColor;
        child->fill.paint.context = parent->fill.paint.context;
        if (parent->fill.paint.url) _copyId(&child->fill.paint.url, parent->fill.paint.url);
    }
    if (!(child->fill.flags & SvgFillFlags::Opacity)) child->fill.opacity = parent->fill.opacity;
    if (!(child->fill.flags & SvgFillFlags::FillRule)) child->fill.fillRule = parent->fill.fillRule;

    //Stroke
    if (!(child->stroke.flags & SvgStrokeFlags::Paint)) {
        child->stroke.paint.color = parent->stroke.paint.color;
        child->stroke.paint.none = parent->stroke.paint.none;
        child->stroke.paint.curColor = parent->stroke.paint.curColor;
        child->stroke.paint.context = parent->stroke.paint.context;
        if (parent->stroke.paint.url) _copyId(&child->stroke.paint.url, parent->stroke.paint.url);
    }
    if (!(child->stroke.flags & SvgStrokeFlags::Opacity)) child->stroke.opacity = parent->stroke.opacity;
    if (!(child->stroke.flags & SvgStrokeFlags::Width)) child->stroke.width = parent->stroke.width;
    if (!(child->stroke.flags & SvgStrokeFlags::Dash)) {
        if (parent->stroke.dash.array.count > 0) {
            child->stroke.dash.array.clear();
            child->stroke.dash.array.reserve(parent->stroke.dash.array.count);
            for (auto& p : parent->stroke.dash.array) {
                child->stroke.dash.array.push(p);
            }
        }
    }
    if (!(child->stroke.flags & SvgStrokeFlags::DashOffset)) child->stroke.dash.offset = parent->stroke.dash.offset;
    if (!(child->stroke.flags & SvgStrokeFlags::Cap)) child->stroke.cap = parent->stroke.cap;
    if (!(child->stroke.flags & SvgStrokeFlags::Join)) child->stroke.join = parent->stroke.join;
    if (!(child->stroke.flags & SvgStrokeFlags::Miterlimit)) child->stroke.miterlimit = parent->stroke.miterlimit;
    if (!(child->flags & SvgStyleFlags::TextAnchor)) child->textAnchor = parent->textAnchor;
    if (!(child->flags & SvgStyleFlags::DominantBaseline)) child->dominantBaseline = parent->dominantBaseline;
    if (!(child->flags & SvgStyleFlags::LetterSpacing)) child->letterSpacing = parent->letterSpacing;
    if (!(child->flags & SvgStyleFlags::WordSpacing)) child->wordSpacing = parent->wordSpacing;
    if (!(child->flags & SvgStyleFlags::ColorInterpolationFilters)) child->filterSRGB = parent->filterSRGB;
    if (!(child->flags & SvgStyleFlags::ImageRendering)) child->imageRendering = parent->imageRendering;
}


static void _copyAttr(SvgNode* to, const SvgNode* from)
{
    //Copy matrix attribute
    if (from->transform) {
        to->transform = tvg::malloc<Matrix>(sizeof(Matrix));
        *to->transform = *from->transform;
    }
    to->excluded = from->excluded;
    to->xmlSpace = from->xmlSpace;
    //Copy style attribute
    auto style = to->style;
    *style = *from->style;
    style->cssClass = nullptr;
    style->fontFamily = duplicate(style->fontFamily);
    style->fill.paint.url = duplicate(style->fill.paint.url);
    style->stroke.paint.url = duplicate(style->stroke.paint.url);
    style->clipPath.url = duplicate(style->clipPath.url);
    style->mask.url = duplicate(style->mask.url);

    //Copy node attribute
    switch (from->type) {
        case SvgNodeType::Viewport: {
            to->node.symbol = from->node.symbol;
            break;
        }
        case SvgNodeType::Circle: {
            to->node.circle = from->node.circle;
            break;
        }
        case SvgNodeType::Ellipse: {
            to->node.ellipse = from->node.ellipse;
            break;
        }
        case SvgNodeType::Rect: {
            to->node.rect = from->node.rect;
            break;
        }
        case SvgNodeType::Line: {
            to->node.line = from->node.line;
            break;
        }
        case SvgNodeType::Path: {
            svgUtilReplace(&to->node.path.path, from->node.path.path);
            break;
        }
        case SvgNodeType::Polygon: {
            if ((to->node.polygon.pts.count = from->node.polygon.pts.count)) {
                to->node.polygon.pts = from->node.polygon.pts;
            }
            break;
        }
        case SvgNodeType::Polyline: {
            if ((to->node.polyline.pts.count = from->node.polyline.pts.count)) {
                to->node.polyline.pts = from->node.polyline.pts;
            }
            break;
        }
        case SvgNodeType::Image: {
            to->node.image = from->node.image;
            to->node.image.href = nullptr;
            svgUtilReplace(&to->node.image.href, from->node.image.href);
            break;
        }
        case SvgNodeType::Use: {
            to->node.use = from->node.use;
            break;
        }
        case SvgNodeType::Pattern: {
            to->node.pattern = from->node.pattern;
            to->node.pattern.applying = false;
            to->node.pattern.href = tvg::duplicate(from->node.pattern.href);
            if (from->node.pattern.transform) {
                to->node.pattern.transform = tvg::malloc<Matrix>(sizeof(Matrix));
                *to->node.pattern.transform = *from->node.pattern.transform;
            }
            break;
        }
        case SvgNodeType::Tspan:
        case SvgNodeType::Text: {
            to->node.text = from->node.text;
            to->node.text.text = duplicate(from->node.text.text);
            break;
        }
        default: {
            break;
        }
    }
}


static void _cloneNode(SvgNode* from, SvgNode* parent, int& count, int depth)
{
    /* Exception handling: Prevent invalid SVG data input.
       The size is the arbitrary value, we need an experimental size. */
    if (depth == 8192 || count == 100000) {
        TVGERR("SVG", "Too many cloned nodes - stopped at depth %d, cloning count %d! Svg file may be incorrectly formatted.", depth, count);
        return;
    }

    SvgNode* newNode;
    if (!from || !parent || from == parent) return;

    newNode = _createNode(parent, from->type);
    if (!newNode) return;
    ++count;

    newNode->source = from->elementLength ? from : from->source;
    _copyAttr(newNode, from);

    for (auto& p : from->child) {
        _cloneNode(p, newNode, count, depth + 1);
    }
}


static void _clonePostponedNodes(Inlist<SvgNodeIdPair>* cloneNodes, SvgNode* doc)
{
    auto count = 0;
    uint32_t cloneNodesCount = cloneNodes->count;
    uint32_t postponeCount = 0;
    auto nodeIdPair = cloneNodes->front();
    while (nodeIdPair) {
        if (postponeCount >= cloneNodesCount) {
            do {
                TVGERR("SVG", "Circular use reference detected, discarding '%s'.", nodeIdPair->id ? nodeIdPair->id : "");
                tvg::free(nodeIdPair->id);
                tvg::free(nodeIdPair);
            } while ((nodeIdPair = cloneNodes->front()));
            break;
        }
        if (!_findParentById(nodeIdPair->node, nodeIdPair->id)) {
            //Check if none of nodeFrom's children are in the cloneNodes list
            auto postpone = false;
            auto nodeFrom = _findNodeById(_getDefsNode(nodeIdPair->node), nodeIdPair->id);
            if (!nodeFrom) nodeFrom = _findNodeById(doc, nodeIdPair->id);
            if (nodeFrom && (!nodeFrom->child.empty() || nodeFrom->type == SvgNodeType::Use)) {
                INLIST_FOREACH((*cloneNodes), pair) {
                    if (_checkPostponed(nodeFrom, pair->node, 1)) {
                        postpone = true;
                        cloneNodes->back(nodeIdPair);
                        break;
                    }
                }
            }
            //Since none of the child nodes of nodeFrom are present in the cloneNodes list, it can be cloned immediately
            if (!postpone) {
                _cloneNode(nodeFrom, nodeIdPair->node, count, 0);
                if (nodeFrom && nodeFrom->type == SvgNodeType::Symbol && nodeIdPair->node->type == SvgNodeType::Use) {
                    nodeIdPair->node->node.use.symbol = nodeFrom;
                }
                tvg::free(nodeIdPair->id);
                tvg::free(nodeIdPair);
                postponeCount = 0;
                --cloneNodesCount;
            } else {
                ++postponeCount;
            }
        } else {
            TVGLOG("SVG", "%s is ancestor element. This reference is invalid.", nodeIdPair->id);
            tvg::free(nodeIdPair->id);
            tvg::free(nodeIdPair);
            postponeCount = 0;
            --cloneNodesCount;
        }
        nodeIdPair = cloneNodes->front();
    }
}

static int _svgLoaderParserXmlTagName(const char* content, char* tagName, unsigned int tagNameSize)
{
    content = svgUtilSkipWhiteSpace(content, nullptr);
    auto itr = content;
    while (itr && *itr != '>') itr++;
    if (!itr) return -1;

    int sz = itr - content;
    while ((sz > 0) && (isspace(content[sz - 1]))) sz--;
    if ((unsigned int)sz >= tagNameSize) sz = tagNameSize - 1;
    memcpy(tagName, content, sz);
    tagName[sz] = '\0';
    return sz;
}

static bool _hasTspanChild(const SvgNode* node)
{
    for (auto& p : node->child) {
        if (p->type == SvgNodeType::Tspan && (p->node.text.text || !p->child.empty())) return true;
    }
    return false;
}


static void _svgLoaderParserXmlClose(SvgParserContext* ctx, const char* content, unsigned int length)
{
    char tagName[20] = "";
    auto sz = _svgLoaderParserXmlTagName(content, tagName, sizeof(tagName));
    if (sz < 0) return;
    if (ctx->openedTag == OpenedTagType::Text && (STR_AS(tagName, "tspan") || STR_AS(tagName, "textPath") || STR_AS(tagName, "a"))) {
        auto node = ctx->parser->node;
        if (node->type == SvgNodeType::Tspan) ctx->parser->node = node->parent;
        return;
    }

    if (!ctx->stack.empty() && ctx->stack.last()->type == SvgNodeType::GaussianBlur) {
        ctx->stack.pop();
        return;
    }

    for (unsigned int i = 0; i < sizeof(groupTags) / sizeof(groupTags[0]); i++) {
        if (STR_AS(tagName, groupTags[i].tag)) {
            if (!ctx->stack.empty() && ctx->stack.last()->type == SvgNodeType::Viewport) {
                auto& view = ctx->stack.last()->node.symbol;
                ctx->parser->global.w = view.parentW;
                ctx->parser->global.h = view.parentH;
            }
            if (STR_AS(tagName, "switch") && !ctx->stack.empty()) {
                auto selected = false;
                for (auto& p : ctx->stack.last()->child) {
                    p->excluded |= selected;
                    selected |= !p->excluded;
                }
            }
            if (STR_AS(tagName, "style")) ctx->openedTag = OpenedTagType::Other;
            ctx->stack.pop();
            return;
        }
    }

    for (unsigned int i = 0; i < sizeof(gradientTags) / sizeof(gradientTags[0]); i++) {
        if (STR_AS(tagName, gradientTags[i].tag)) {
            ctx->gradientStack.pop();
            return;
        }
    }

    for (unsigned int i = 0; i < sizeof(graphicsTags) / sizeof(graphicsTags[0]); i++) {
        if (STR_AS(tagName, graphicsTags[i].tag)) {
            ctx->currentGraphicsNode = nullptr;
            if (!strncmp(tagName, "text", 4)) ctx->openedTag = OpenedTagType::Other;
            ctx->stack.pop();
            return;
        }
    }
    if (!ctx->stack.empty() && ctx->stack.last() == ctx->def && ctx->openedTag != OpenedTagType::Text) ctx->stack.pop();
}

// The size of the root is not known until its content is measured, 1x1 is a placeholder.
static void _unsizedViewport(const SvgParserContext* ctx, SvgNode* node)
{
    auto& view = node->node.symbol;
    auto flag = ctx->doc->node.doc.viewFlag;
    if (flag & SvgViewFlag::Viewbox) return;
    auto& global = ctx->parser->global;
    auto w = view.isPercentage[2] && !(flag & SvgViewFlag::Width) && global.w == 1.0f;
    auto h = view.isPercentage[3] && !(flag & SvgViewFlag::Height) && global.h == 1.0f;
    if (!w && !h) return;
    if (!view.hasViewBox) {
        node->style->overflowHidden = false;
        return;
    }
    if (w) {
        view.w = view.vw;
        view.isPercentage[2] = false;
    }
    if (h) {
        view.h = view.vh;
        view.isPercentage[3] = false;
    }
}

static void _svgLoaderParserXmlOpen(SvgParserContext* ctx, const char* content, unsigned int length, bool empty)
{
    const char* attrs = nullptr;
    int attrsLength = 0;
    int sz = length;
    char tagName[20] = "";
    FactoryMethod method;
    GradientFactoryMethod gradientMethod;
    SvgNode *node = nullptr, *parent = nullptr;
    attrs = xmlFindAttributesTag(content, length);

    //Find out the tag name starting from content till sz length
    sz = attrs - content;
    while ((sz > 0) && (isspace((unsigned char)content[sz - 1]))) sz--;
    if ((unsigned)sz >= sizeof(tagName) && !empty) ctx->gradientStack.push(nullptr);
    if ((unsigned)sz >= sizeof(tagName)) return;
    memcpy(tagName, content, sz);
    tagName[sz] = '\0';
    attrsLength = length - sz;

    if (STR_AS(tagName, "stop")) {
        if (ctx->gradientStack.empty()) {
            TVGLOG("SVG", "Ignoring <%s> declared outside of a gradient element", tagName);
            if (!empty) ctx->gradientStack.push(nullptr);
            return;
        }
        ctx->stopRefs.push({ctx->gradientStack.last(), content, length});
        if (!empty) ctx->gradientStack.push(nullptr);
        return;
    }

    if (ctx->gradientStack.count > 0) {
        TVGLOG("SVG", "Ignoring <%s> declared inside a gradient element", tagName);
        if (!empty) ctx->gradientStack.push(nullptr);
        return;
    }

    parent = ctx->stack.empty() ? ctx->doc : ctx->stack.last();
    if (parent && parent->type == SvgNodeType::GaussianBlur) {
        if (parent->node.gaussianBlur.type == SvgFilterEffect::Merge && STR_AS(tagName, "feMergeNode")) _createMergeNode(ctx, parent, attrs, attrsLength);
        else if (parent->node.gaussianBlur.type == SvgFilterEffect::Opacity && !strncmp(tagName, "feFunc", 6)) _createTransferNode(parent, tagName, attrs, attrsLength);
        if (!empty) ctx->gradientStack.push(nullptr);
        return;
    }

    // The header pass already parsed and pushed the outermost SVG.
    if (content == ctx->doc->tag) {
        ctx->stack.clear();
        ctx->stack.push(ctx->doc);
        return;
    }

    if (parent && parent->type == SvgNodeType::Filter && !strncmp(tagName, "fe", 2)) {
        node = _createFilterPrimitive(ctx, parent, tagName, attrs, attrsLength);
        if (!empty) ctx->stack.push(node);
    } else if (!(ctx->openedTag == OpenedTagType::Text && STR_AS(tagName, "a")) && (method = _findGroupFactory(tagName))) {
        //Group
        if (empty && (STR_AS(tagName, "svg") || STR_AS(tagName, "style"))) return;
        if (!ctx->doc) {
            if (!STR_AS(tagName, "svg")) return; //Not a valid svg document
            node = method(ctx, nullptr, attrs, attrsLength, xmlParseAttributes);
            ctx->doc = node;
        } else {
            if (STR_AS(tagName, "svg")) method = _createSymbolNode;
            if (STR_AS(tagName, "style")) {
                if (!ctx->cssStyle) {
                    node = method(ctx, nullptr, attrs, attrsLength, xmlParseAttributes);
                    ctx->cssStyle = node;
                    ctx->doc->node.doc.style = node;
                } else node = ctx->cssStyle;
                ctx->openedTag = OpenedTagType::Style;
                xmlParseAttributes(attrs, attrsLength, [](void* data, const char* key, const char* value) {
                    if (STR_AS(key, "type") && *value && strcasecmp(value, "text/css")) static_cast<SvgParserContext*>(data)->openedTag = OpenedTagType::Other;
                    return true; }, ctx);
            } else {
                node = method(ctx, parent, attrs, attrsLength, xmlParseAttributes);
                if (node && STR_AS(tagName, "svg")) {
                    node->type = SvgNodeType::Viewport;
                    auto& view = node->node.symbol;
                    auto& global = ctx->parser->global;
                    view.parentW = global.w;
                    view.parentH = global.h;
                    _unsizedViewport(ctx, node);
                    global.w = view.hasViewBox ? view.vw : (view.isPercentage[2] ? view.w * global.w : view.w);
                    global.h = view.hasViewBox ? view.vh : (view.isPercentage[3] ? view.h * global.h : view.h);
                }
            }
        }

        if (!node) return;
        if (!empty) ctx->stack.push(node);
    } else if (ctx->openedTag == OpenedTagType::Text && (STR_AS(tagName, "tspan") || STR_AS(tagName, "textPath") || STR_AS(tagName, "a"))) {
        parent = ctx->parser->node;
        node = _createTspanNode(ctx, parent, attrs, attrsLength, xmlParseAttributes);
        if (STR_AS(tagName, "textPath")) {
            ctx->textPaths.push({node, nullptr});
            xmlParseAttributes(attrs, attrsLength, [](void* data, const char* key, const char* value) {
                auto ctx = static_cast<SvgParserContext*>(data);
                auto& ref = ctx->textPaths.last();
                auto& id = ref.id;
                if (STR_AS(key, "path") && (*value == 'M' || *value == 'm')) ref.node = nullptr;
                else if (xmlIsHref(ctx, key, id)) {
                    tvg::free(id);
                    id = _idFromHref(value);
                }
                return true; }, ctx);
        }
        if (empty) ctx->parser->node = parent;
    } else if ((method = _findGraphicsFactory(tagName))) {
        node = method(ctx, parent, attrs, attrsLength, xmlParseAttributes);
        if (node && !empty) {
            if (STR_AS(tagName, "text")) ctx->openedTag = OpenedTagType::Text;
            auto defs = _createDefsNode(ctx, nullptr, nullptr, 0, nullptr);
            ctx->stack.push(defs);
            ctx->currentGraphicsNode = node;
        }
    } else if ((gradientMethod = _findGradientFactory(tagName))) {
        SvgStyleGradient* gradient;
        gradient = gradientMethod(ctx, attrs, attrsLength);
        //Gradients do not allow nested declarations, so only the earliest declared Gradient is valid.
        if (ctx->gradientStack.count == 0) {
            //FIXME: The current parsing structure does not distinguish end tags.
            //       There is no way to know if the currently parsed gradient is in defs.
            //       If a gradient is declared outside of defs after defs is set, it is included in the gradients of defs.
            //       But finally, the loader has a gradient style list regardless of defs.
            //       This is only to support this when multiple gradients are declared, even if no defs are declared.
            //       refer to: https://developer.mozilla.org/en-US/docs/Web/SVG/Element/defs
            if (ctx->def && ctx->doc->node.doc.defs) {
                ctx->def->node.defs.gradients.push(gradient);
            } else {
                ctx->gradients.push(gradient);
            }
        }
        if (!empty) ctx->gradientStack.push(gradient);
    } else {
        if (!empty) {
            if (ctx->openedTag == OpenedTagType::Text || STR_AS(tagName, "title") || STR_AS(tagName, "desc") || STR_AS(tagName, "metadata")) ctx->gradientStack.push(nullptr);
            else ctx->stack.push(_createDefsNode(ctx, nullptr, nullptr, 0, nullptr));
        }
        if (!isIgnoreUnsupportedLogElements(tagName)) TVGLOG("SVG", "Unsupported elements used [Elements: %s]", tagName);
    }
    if (node) {
        node->tag = content;
        node->elementLength = length;
    }
}

static void _svgLoaderParserText(SvgParserContext* ctx, const char* content, unsigned int length)
{
    auto node = ctx->parser->node;

    if (node->type != SvgNodeType::Text && node->type != SvgNodeType::Tspan) return;

    if (_hasTspanChild(node)) {
        auto run = _createNode(node, SvgNodeType::Tspan);
        run->node.text.x = FLT_MAX;
        run->node.text.y = FLT_MAX;
        run->node.text.text = append(run->node.text.text, content, length);
        return;
    }

    auto& text = node->node.text;
    text.text = append(text.text, content, length);
}


static void _free(SvgStyleProperty* style)
{
    if (!style) return;

    // style->clipPath.node/mask.node has only the addresses of node. Therefore, node is released from _freeNode.
    tvg::free(style->clipPath.url);
    tvg::free(style->mask.url);
    tvg::free(style->cssClass);
    tvg::free(style->fontFamily);

    if (style->fill.paint.gradient) {
        style->fill.paint.gradient->clear();
        tvg::free(style->fill.paint.gradient);
    }
    if (style->stroke.paint.gradient) {
        style->stroke.paint.gradient->clear();
        tvg::free(style->stroke.paint.gradient);
    }
    tvg::free(style->fill.paint.url);
    tvg::free(style->stroke.paint.url);
    style->stroke.dash.array.reset();
    tvg::free(style);
}


static void _free(SvgNode* node)
{
    if (!node) return;

    for (auto& p : node->child) _free(p);
    node->child.reset();

    tvg::free(node->id);
    tvg::free(node->transform);
    _free(node->style);
    switch (node->type) {
         case SvgNodeType::Path: {
             tvg::free(node->node.path.path);
             break;
         }
         case SvgNodeType::Polygon: {
             tvg::free(node->node.polygon.pts.data);
             break;
         }
         case SvgNodeType::Polyline: {
             tvg::free(node->node.polyline.pts.data);
             break;
         }
         case SvgNodeType::Doc: {
             _free(node->node.doc.defs);
             _free(node->node.doc.style);
             break;
         }
         case SvgNodeType::Defs: {
             for (auto& p : node->node.defs.gradients) {
                 p->clear();
                 tvg::free(p);
             }
             node->node.defs.gradients.reset();
             break;
         }
         case SvgNodeType::Image: {
             tvg::free(node->node.image.href);
             break;
         }
         case SvgNodeType::Tspan:
         case SvgNodeType::Text: {
             tvg::free(node->node.text.text);
             node->node.text.positions.reset();
             break;
         }
         case SvgNodeType::Filter: {
             for (auto& result : node->node.filter.results)
                 tvg::free(result.name);
             node->node.filter.results.reset();
             tvg::free(node->node.filter.href);
             break;
         }
         case SvgNodeType::Pattern: {
             tvg::free(node->node.pattern.href);
             tvg::free(node->node.pattern.transform);
             break;
         }
         default: {
             break;
         }
    }
    tvg::free(node);
}

static void _updateStops(SvgParserContext* ctx)
{
    for (auto& ref : ctx->stopRefs) {
        auto node = ctx->parser->node = _createNode(nullptr, SvgNodeType::Unknown);
        node->tag = ref.tag;
        node->elementLength = ref.length;

        auto style = node->style;
        style->stopColor.a = style->stopOpacity = 255;
        ctx->parser->styleGrad = ref.gradient;
        ref.gradient->stops.push({0.0f, 0, 0, 0, 0});
        auto attrs = xmlFindAttributesTag(ref.tag, ref.length);
        xmlParseAttributes(attrs, ref.tag + ref.length - attrs, _attrParseStops, ctx);
        if (ctx->cssStyle) cssUpdateStyle(node, ctx->cssStyle);

        auto& c = !style->stopCurrent ? style->stopColor : (style->curColorSet ? style->color : ref.gradient->color);
        auto& stop = ref.gradient->stops.last();
        stop = {stop.offset, c.r, c.g, c.b, MULTIPLY(c.a, style->stopOpacity)};
        _free(node);
    }
    ctx->parser->node = nullptr;
}

static void _svgLoaderParserXmlCssStyle(SvgParserContext* ctx, const char* content, unsigned int length)
{
    char* selectors;
    const char* attrs;
    unsigned attrsLength;
    auto css = xmlRemoveCSSComments(content, length);
    if (css) content = css;
    while (auto next = xmlParseCSSAttribute(content, length, &selectors, &attrs, &attrsLength)) {
        if (STR_AS(selectors, "@font-face")) {
            _createFontFace(ctx, attrs, attrsLength, xmlParseW3CAttribute);
        } else {
            auto end = selectors + strlen(selectors);
            for (const char* s = selectors; s < end;) {
                auto p = xmlFindCSS(s, end, ",");
                s = svgUtilSkipWhiteSpace(s, p);
                if (s < p) {
                    auto rule = _createCssStyleNode(ctx, ctx->cssStyle, attrs, attrsLength, xmlParseW3CAttribute);
                    tvg::free(rule->id);
                    rule->id = duplicate(s, svgUtilUnskipWhiteSpace(p, s) - s);
                    cssInsertRule(ctx->cssStyle, rule);
                }
                s = p + 1;
            }
        }
        length -= next - content;
        content = next;
        tvg::free(selectors);
    }
    tvg::free(css);
}


static bool _svgLoaderParser(void* data, XMLType type, const char* content, unsigned int length)
{
    SvgParserContext* ctx = (SvgParserContext*)data;

    // A null entry marks an ignored element, skip everything until its end tag.
    if (!ctx->gradientStack.empty() && !ctx->gradientStack.last()) {
        if (type == XMLType::Open) ctx->gradientStack.push(nullptr);
        else if (type == XMLType::Close) ctx->gradientStack.pop();
        return true;
    }

    switch (type) {
        case XMLType::Open: {
            _svgLoaderParserXmlOpen(ctx, content, length, false);
            break;
        }
        case XMLType::OpenEmpty: {
            _svgLoaderParserXmlOpen(ctx, content, length, true);
            break;
        }
        case XMLType::Close: {
            _svgLoaderParserXmlClose(ctx, content, length);
            break;
        }
        case XMLType::Data:
        case XMLType::CData: {
            if (ctx->openedTag == OpenedTagType::Style) _svgLoaderParserXmlCssStyle(ctx, content, length);
            else if (ctx->openedTag == OpenedTagType::Text) _svgLoaderParserText(ctx, content, length);
            break;
        }
        case XMLType::DoctypeChild: {
            break;
        }
        case XMLType::Ignored:
        case XMLType::Comment:
        case XMLType::Doctype: {
            break;
        }
        default: {
            break;
        }
    }

    return true;
}

static void _resetClipText(SvgNode* node)
{
    for (auto child : node->child) {
        if (child->type == SvgNodeType::Text || child->type == SvgNodeType::Tspan) {
            auto style = child->style;
            tvg::free(style->fill.paint.url);
            style->fill.paint = {};
            style->fill.paint.color = {255, 255, 255, 255};
            style->fill.opacity = style->opacity = 255;
            style->stroke.width = 0.0f;
            style->mask.node = nullptr;
            style->filter.count = 0;
        }
        _resetClipText(child);
    }
}

static void _updateStyle(SvgNode* node, SvgStyleProperty* parentStyle)
{
    if (!node->style->fillBox || node->type < SvgNodeType::Circle || node->type > SvgNodeType::Rect || node->type == SvgNodeType::Image) _applyOrigin(node->type == SvgNodeType::Pattern ? node->node.pattern.transform : node->transform, node->style->origin);
    _styleInherit(node->style, parentStyle);
    auto fontSize = parentStyle ? parentStyle->fontSize : DEFAULT_FONT_SIZE;
    if (!(node->style->flags & SvgStyleFlags::FontSize)) node->style->fontSize = fontSize;
    else if (node->style->fontSize < 0.0f) node->style->fontSize *= -fontSize;
    if (node->type == SvgNodeType::GaussianBlur) {
        auto& effect = node->node.gaussianBlur;
        if (effect.type == SvgFilterEffect::Fill) {
            // linearRGB to sRGB: https://www.w3.org/TR/css-color-4/#color-conversion-code
            auto channel = [&](float v) {
                if (!node->style->filterSRGB) v = v <= 0.0031308f ? v * 12.92f : 1.055f * powf(v, 1.0f / 2.4f) - 0.055f;
                return remap255(v);
            };
            effect.color = {channel(effect.rgb[0]), channel(effect.rgb[1]), channel(effect.rgb[2]), 255};
        } else if (effect.type == SvgFilterEffect::DropShadow || effect.type == SvgFilterEffect::Flood) {
            effect.color = node->style->floodCurrent ? node->style->color : node->style->floodColor;
            effect.opacity = node->style->floodOpacity;
        }
    }
    if (node->style->letterSpacingRelative) {
        node->style->letterSpacing *= node->style->fontSize;
        node->style->letterSpacingRelative = false;
    }
    if (node->style->wordSpacingRelative) {
        node->style->wordSpacing *= node->style->fontSize;
        node->style->wordSpacingRelative = false;
    }
    if (node->excluded) node->style->display = false;
    for (auto& p : node->child) {
        _updateStyle(p, node->style);
    }
    if (node->type == SvgNodeType::ClipPath) _resetClipText(node);
}

static void _updateGradient(SvgParserContext* ctx, SvgNode* node, Array<SvgStyleGradient*>* gradients)
{
    auto duplicate = [&](SvgParserContext* ctx, Array<SvgStyleGradient*>* gradients, const char* id) -> SvgStyleGradient* {
        SvgStyleGradient* result = nullptr;
        for (auto depth = 0; id && depth < 64; ++depth) {
            auto ref = id;
            id = nullptr;
            for (auto p : *gradients) {
                if (!p->id || !STR_AS(p->id, ref)) continue;
                if (result) _inheritGradient(ctx, result, p);
                else result = _cloneGradient(p);
                id = p->ref;
                break;
            }
        }
        return result;
    };

    if (node->child.count > 0) {
        for (auto& p : node->child) {
            _updateGradient(ctx, p, gradients);
        }
    }
    if (node->child.empty() || node->type == SvgNodeType::Use || node->type == SvgNodeType::Text || node->type == SvgNodeType::Tspan) {
        if (node->style->fill.paint.url) {
            auto newGrad = duplicate(ctx, gradients, node->style->fill.paint.url);
            if (newGrad) {
                if (node->style->fill.paint.gradient) {
                    node->style->fill.paint.gradient->clear();
                    tvg::free(node->style->fill.paint.gradient);
                }
                node->style->fill.paint.gradient = newGrad;
            }
        }
        if (node->style->stroke.paint.url) {
            auto newGrad = duplicate(ctx, gradients, node->style->stroke.paint.url);
            if (newGrad) {
                if (node->style->stroke.paint.gradient) {
                    node->style->stroke.paint.gradient->clear();
                    tvg::free(node->style->stroke.paint.gradient);
                }
                node->style->stroke.paint.gradient = newGrad;
            }
        }
    }
}

static SvgNode* _resolveUrl(const char* url, SvgNodeType type, SvgNode* root, SvgNode* defs)
{
    if (!url) return nullptr;
    auto target = _findNodeById(root, url);
    if (!target) target = _findNodeById(defs, url);
    return target && target->type == type ? target : nullptr;
}

static SvgNode* _resolvePattern(const char* url, SvgNode* root, SvgNode* defs, unsigned depth = 0)
{
    auto node = _resolveUrl(url, SvgNodeType::Pattern, root, defs);
    if (!node || depth >= 64) return nullptr;
    auto& pat = node->node.pattern;
    if (pat.content) return node;
    if (auto ref = _resolvePattern(pat.href, root, defs, depth + 1)) {
        auto& src = ref->node.pattern;
        if (node->child.empty()) pat.content = src.content;
        if (!pat.hasUnits) pat.patternUserSpace = src.patternUserSpace;
        if (!pat.hasContentUnits) pat.contentUserSpace = src.contentUserSpace;
        if (!pat.hasViewBox && src.hasViewBox) {
            pat.hasViewBox = true;
            pat.vbox = src.vbox;
        }
        if (!pat.hasAspectRatio) {
            pat.align = src.align;
            pat.meetOrSlice = src.meetOrSlice;
        }
        if (!pat.transform && src.transform) {
            pat.transform = tvg::malloc<Matrix>(sizeof(Matrix));
            *pat.transform = *src.transform;
        }
        for (unsigned i = 0; i < 4; ++i) {
            if (pat.hasBox[i]) continue;
            (&pat.box.x)[i] = (&src.box.x)[i];
            pat.isPercentage[i] = src.isPercentage[i];
        }
    }
    if (!pat.content) pat.content = node;
    return node;
}

static void _updatePattern(SvgNode* node, SvgNode* root, SvgNode* defs)
{
    auto& fill = node->style->fill.paint;
    if (fill.url && !fill.gradient) fill.pattern = _resolvePattern(fill.url, root, defs);
    auto& stroke = node->style->stroke.paint;
    if (stroke.url && !stroke.none && !stroke.gradient) stroke.pattern = _resolvePattern(stroke.url, root, defs);
    for (auto& c : node->child) {
        _updatePattern(c, root, defs);
    }
}

static SvgNode* _resolveFilter(const char* url, SvgNode* root, SvgNode* defs, unsigned depth = 0)
{
    auto node = _resolveUrl(url, SvgNodeType::Filter, root, defs);
    if (!node || depth >= 64) return nullptr;
    auto& filter = node->node.filter;
    if (filter.content) return node;
    filter.content = node;
    if (filter.href) {
        auto ref = _resolveFilter(filter.href, root, defs, depth + 1);
        if (!ref) {
            if (!filter.results.empty()) return node;
            filter.content = nullptr;
            return nullptr;
        }
        auto& src = ref->node.filter;
        if (filter.results.empty()) filter.content = src.content;
        if (!filter.hasUnits) filter.filterUserSpace = src.filterUserSpace;
        if (!filter.hasPrimitiveUnits) filter.primitiveUserSpace = src.primitiveUserSpace;
        for (unsigned i = 0; i < 4; ++i) {
            if (filter.hasBox[i]) continue;
            (&filter.box.x)[i] = (&src.box.x)[i];
            filter.isPercentage[i] = src.isPercentage[i];
        }
    }
    return node;
}

static void _updateComposite(SvgNode* node, SvgNode* root, SvgNode* defs)
{
    auto style = node->style;
    style->clipPath.node = _resolveUrl(style->clipPath.url, SvgNodeType::ClipPath, root, defs);
    style->mask.node = _resolveUrl(style->mask.url, SvgNodeType::Mask, root, defs);

    for (auto& child : node->child) {
        _updateComposite(child, root, defs);
    }
}

static bool _svgLoaderParserForValidCheckXmlOpen(SvgParserContext* ctx, const char* content, unsigned int length)
{
    const char* attrs = nullptr;
    int sz = length;
    char tagName[20] = "";
    FactoryMethod method;
    SvgNode *node = nullptr;
    int attrsLength = 0;
    attrs = xmlFindAttributesTag(content, length);

    sz = attrs - content;
    while ((sz > 0) && (isspace((unsigned char)content[sz - 1]))) sz--;
    if ((unsigned)sz >= sizeof(tagName)) return false;
    memcpy(tagName, content, sz);
    tagName[sz] = '\0';
    attrsLength = length - sz;

    if ((method = _findGroupFactory(tagName))) {
        if (!ctx->doc) {
            if (!STR_AS(tagName, "svg")) return true; //Not a valid svg document
            node = method(ctx, nullptr, attrs, attrsLength, xmlParseAttributes);
            node->tag = content;
            node->elementLength = length;
            ctx->doc = node;
            ctx->stack.push(node);
            return false;
        }
    }
    return true;
}


static bool _svgLoaderParserForValidCheck(void* data, XMLType type, const char* content, unsigned int length)
{
    switch (type) {
        case XMLType::Open:
        case XMLType::OpenEmpty: {
            //If 'res' is false, it means <svg> tag is found.
            return _svgLoaderParserForValidCheckXmlOpen(static_cast<SvgParserContext*>(data), content, length);
        }
        default: return true;
    }
}


void SvgLoader::clear(bool all)
{
    ctx.clear(all);

    if (!all) return;

    if (owner != Ownership::Borrow) tvg::free((char*)content);

    if (root) {
        root->unref();
        root = nullptr;
    }

    size = 0;
    content = nullptr;
    owner = Ownership::Borrow;
}


void SvgLoader::run(unsigned tid)
{
    if (!ctx.parser) return;

    //According to the SVG standard the value of the width/height of the viewbox set to 0 disables rendering
    if ((viewFlag & SvgViewFlag::Viewbox) && (fabsf(vbox.w) <= FLOAT_EPSILON || fabsf(vbox.h) <= FLOAT_EPSILON)) {
        TVGLOG("SVG", "The <viewBox> width and/or height set to 0 - rendering disabled.");
        root = Scene::gen();
    } else {
        if (xmlParse(content, size, true, _svgLoaderParser, &(ctx))) {
            if (ctx.doc) {
                auto defs = ctx.doc->node.doc.defs;

                for (auto& p : ctx.textPaths) {
                    if (!p.node) continue;
                    auto path = p.id ? _findNodeById(ctx.doc, p.id) : nullptr;
                    if (!path && p.id) path = _findNodeById(defs, p.id);
                    // only a path or a basic shape, which are declared from the circle to the rect except for the image
                    if (!path || path->type < SvgNodeType::Circle || path->type > SvgNodeType::Rect || path->type == SvgNodeType::Image) p.node->excluded = true;
                }
                if (!ctx.cloneNodes.empty()) _clonePostponedNodes(&ctx.cloneNodes, ctx.doc);

                _updateStops(&ctx);
                if (ctx.cssStyle) {
                    cssUpdateStyle(ctx.doc, ctx.cssStyle);
                    if (defs) cssUpdateStyle(defs, ctx.cssStyle);
                }

                for (auto& p : ctx.markers)
                    p.node = _resolveUrl(p.id, SvgNodeType::Marker, ctx.doc, defs);
                _updateComposite(ctx.doc, ctx.doc, defs);
                if (defs) _updateComposite(defs, ctx.doc, defs);
                for (auto& p : ctx.filterFunctions)
                    p.node = _resolveFilter(p.url, ctx.doc, defs);

                _updateStyle(ctx.doc, nullptr);
                if (defs) _updateStyle(defs, ctx.doc->style);

                if (ctx.gradients.count > 0) _updateGradient(&ctx, ctx.doc, &ctx.gradients);
                if (defs) _updateGradient(&ctx, ctx.doc, &defs->node.defs.gradients);
                if (defs && ctx.gradients.count > 0) _updateGradient(&ctx, defs, &ctx.gradients);
                if (defs) _updateGradient(&ctx, defs, &defs->node.defs.gradients);

                _updatePattern(ctx.doc, ctx.doc, defs);
                if (defs) _updatePattern(defs, ctx.doc, defs);

                root = svgSceneBuild(ctx, vbox, w, h, align, meetOrSlice, svgPath, viewFlag);

                //In case no viewbox and width/height data is provided the completion of loading
                //has to be forced, in order to establish this data based on the whole picture.
                if (!(viewFlag & SvgViewFlag::Viewbox)) {
                    //Override viewbox & size again after svg loading.
                    vbox = ctx.doc->node.doc.vbox;
                    w = ctx.doc->node.doc.w;
                    h = ctx.doc->node.doc.h;
                }
            }
        }
    }
    if (root) root->ref();
    clear(false);
}


/************************************************************************/
/* External Class Implementation                                        */
/************************************************************************/

void SvgParserContext::clear(bool all)
{
    tvg::free(parser);
    parser = nullptr;

    for (auto& p : gradients) {
        p->clear();
        tvg::free(p);
    }
    gradients.reset();
    gradientStack.reset();
    for (auto& marker : markers)
        tvg::free(marker.id);
    markers.reset();
    for (auto& p : textPaths)
        tvg::free(p.id);
    textPaths.reset();
    for (auto& p : filterFunctions)
        tvg::free(p.url);
    filterFunctions.reset();
    while (auto pair = cloneNodes.front()) {
        tvg::free(pair->id);
        tvg::free(pair);
    }
    stopRefs.reset();

    _free(doc);
    doc = nullptr;
    stack.reset();

    if (!all) return;

    for (auto& p : images) {
        tvg::free(p);
    }
    for (auto& p : fonts) {
        LoaderMgr::retrieve(p.loader);
        tvg::free(p.src);
        tvg::free(p.name);
    }
    for (auto& a : access) {
        tvg::free(a.name);
    }
}

SvgLoader::~SvgLoader()
{
    done();
    clear();
}


Result SvgLoader::header()
{
    //For valid check, only <svg> tag is parsed first.
    //If the <svg> tag is found, the loaded file is valid and stores viewbox information.
    //After that, the remaining content data is parsed in order with async.
    ctx.parser = tvg::malloc<SvgParser>(sizeof(SvgParser));
    viewFlag = SvgViewFlag::None;

    xmlParse(content, size, true, _svgLoaderParserForValidCheck, &(ctx));

    if (!ctx.doc || ctx.doc->type != SvgNodeType::Doc) {
        TVGLOG("SVG", "No SVG File. There is no <svg/>");
        return Result::InvalidArguments;
    }

    viewFlag = ctx.doc->node.doc.viewFlag;
    align = ctx.doc->node.doc.align;
    meetOrSlice = ctx.doc->node.doc.meetOrSlice;

    if (viewFlag & SvgViewFlag::Viewbox) {
        vbox = ctx.doc->node.doc.vbox;

        if (viewFlag & SvgViewFlag::Width) w = ctx.doc->node.doc.w;
        else {
            w = ctx.doc->node.doc.vbox.w;
            if (viewFlag & SvgViewFlag::WidthInPercent) {
                w *= ctx.doc->node.doc.w;
                viewFlag = (viewFlag ^ SvgViewFlag::WidthInPercent);
            } else if ((viewFlag & SvgViewFlag::Height) && vbox.h > 0.0f) w *= ctx.doc->node.doc.h / vbox.h;
            viewFlag = (viewFlag | SvgViewFlag::Width);
        }
        if (viewFlag & SvgViewFlag::Height) h = ctx.doc->node.doc.h;
        else {
            h = ctx.doc->node.doc.vbox.h;
            if (viewFlag & SvgViewFlag::HeightInPercent) {
                h *= ctx.doc->node.doc.h;
                viewFlag = (viewFlag ^ SvgViewFlag::HeightInPercent);
            } else if ((ctx.doc->node.doc.viewFlag & SvgViewFlag::Width) && vbox.w > 0.0f) h *= w / vbox.w;
            viewFlag = (viewFlag | SvgViewFlag::Height);
        }
    //In case no viewbox and width/height data is provided the completion of loading
    //has to be forced, in order to establish this data based on the whole picture.
    } else {
        //Before loading, set default viewbox & size if they are empty
        vbox.x = vbox.y = 0.0f;
        if (viewFlag & SvgViewFlag::Width) {
            vbox.w = w = ctx.doc->node.doc.w;
        } else {
            vbox.w = 1.0f;
            if (viewFlag & SvgViewFlag::WidthInPercent) {
                w = ctx.doc->node.doc.w;
            } else w = 1.0f;
        }

        if (viewFlag & SvgViewFlag::Height) {
            vbox.h = h = ctx.doc->node.doc.h;
        } else {
            vbox.h = 1.0f;
            if (viewFlag & SvgViewFlag::HeightInPercent) {
                h = ctx.doc->node.doc.h;
            } else h = 1.0f;
        }

        run(0);
    }
    return Result::Success;
}

Result SvgLoader::open(const char* data, uint32_t size, const LoaderOps& ops)
{
    if (ops.caller != tvg::Type::Picture) return Result::InvalidArguments;

    if (ops.owner == Ownership::Copy) {
        content = tvg::malloc<char>(size + 1);
        memcpy((char*)content, data, size);
        content[size] = '\0';
    } else content = (char*)data;

    this->size = size;
    owner = ops.owner;
    ctx.accessible = static_cast<const PictureOps*>(&ops)->accessible;
    ctx.resolver = static_cast<const PictureOps*>(&ops)->resolver;
    auto rpath = static_cast<const PictureOps*>(&ops)->rpath;
    if (rpath && rpath[0]) {
        svgPath = rpath;
        if (svgPath.back() != '/') svgPath += '/';
    }

    return header();
}

Result SvgLoader::open(const char* path, const LoaderOps& ops)
{
#ifdef THORVG_FILE_IO_SUPPORT
    if (ops.caller != tvg::Type::Picture) return Result::InvalidArguments;

    if ((content = Loader::open(path, size, true))) {
        ctx.accessible = static_cast<const PictureOps*>(&ops)->accessible;
        ctx.resolver = static_cast<const PictureOps*>(&ops)->resolver;
        owner = Ownership::Transfer;
        svgPath = path;
        return header();
    }
    return Result::InvalidArguments;
#else
    return Result::NonSupport;
#endif
}


bool SvgLoader::resize(Paint* paint, float w, float h)
{
    if (!paint) return false;

    auto sx = w / this->w;
    auto sy = h / this->h;
    Matrix m = {sx, 0, 0, 0, sy, 0, 0, 0, 1};
    paint->transform(m);

    return true;
}


bool SvgLoader::read()
{
    if (!content || size == 0) return false;

    if (!Loader::read() || root) return true;

    TaskScheduler::request(this);

    return true;
}


bool SvgLoader::close()
{
    if (!Loader::close()) return false;
    this->done();
    return true;
}


Paint* SvgLoader::paint()
{
    this->done();
    if (root) {
        //Primary usage: sharing the svg
        if (root->refCnt() == 1) return root;
        return root->duplicate();
    }
    return nullptr;
}

const AccessorEntity* SvgLoader::access(uint32_t id)
{
    this->done();
    for (auto& a : ctx.access) {
        if (a.id == id) return &a;
    }
    return nullptr;
}

void SvgLoader::access(AccessorCallback& cb)
{
    this->done();
    for (auto& a : ctx.access) {
        if (!cb.func(a.paint, cb.data)) return;
    }
}
