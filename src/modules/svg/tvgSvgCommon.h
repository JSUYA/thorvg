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

#ifndef _TVG_SVG_LOADER_COMMON_H_
#define _TVG_SVG_LOADER_COMMON_H_

#include "tvgCommon.h"
#include "tvgArray.h"
#include "tvgInlist.h"
#include "tvgColor.h"
#include "tvgAccessor.h"
#include "tvgLoader.h"

#define STR_AS(A, B) !strcmp((A), (B))

struct Box
{
    float x, y, w, h;

    void intersect(const Box& box)
    {
        auto x1 = x + w;
        auto y1 = y + h;
        auto x2 = box.x + box.w;
        auto y2 = box.y + box.h;

        x = x > box.x ? x : box.x;
        y = y > box.y ? y : box.y;
        w = (x1 < x2 ? x1 : x2) - x;
        h = (y1 < y2 ? y1 : y2) - y;

        if (w < 0.0f) w = 0.0f;
        if (h < 0.0f) h = 0.0f;
    }

    void add(const Box& box)
    {
        auto x1 = std::max(x + w, box.x + box.w);
        auto y1 = std::max(y + h, box.y + box.h);
        x = std::min(x, box.x);
        y = std::min(y, box.y);
        w = x1 - x;
        h = y1 - y;
    }
};

struct SvgNode;
struct SvgStyleGradient;

//NOTE: Please update simpleXmlNodeTypeToString() as well.
enum struct SvgNodeType : uint16_t
{
    Doc,
    G,
    Defs,
    Animation,
    Arc,
    Circle,
    Ellipse,
    Image,
    Line,
    Path,
    Polygon,
    Polyline,
    Rect,
    Text,
    TextArea,
    Tspan,
    Use,
    Video,
    ClipPath,
    Mask,
    CssStyle,
    Symbol,
    Marker,
    Viewport,
    Filter,
    GaussianBlur,
    Pattern,
    Unknown
};

enum struct SvgFillFlags : uint8_t
{
    None = 0x0,
    Paint = 0x01,
    Opacity = 0x02,
    Gradient = 0x04,
    FillRule = 0x08,
    ClipPath = 0x16
};

constexpr bool operator&(SvgFillFlags a, SvgFillFlags b)
{
    return int(a) & int(b);
}

constexpr SvgFillFlags operator|(SvgFillFlags a, SvgFillFlags b)
{
    return SvgFillFlags(int(a) | int(b));
}

constexpr void operator|=(SvgFillFlags& a, const SvgFillFlags b)
{
    a = SvgFillFlags(int(a) | int(b));
}

enum struct SvgStrokeFlags : uint16_t
{
    Paint = 0x1,
    Opacity = 0x2,
    Gradient = 0x4,
    Scale = 0x8,
    Width = 0x10,
    Cap = 0x20,
    Join = 0x40,
    Dash = 0x80,
    Miterlimit = 0x100,
    DashOffset = 0x200
};

constexpr bool operator&(SvgStrokeFlags a, SvgStrokeFlags b)
{
    return int(a) & int(b);
}

constexpr SvgStrokeFlags operator|(SvgStrokeFlags a, SvgStrokeFlags b)
{
    return SvgStrokeFlags(int(a) | int(b));
}

constexpr void operator|=(SvgStrokeFlags& a, const SvgStrokeFlags b)
{
    a = SvgStrokeFlags(int(a) | int(b));
}

enum struct SvgGradientType : uint8_t
{
    Linear,
    Radial
};

