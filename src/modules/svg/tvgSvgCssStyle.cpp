/*
 * Copyright (c) 2022 - 2026 ThorVG project. All rights reserved.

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

#include "tvgSvgUtil.h"
#include "tvgXmlParser.h"
#include "tvgSvgCssStyle.h"

/************************************************************************/
/* Internal Class Implementation                                        */
/************************************************************************/

static inline bool _isImportanceApplicable(const SvgStyleFlags& toFlagsImportance, SvgStyleFlags fromFlagsImportance, SvgStyleFlags flag)
{
    return !(toFlagsImportance & flag) && (fromFlagsImportance & flag);
}

static void _markCopied(SvgStyleProperty* to, const SvgStyleProperty* from, SvgStyleFlags flag)
{
    to->flags |= flag;
    if (from->flagsImportance & flag) to->flagsImportance |= flag;
}

static bool _cascade(SvgStyleProperty* to, const SvgStyleProperty* from, SvgStyleFlags flag)
{
    if (!(from->flags & flag) || ((to->flags & flag) && !_isImportanceApplicable(to->flagsImportance, from->flagsImportance, flag))) return false;
    _markCopied(to, from, flag);
    return true;
}

static void _replaceOrClearUrl(char** to, const char* from)
{
    tvg::free(*to);
    *to = nullptr;
    svgUtilReplace(to, from);
}