enum struct SvgStyleFlags : uint64_t
{
    None = 0x0,
    Color = 0x01,
    Fill = 0x02,
    FillRule = 0x04,
    FillOpacity = 0x08,
    Opacity = 0x010,
    Stroke = 0x20,
    StrokeWidth = 0x40,
    StrokeLineJoin = 0x80,
    StrokeLineCap = 0x100,
    StrokeOpacity = 0x200,
    StrokeDashArray = 0x400,
    Transform = 0x800,
    ClipPath = 0x1000,
    Mask = 0x2000,
    MaskType = 0x4000,
    Display = 0x8000,
    PaintOrder = 0x10000,
    StrokeMiterlimit = 0x20000,
    StrokeDashOffset = 0x40000,
    Filter = 0x80000,
    BlendMode = 0x100000,
    TextAnchor = 0x200000,
    AlignmentBaseline = 0x400000,
    DominantBaseline = 0x800000,
    FontWeight = 0x1000000,
    LetterSpacing = 0x2000000,
    WordSpacing = 0x4000000,
    ImageRendering = 0x8000000,
    StopColor = 0x10000000,
    StopOpacity = 0x20000000,
    TransformBox = 0x200000000000ULL,
    TransformOrigin = 0x40000000,
    Visibility = 0x80000000,
    ClipRule = 0x100000000ULL,
    Isolation = 0x200000000ULL,
    FloodColor = 0x400000000ULL,
    FloodOpacity = 0x800000000ULL,
    ColorInterpolationFilters = 0x1000000000ULL,
    MarkerStart = 0x2000000000ULL,
    MarkerMid = 0x4000000000ULL,
    MarkerEnd = 0x8000000000ULL,
    Overflow = 0x10000000000ULL,
    FontFamily = 0x20000000000ULL,
    FontSize = 0x40000000000ULL,
    FontStyle = 0x80000000000ULL,
    BaselineShift = 0x100000000000ULL
};

constexpr SvgStyleFlags markerFlags[] = {SvgStyleFlags::MarkerStart, SvgStyleFlags::MarkerMid, SvgStyleFlags::MarkerEnd};

constexpr bool operator&(SvgStyleFlags a, SvgStyleFlags b)
{
    return uint64_t(a) & uint64_t(b);
}

constexpr SvgStyleFlags operator|(SvgStyleFlags a, SvgStyleFlags b)
{
    return SvgStyleFlags(uint64_t(a) | uint64_t(b));
}

constexpr void operator|=(SvgStyleFlags& a, const SvgStyleFlags b)
{
    a = SvgStyleFlags(uint64_t(a) | uint64_t(b));
}

enum struct SvgGradientFlags : uint16_t
{
    None = 0x0,
    GradientUnits = 0x1,
    SpreadMethod = 0x2,
    X1 = 0x4,
    X2 = 0x8,
    Y1 = 0x10,
    Y2 = 0x20,
    Cx = 0x40,
    Cy = 0x80,
    R = 0x100,
    Fx = 0x200,
    Fy = 0x400,
    Fr = 0x800
};

constexpr bool operator &(SvgGradientFlags a, SvgGradientFlags b)
{
    return int(a) & int(b);
}

constexpr SvgGradientFlags operator |(SvgGradientFlags a, SvgGradientFlags b)
{
    return SvgGradientFlags(int(a) | int(b));
}

enum struct SvgMaskType : uint8_t
{
    Luminance = 0,
    Alpha
};

enum struct SvgXmlSpace : uint8_t
{
    None,
    Default,
    Preserve
};

//Length type to recalculate %, pt, pc, mm, cm etc
enum struct SvgParserLengthType : uint8_t
{
    Vertical,
    Horizontal,
    Diagonal,
    // In case of, for example, radius of radial gradient
    Other
};

enum struct SvgViewFlag : uint8_t
{
    None = 0x0,
    Width = 0x01,    // viewPort width
    Height = 0x02,   // viewPort height
    Viewbox = 0x04,  // viewBox x,y,w,h - used only if all 4 are correctly set
    WidthInPercent = 0x08,
    HeightInPercent = 0x10
};

constexpr bool operator &(SvgViewFlag a, SvgViewFlag b)
{
    return static_cast<int>(a) & static_cast<int>(b);
}

constexpr SvgViewFlag operator |(SvgViewFlag a, SvgViewFlag b)
{
    return SvgViewFlag(int(a) | int(b));
}

constexpr SvgViewFlag operator ^(SvgViewFlag a, SvgViewFlag b)
{
    return SvgViewFlag(int(a) ^ int(b));
}

enum struct AspectRatioAlign : uint16_t
{
    None,
    XMinYMin,
    XMidYMin,
    XMaxYMin,
    XMinYMid,
    XMidYMid,
    XMaxYMid,
    XMinYMax,
    XMidYMax,
    XMaxYMax
};