static void _copyStyle(SvgStyleProperty* to, const SvgStyleProperty* from)
{
    if (!from) return;

    auto keep = to->flags;

    //Copy the properties of 'from' only if they were explicitly set (not the default ones).
    if ((from->curColorSet && !(keep & SvgStyleFlags::Color)) ||
        _isImportanceApplicable(to->flagsImportance, from->flagsImportance, SvgStyleFlags::Color)) {
        to->color = from->color;
        to->curColorSet = true;
        _markCopied(to, from, SvgStyleFlags::Color);
    }
    if (_cascade(to, from, SvgStyleFlags::PaintOrder)) to->paintOrder = from->paintOrder;
    if (_cascade(to, from, SvgStyleFlags::Display)) to->display = from->display;
    if (_cascade(to, from, SvgStyleFlags::Visibility)) to->hidden = from->hidden;
    if (_cascade(to, from, SvgStyleFlags::ClipRule)) to->clipRule = from->clipRule;
    for (int i = 0; i < 3; ++i) {
        if (_cascade(to, from, markerFlags[i])) to->markers[i] = from->markers[i];
    }
    //Fill
    if (((from->fill.flags & SvgFillFlags::Paint) && !(keep & SvgStyleFlags::Fill)) ||
        _isImportanceApplicable(to->flagsImportance, from->flagsImportance, SvgStyleFlags::Fill)) {
        to->fill.paint.color = from->fill.paint.color;
        to->fill.paint.none = from->fill.paint.none;
        to->fill.paint.curColor = from->fill.paint.curColor;
        to->fill.paint.context = from->fill.paint.context;
        _replaceOrClearUrl(&to->fill.paint.url, from->fill.paint.url);
        to->fill.flags |= SvgFillFlags::Paint;
        _markCopied(to, from, SvgStyleFlags::Fill);
    }
    if (((from->fill.flags & SvgFillFlags::Opacity) && !(keep & SvgStyleFlags::FillOpacity)) ||
        _isImportanceApplicable(to->flagsImportance, from->flagsImportance, SvgStyleFlags::FillOpacity)) {
        to->fill.opacity = from->fill.opacity;
        to->fill.flags |= SvgFillFlags::Opacity;
        _markCopied(to, from, SvgStyleFlags::FillOpacity);
    }
    if (((from->fill.flags & SvgFillFlags::FillRule) && !(keep & SvgStyleFlags::FillRule)) ||
        _isImportanceApplicable(to->flagsImportance, from->flagsImportance, SvgStyleFlags::FillRule)) {
        to->fill.fillRule = from->fill.fillRule;
        to->fill.flags |= SvgFillFlags::FillRule;
        _markCopied(to, from, SvgStyleFlags::FillRule);
    }
    //Stroke
    if (((from->stroke.flags & SvgStrokeFlags::Paint) && !(keep & SvgStyleFlags::Stroke)) ||
        _isImportanceApplicable(to->flagsImportance, from->flagsImportance, SvgStyleFlags::Stroke)) {
        to->stroke.paint.color = from->stroke.paint.color;
        to->stroke.paint.none = from->stroke.paint.none;
        to->stroke.paint.curColor = from->stroke.paint.curColor;
        to->stroke.paint.context = from->stroke.paint.context;
        _replaceOrClearUrl(&to->stroke.paint.url, from->stroke.paint.url);
        to->stroke.flags |= SvgStrokeFlags::Paint;
        _markCopied(to, from, SvgStyleFlags::Stroke);
    }
    if (((from->stroke.flags & SvgStrokeFlags::Opacity) && !(keep & SvgStyleFlags::StrokeOpacity)) ||
        _isImportanceApplicable(to->flagsImportance, from->flagsImportance, SvgStyleFlags::StrokeOpacity)) {
        to->stroke.opacity = from->stroke.opacity;
        to->stroke.flags |= SvgStrokeFlags::Opacity;
        _markCopied(to, from, SvgStyleFlags::StrokeOpacity);
    }
    if (((from->stroke.flags & SvgStrokeFlags::Width) && !(keep & SvgStyleFlags::StrokeWidth)) ||
        _isImportanceApplicable(to->flagsImportance, from->flagsImportance, SvgStyleFlags::StrokeWidth)) {
        to->stroke.width = from->stroke.width;
        to->stroke.flags |= SvgStrokeFlags::Width;
        _markCopied(to, from, SvgStyleFlags::StrokeWidth);
    }
    if (((from->stroke.flags & SvgStrokeFlags::Dash) && !(keep & SvgStyleFlags::StrokeDashArray)) ||
        _isImportanceApplicable(to->flagsImportance, from->flagsImportance, SvgStyleFlags::StrokeDashArray)) {
        if (from->stroke.flags & SvgStrokeFlags::Dash) {
            to->stroke.dash.array.clear();
            to->stroke.dash.array.reserve(from->stroke.dash.array.count);
            for (auto& p : from->stroke.dash.array) to->stroke.dash.array.push(p);
            to->stroke.flags |= SvgStrokeFlags::Dash;
            _markCopied(to, from, SvgStyleFlags::StrokeDashArray);
        }
    }
    if (((from->stroke.flags & SvgStrokeFlags::Cap) && !(keep & SvgStyleFlags::StrokeLineCap)) ||
        _isImportanceApplicable(to->flagsImportance, from->flagsImportance, SvgStyleFlags::StrokeLineCap)) {
        to->stroke.cap = from->stroke.cap;
        to->stroke.flags |= SvgStrokeFlags::Cap;
        _markCopied(to, from, SvgStyleFlags::StrokeLineCap);
    }
    if (((from->stroke.flags & SvgStrokeFlags::Join) && !(keep & SvgStyleFlags::StrokeLineJoin)) ||
        _isImportanceApplicable(to->flagsImportance, from->flagsImportance, SvgStyleFlags::StrokeLineJoin)) {
        to->stroke.join = from->stroke.join;
        to->stroke.flags |= SvgStrokeFlags::Join;
        _markCopied(to, from, SvgStyleFlags::StrokeLineJoin);
    }
    if (_cascade(to, from, SvgStyleFlags::StrokeDashOffset)) {
        to->stroke.dash.offset = from->stroke.dash.offset;
        to->stroke.flags |= SvgStrokeFlags::DashOffset;
    }
    if ((from->stroke.flags & SvgStrokeFlags::Miterlimit) && _cascade(to, from, SvgStyleFlags::StrokeMiterlimit)) {
        to->stroke.miterlimit = from->stroke.miterlimit;
        to->stroke.flags |= SvgStrokeFlags::Miterlimit;
    }
    //Opacity
    if (_cascade(to, from, SvgStyleFlags::Opacity)) to->opacity = from->opacity;
    if (_cascade(to, from, SvgStyleFlags::BlendMode)) to->blendMode = from->blendMode;
    if (_cascade(to, from, SvgStyleFlags::Isolation)) to->isolate = from->isolate;
    if (_cascade(to, from, SvgStyleFlags::ImageRendering)) to->imageRendering = from->imageRendering;
    if (_cascade(to, from, SvgStyleFlags::TextAnchor)) to->textAnchor = from->textAnchor;
    if (_cascade(to, from, SvgStyleFlags::AlignmentBaseline)) to->alignmentBaseline = from->alignmentBaseline;
    if (_cascade(to, from, SvgStyleFlags::DominantBaseline)) to->dominantBaseline = from->dominantBaseline;
    if (_cascade(to, from, SvgStyleFlags::FloodColor)) {
        to->floodColor = from->floodColor;
        to->floodCurrent = from->floodCurrent;
    }
    if (_cascade(to, from, SvgStyleFlags::FloodOpacity)) to->floodOpacity = from->floodOpacity;
    if (_cascade(to, from, SvgStyleFlags::ColorInterpolationFilters)) to->filterSRGB = from->filterSRGB;
    if (_cascade(to, from, SvgStyleFlags::StopColor)) {
        to->stopColor = from->stopColor;
        to->stopCurrent = from->stopCurrent;
    }
    if (_cascade(to, from, SvgStyleFlags::StopOpacity)) to->stopOpacity = from->stopOpacity;
    if (_cascade(to, from, SvgStyleFlags::BaselineShift)) {
        to->baselineShift = from->baselineShift;
        to->baselineShiftBase = from->baselineShiftBase;
    }
    if (_cascade(to, from, SvgStyleFlags::FontStyle)) to->italic = from->italic;
    if (_cascade(to, from, SvgStyleFlags::FontSize)) to->fontSize = from->fontSize;
    if (_cascade(to, from, SvgStyleFlags::FontFamily)) svgUtilReplace(&to->fontFamily, from->fontFamily);
    if (_cascade(to, from, SvgStyleFlags::FontWeight)) to->fontWeight = from->fontWeight;
    if (_cascade(to, from, SvgStyleFlags::LetterSpacing)) {
        to->letterSpacing = from->letterSpacing;
        to->letterSpacingRelative = from->letterSpacingRelative;
    }
    if (_cascade(to, from, SvgStyleFlags::WordSpacing)) {
        to->wordSpacing = from->wordSpacing;
        to->wordSpacingRelative = from->wordSpacingRelative;
    }
}

static void _applyRule(SvgNode* to, const SvgNode* from)
{
    if (_cascade(to->style, from->style, SvgStyleFlags::Filter)) to->style->filter = from->style->filter;
    if (_cascade(to->style, from->style, SvgStyleFlags::TransformBox)) to->style->fillBox = from->style->fillBox;
    if (_cascade(to->style, from->style, SvgStyleFlags::TransformOrigin)) {
        to->style->origin = from->style->origin;
        to->style->originRatio = from->style->originRatio;
    }
    //Copy matrix attribute
    if (from->transform && _cascade(to->style, from->style, SvgStyleFlags::Transform)) {
        if (!to->transform) to->transform = tvg::malloc<Matrix>(sizeof(Matrix));
        *to->transform = *from->transform;
    }
    //Copy style attribute
    _copyStyle(to->style, from->style);

    if (_cascade(to->style, from->style, SvgStyleFlags::ClipPath)) _replaceOrClearUrl(&to->style->clipPath.url, from->style->clipPath.url);
    if (_cascade(to->style, from->style, SvgStyleFlags::Mask)) _replaceOrClearUrl(&to->style->mask.url, from->style->mask.url);
    if (_cascade(to->style, from->style, SvgStyleFlags::MaskType)) to->style->maskType = from->style->maskType;
    if (_cascade(to->style, from->style, SvgStyleFlags::Overflow)) to->style->overflowHidden = from->style->overflowHidden;
}

static bool _hasWord(const char* list, const char* word, size_t n)
{
    while (*(list = svgUtilSkipWhiteSpace(list, nullptr))) {
        if (!strncmp(list, word, n) && (!list[n] || isspace((unsigned char)list[n]))) return true;
        while (*list && !isspace((unsigned char)*list))
            ++list;
    }
    return false;
}

static bool _equals(const char* value, const char* expected, size_t n)
{
    return strlen(value) == n && !strncmp(value, expected, n);
}