enum struct AspectRatioMeetOrSlice : uint8_t
{
    Meet,
    Slice
};

struct SvgDocNode
{
    float w, h;   //unit: point or in percentage see: SvgViewFlag
    Box vbox;
    SvgNode* defs;
    SvgNode* style;
    tvg::RGBA background;
    AspectRatioAlign align;
    AspectRatioMeetOrSlice meetOrSlice;
    SvgViewFlag viewFlag;
};

struct SvgGNode
{
};

struct SvgDefsNode
{
    Array<SvgStyleGradient*> gradients;
};

struct SvgSymbolNode
{
    float x, y, w, h;
    float parentW, parentH;
    float vx, vy, vw, vh;
    AspectRatioAlign align;
    AspectRatioMeetOrSlice meetOrSlice;
    bool isPercentage[4];
    bool hasViewBox;
};

struct SvgMarkerNode
{
    SvgSymbolNode view;
    float angle;
    bool userSpace;
    bool autoOrient;
    bool reverse;
    bool applying;
};

struct SvgUseNode
{
    float x, y, w, h;
    SvgNode* symbol;
    bool isPercentage[4];
    bool isWidthSet;
    bool isHeightSet;
};

struct SvgEllipseNode
{
    float cx, cy, rx, ry;
    bool isPercentage[4];
};

struct SvgCircleNode
{
    float cx, cy, r;
    bool isPercentage[3];
};

struct SvgRectNode
{
    float x, y, w, h, rx, ry;
    bool hasRx, hasRy;
    bool isPercentage[6];
};

struct SvgLineNode
{
    float x1, y1, x2, y2;
    bool isPercentage[4];
};

struct SvgImageNode
{
    float x, y, w, h;
    char* href;
    AspectRatioAlign align;
    AspectRatioMeetOrSlice meetOrSlice;
    bool isPercentage[4];
    bool hasWidth, hasHeight;
};

struct SvgPathNode
{
    char* path;
};

struct SvgPolygonNode
{
    Array<float> pts;
};

struct SvgClipNode
{
    bool userSpace;
};

struct SvgMaskNode
{
    Box box;
    bool isPercentage[4];
    bool userSpace;
    bool maskContentUserSpace;
};

struct SvgCssStyleNode
{
    uint64_t specificity;
};

struct SvgTextNode
{
    char* text;
    float x, y;
    float dx, dy;
    float textLength;
    bool isPercentage[5];
    bool spacingAndGlyphs;

    struct Position
    {
        float values[4];
        bool isPercentage[4];
    };
    Array<Position> positions;  // x, y, dx and dy after the first character
};

enum struct SvgFilterEffect : uint8_t
{
    Blur = 0,
    DropShadow,
    Offset,
    Flood,
    Fill,
    Opacity,
    Blend,
    Merge,
    Reference
};

// Positive inputs are the ordinals of the preceding primitives.
enum SvgFilterInput : int32_t
{
    SourceGraphic = 0,
    SourceAlpha = -1,
    Unsupported = -2
};

struct SvgGaussianBlurNode
{
    float stdDevX, stdDevY;
    float dx, dy;
    int32_t input, input2;
    float rgb[3];
    Box box;
    tvg::RGBA color;
    SvgFilterEffect type;
    BlendMethod blend;
    uint8_t opacity;
    bool isPercentage[4];
    bool hasBox[4];
    bool curColor;
    bool edgeModeWrap;
};

struct SvgFilterNode
{
    struct Result
    {
        char* name;
        int32_t output;
        bool black;
    };
    Array<Result> results;
    char* href;
    SvgNode* content;
    bool hasBox[4];
    bool hasUnits, hasPrimitiveUnits;
    Box box;
    bool isPercentage[4];
    bool filterUserSpace;
    bool primitiveUserSpace;
};

struct SvgPatternNode
{
    char* href;
    SvgNode* content;
    Box box;
    Box vbox;
    Matrix* transform;
    AspectRatioAlign align;
    AspectRatioMeetOrSlice meetOrSlice;
    bool isPercentage[4];
    bool hasBox[4];
    bool hasUnits : 1, hasContentUnits : 1, hasAspectRatio : 1;
    bool patternUserSpace;
    bool contentUserSpace;
    bool hasViewBox;
    bool applying;
};

struct SvgLinearGradient
{
    float x1, y1, x2, y2;
    bool isX1Percentage;
    bool isY1Percentage;
    bool isX2Percentage;
    bool isY2Percentage;
};

struct SvgRadialGradient
{
    float cx, cy, fx, fy, r, fr;
    bool isCxPercentage;
    bool isCyPercentage;
    bool isFxPercentage;
    bool isFyPercentage;
    bool isRPercentage;
    bool isFrPercentage;
};

struct SvgComposite
{
    char *url;
    SvgNode* node;
    bool applying;              //flag for checking circular dependency.
};

enum class SvgContextPaint : uint8_t
{
    None,
    Fill,
    Stroke
};

struct SvgPaint
{
    SvgStyleGradient* gradient;
    SvgNode* pattern;
    char *url;
    tvg::RGBA color;
    bool none;
    bool curColor;
    SvgContextPaint context;
};

struct SvgDash
{
    Array<float> array;
    float offset;
    float pathLength;
};

struct SvgStyleGradient
{
    char* id;
    char* ref;
    union {
        SvgRadialGradient radial;
        SvgLinearGradient linear;
    };
    Matrix* transform;
    Array<Fill::ColorStop> stops;
    tvg::RGBA color, stopColor;
    SvgGradientFlags flags;
    SvgGradientType type;
    FillSpread spread;
    bool userSpace;

    void clear()
    {
        stops.reset();
        tvg::free(transform);
        tvg::free(ref);
        tvg::free(id);
    }
};

struct SvgStyleFill
{
    SvgPaint paint;
    int opacity;
    SvgFillFlags flags;
    FillRule fillRule;
};

struct SvgStyleStroke
{
    SvgStrokeFlags flags;
    SvgPaint paint;
    int opacity;
    float scale;
    float width;
    float centered;
    float miterlimit;
    SvgDash dash;
    StrokeCap cap;
    StrokeJoin join;
};

struct SvgFilter
{
    uint32_t first, count;  // the range of SvgParserContext::filterFunctions
};

struct SvgFilterFunction
{
    SvgGaussianBlurNode effect;
    char* url;
    SvgNode* node;
};

enum class SvgBaseline : uint8_t
{
    Auto = 0,
    Alphabetic,
    BeforeEdge,
    AfterEdge,
    Central,
    Middle,
    Hanging,
    Mathematical
};

enum class SvgFontBase : uint8_t
{
    None = 0,
    Own,
    Parent
};

enum class SvgFontWeight : int16_t
{
    Invalid = 0,
    Inherit = -1,
    Bolder = -2,
    Lighter = -3,
    Weight100 = 100,
    Weight200 = 200,
    Weight300 = 300,
    Normal = 400,
    Weight500 = 500,
    Weight600 = 600,
    Bold = 700,
    Weight800 = 800,
    Weight900 = 900
};

struct SvgPaintOrder
{
    bool strokeFirst;
    uint8_t markers;  // the position in the order: 1 (first), 2 (between the fill and stroke) or 3 (last)
};

struct SvgStyleProperty
{
    SvgStyleFill fill;
    SvgStyleStroke stroke;
    SvgComposite clipPath;
    SvgComposite mask;
    SvgFilter filter;
    int opacity;
    tvg::RGBA color;
    char* cssClass;
    char* fontFamily;
    float textAnchor;  // 0=start, 0.5=middle, 1=end
    SvgBaseline alignmentBaseline;
    SvgBaseline dominantBaseline;
    SvgFontWeight fontWeight;
    float letterSpacing;
    float wordSpacing;
    float baselineShift;
    float fontSize;  // a negative factor until it is resolved if the size is relative to the parent one
    Point origin, originRatio;
    bool fillBox;
    SvgStyleFlags flags;
    SvgStyleFlags inlineFlags;
    SvgStyleFlags flagsImportance; //indicates the importance of the flag - if set, higher priority is applied (https://drafts.csswg.org/css-cascade-4/#importance)
    uint32_t markers[3];           // 1-based references into SvgParserContext::markers
    tvg::RGBA stopColor;
    uint8_t stopOpacity;
    tvg::RGBA floodColor;
    uint8_t floodOpacity;
    SvgFontBase baselineShiftBase;
    bool curColorSet;
    SvgPaintOrder paintOrder;
    bool hidden;
    FillRule clipRule;
    bool display;
    bool floodCurrent;
    bool filterSRGB;
    bool stopCurrent;
    bool italic;
    bool letterSpacingRelative;
    bool wordSpacingRelative;
    bool overflowHidden;
    SvgMaskType maskType;
    BlendMethod blendMode;
    bool isolate;
    FilterMethod imageRendering;
};