static bool _matches(const SvgNode* node, const char* p, const char* end)
{
    if (!node->elementLength) node = node->source;
    if (!node || p == end) return false;
    while (p < end) {
        auto prefix = *p;
        if (prefix == '*') {
            ++p;
            continue;
        }
        if (prefix == '.' || prefix == '#' || prefix == '[') ++p;
        if (prefix == '[') p = svgUtilSkipWhiteSpace(p, end);
        auto start = p;
        while (p < end && (isalnum((unsigned char)*p) || *p == '-' || *p == '_' || (*p & 0x80)))
            ++p;
        auto n = size_t(p - start);
        if (!n) return false;
        if (prefix == '#') {
            if (!node->id || !_equals(node->id, start, n)) return false;
        } else if (prefix == '.') {
            if (!node->style->cssClass || !_hasWord(node->style->cssClass, start, n)) return false;
        } else if (prefix == '[') {
            struct Attribute
            {
                const char* key;
                size_t n;
                const char* value;
                size_t len;
                bool found;
            } attr{start, n, nullptr, 0, false};
            p = svgUtilSkipWhiteSpace(p, end);
            if (p < end && *p != ']') {
                if (*p++ != '=') return false;
                p = svgUtilSkipWhiteSpace(p, end);
                auto quote = p < end && (*p == '"' || *p == '\'') ? *p++ : '\0';
                attr.value = p;
                while (p < end && (quote ? *p != quote : *p != ']' && !isspace((unsigned char)*p)))
                    ++p;
                attr.len = p - attr.value;
                if (quote && p < end) ++p;
                p = svgUtilSkipWhiteSpace(p, end);
            }
            if (p == end || *p++ != ']') return false;
            auto attrs = xmlFindAttributesTag(node->tag, node->elementLength);
            xmlParseAttributes(attrs, node->tag + node->elementLength - attrs, [](void* data, const char* key, const char* value) {
                    auto a = static_cast<Attribute*>(data);
                    if (_equals(key, a->key, a->n)) a->found = !a->value || _equals(value, a->value, a->len);
                    return true; }, &attr);
            if (!attr.found) return false;
        } else if (node->elementLength < n || strncmp(node->tag, start, n) || (node->elementLength > n && !isspace((unsigned char)node->tag[n]))) return false;
    }
    return true;
}

static bool _matchesSelector(const SvgNode* node, const char* selector)
{
    auto end = selector + strlen(selector);
    auto direct = true;
    const SvgNode* retry = nullptr;
    auto retryEnd = end;
    while (end > selector) {
        auto p = end;
        for (auto attr = false; p > selector && (attr || (!isspace((unsigned char)p[-1]) && p[-1] != '>')); --p) {
            if (p[-1] == ']') attr = true;
            else if (p[-1] == '[') attr = false;
        }
        if (_matches(node, p, end)) {
            if (p == selector) return true;
            if (!direct) {
                retry = node;
                retryEnd = end;
            }
            end = svgUtilUnskipWhiteSpace(p, selector);
            direct = end > selector && end[-1] == '>';
            if (direct) end = svgUtilUnskipWhiteSpace(end - 1, selector);
        } else if (direct) {
            // a chain of child combinators doesn't match here, try it again from the next ancestor
            if (!retry) return false;
            node = retry;
            end = retryEnd;
            direct = false;
        }
        if (!node->parent || node->parent->type == SvgNodeType::Use) return false;
        node = node->parent;
    }
    return false;
}

/************************************************************************/
/* External Class Implementation                                        */
/************************************************************************/

void cssInsertRule(SvgNode* style, SvgNode* rule)
{
    // the counts of the ids, the classes with the attributes and the types, 20 bits for each of the lower two
    auto& weight = rule->node.cssStyle.specificity;
    for (auto p = rule->id; *p; ++p) {
        if (*p == '#') weight += 1ULL << 40;
        else if (*p == '.') weight += 1ULL << 20;
        else if (*p == '[') {
            weight += 1ULL << 20;
            if (!(p = strchr(p, ']'))) break;
        } else if (isalpha((unsigned char)*p) && (p == rule->id || isspace((unsigned char)p[-1]) || p[-1] == '>')) ++weight;
    }
    auto& rules = style->child;
    auto i = rules.count - 1;
    while (i && rules[i - 1]->node.cssStyle.specificity > weight) {
        rules[i] = rules[i - 1];
        --i;
    }
    rules[i] = rule;
}

void cssUpdateStyle(SvgNode* doc, SvgNode* style)
{
    // the rules override the presentation attributes but not the style attribute, the strongest rule is applied first
    auto flags = doc->style->flags;
    doc->style->flags = doc->style->inlineFlags;
    for (auto i = style->child.count; i > 0; --i) {
        auto rule = style->child[i - 1];
        if (rule->type == SvgNodeType::CssStyle && _matchesSelector(doc, rule->id)) _applyRule(doc, rule);
    }
    doc->style->flags |= flags;
    for (auto& p : doc->child) {
        cssUpdateStyle(p, style);
    }
}