struct SvgNode
{
    SvgNodeType type;
    bool excluded;
    unsigned elementLength;  // zero for a cloned node
    union {
        const SvgNode* source;
        const char* tag;  // borrowed until the CSS cascade completes
    };
    SvgNode* parent;
    Array<SvgNode*> child;
    char *id;
    SvgStyleProperty *style;
    Matrix* transform;
    union {
        SvgGNode g;
        SvgDocNode doc;
        SvgDefsNode defs;
        SvgUseNode use;
        SvgCircleNode circle;
        SvgEllipseNode ellipse;
        SvgPolygonNode polygon;
        SvgPolygonNode polyline;
        SvgRectNode rect;
        SvgPathNode path;
        SvgLineNode line;
        SvgImageNode image;
        SvgMaskNode mask;
        SvgClipNode clip;
        SvgCssStyleNode cssStyle;
        SvgSymbolNode symbol;
        SvgMarkerNode marker;
        SvgTextNode text;
        SvgFilterNode filter;
        SvgGaussianBlurNode gaussianBlur;
        SvgPatternNode pattern;
    } node;
    SvgXmlSpace xmlSpace = SvgXmlSpace::None;
    ~SvgNode();
};

struct SvgParser
{
    SvgNode* node;
    SvgStyleGradient* styleGrad;
    Box global;
    struct
    {
        Point origin;
        bool parsedFx;
        bool parsedFy;
    } gradient;
};

struct SvgNodeIdPair
{
    INLIST_ITEM(SvgNodeIdPair);
    SvgNodeIdPair(SvgNode* n, char* i) : node{n}, id{i} {}
    SvgNode* node;
    char *id;
};

struct FontFace
{
    char* name = nullptr;
    char* src = nullptr;
    tvg::Loader* loader = nullptr;
    SvgFontWeight weight = SvgFontWeight::Normal;
    bool italic = false;
};

enum struct OpenedTagType : uint8_t
{
    Other = 0,
    Style,
    Text
};

struct XmlNamespace
{
    const char* prefix;
    unsigned length, depth;
    bool svg, xlink;
};

struct SvgParserContext
{
    Array<XmlNamespace> namespaces;
    SvgParser* parser = nullptr;
    SvgNode* doc = nullptr;
    SvgNode* def = nullptr; //also used to store nested graphic nodes
    SvgNode* cssStyle = nullptr;
    SvgNode* currentGraphicsNode = nullptr;
    Inlist<SvgNodeIdPair> cloneNodes;
    Array<SvgNodeIdPair> textPaths;
    struct StopRef
    {
        SvgStyleGradient* gradient;
        const char* tag;
        unsigned length;
    };
    Array<StopRef> stopRefs;
    uint64_t patternTiles = 0;
    uint64_t patternCount = 0;
    Array<SvgNode*> stack;
    Array<SvgStyleGradient*> gradients;
    Array<SvgStyleGradient*> gradientStack; //For stops
    Array<SvgNodeIdPair> markers;
    uint32_t markerCount = 0;
    uint32_t markerDepth = 0;
    struct SvgPaintContext* context = nullptr;
    Array<SvgFilterFunction> filterFunctions;
    Array<char*> images;        //embedded images
    Array<FontFace> fonts;

    // TODO: We can remove map and directly use the name instead of id in ThorVG v2
    // TODO: Maybe we can replace this with std::map. Currently, ArrayList seems fast enough.
    Array<AccessorEntity> access;

    OpenedTagType openedTag = OpenedTagType::Other;
    bool accessible;  // allow the Accessor to retain the SVG node names
    const AssetResolver* resolver = nullptr;  // do not free this

    void clear(bool all);
};

#endif
