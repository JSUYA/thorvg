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

#include <ctype.h>
#include "tvgStr.h"
#include "tvgXmlParser.h"
#include "tvgSvgUtil.h"


/************************************************************************/
/* Internal Class Implementation                                        */
/************************************************************************/

bool _unsupported(TVG_UNUSED const char* tagAttribute, TVG_UNUSED const char* tagValue)
{
#ifdef THORVG_LOG_ENABLED
    const auto attributesNum = 6;
    const struct
    {
        const char* tag;
        bool tagWildcard; //If true, it is assumed that a wildcard is used after the tag. (ex: tagName*)
        const char* value;
    } attributes[] = {
        {"id", false, nullptr},
        {"data-name", false, nullptr},
        {"overflow", false, "visible"},
        {"version", false, nullptr},
        {"xmlns", true, nullptr},
        {"xml:space", false, nullptr},
    };

    for (unsigned int i = 0; i < attributesNum; ++i) {
        if (tvg::equal(tagAttribute, attributes[i].tag)) {
            if (!attributes[i].value) return false;
            if (tvg::equal(tagValue, attributes[i].value)) return false;
        }
    }
    return true;
#endif
    return false;
}


static const char* _xmlFindWhiteSpace(const char* itr, const char* itrEnd)
{
    for (; itr < itrEnd; itr++) {
        if (isspace((unsigned char)*itr)) break;
    }
    return itr;
}

struct XmlEntity
{
    const char* name;
    uint8_t length;
    char decoded;
};

static constexpr XmlEntity xmlEntities[] = {
    {"&quot;", 6, '"'},
    {"&nbsp;", 6, ' '},
    {"&apos;", 6, '\''},
    {"&amp;", 5, '&'},
    {"&lt;", 4, '<'},
    {"&gt;", 4, '>'},
};

static const XmlEntity* _xmlFindEntity(const char* itr, const char* itrEnd)
{
    for (auto& entity : xmlEntities) {
        if (itrEnd - itr >= entity.length && !memcmp(itr, entity.name, entity.length)) return &entity;
    }
    return nullptr;
}

static bool _xmlEncodeChar(uint32_t code, char*& dst)
{
    if (!code || (code >= 0xd800 && code <= 0xdfff) || code > 0x10ffff) return false;

    if (code < 0x80) *dst++ = char(code);
    else {
        auto count = (code < 0x800) ? 1 : ((code < 0x10000) ? 2 : 3);
        for (auto i = count; i > 0; --i) {
            dst[i] = char(0x80 | (code & 0x3f));
            code >>= 6;
        }
        *dst = char((0xff << (7 - count)) | code);
        dst += count + 1;
    }
    return true;
}

static unsigned _xmlDecodeEntities(const char* itr, const char* itrEnd, char* decoded)
{
    auto len = itrEnd - itr;
    if (len >= 16 && !memchr(itr, '&', len)) {
        memcpy(decoded, itr, len);
        decoded[len] = '\0';
        return len;
    }
    auto dst = decoded;
    while (itr < itrEnd) {
        if (itrEnd - itr >= 4 && itr[0] == '&' && itr[1] == '#') {
            auto hex = itr[2] == 'x';
            auto p = itr + (hex ? 3 : 2);
            uint32_t code = 0;
            for (; p < itrEnd && code <= 0x10ffff && (hex ? isxdigit((unsigned char)*p) : isdigit((unsigned char)*p)); ++p) {
                code = code * (hex ? 16 : 10) + (*p <= '9' ? *p - '0' : tolower(*p) - 'a' + 10);
            }
            if (p < itrEnd && *p == ';' && _xmlEncodeChar(code, dst)) {
                itr = p + 1;
                continue;
            }
        }
        auto entity = (*itr == '&') ? _xmlFindEntity(itr, itrEnd) : nullptr;
        if (!entity) *dst++ = *itr++;
        else {
            *dst++ = entity->decoded;
            itr += entity->length;
        }
    }
    *dst = '\0';
    return dst - decoded;
}

static bool _xmlHasNamespace(const char* itr, const char* itrEnd)
{
    while ((itr = (const char*)memchr(itr, 'x', itrEnd - itr))) {
        if (itrEnd - itr >= 5 && !memcmp(itr, "xmlns", 5)) return true;
        ++itr;
    }
    return false;
}

static const char* _xmlFindStartTag(const char* itr, const char* itrEnd)
{
    return (const char*)memchr(itr, '<', itrEnd - itr);
}

static const char* _xmlFindEndTag(const char* itr, const char* itrEnd)
{
    for (; itr < itrEnd; itr++) {
        if ((*itr == '>') || (*itr == '<')) return itr;
        if ((*itr == '"') || (*itr == '\'')) {
            itr = (const char*)memchr(itr + 1, *itr, itrEnd - itr - 1);
            if (!itr) return nullptr;
        }
    }
    return nullptr;
}


static const char* _xmlFindEndCommentTag(const char* itr, const char* itrEnd)
{
    for (; itr < itrEnd; itr++) {
        if ((*itr == '-') && ((itr + 1 < itrEnd) && (*(itr + 1) == '-')) && ((itr + 2 < itrEnd) && (*(itr + 2) == '>'))) return itr + 2;
    }
    return nullptr;
}


static const char* _xmlFindEndCdataTag(const char* itr, const char* itrEnd)
{
    for (; itr < itrEnd; itr++) {
        if ((*itr == ']') && ((itr + 1 < itrEnd) && (*(itr + 1) == ']')) && ((itr + 2 < itrEnd) && (*(itr + 2) == '>'))) return itr + 2;
    }
    return nullptr;
}


static const char* _xmlFindDoctypeChildEndTag(const char* itr, const char* itrEnd)
{
    for (; itr < itrEnd; itr++) {
        if (*itr == '>') return itr;
    }
    return nullptr;
}


static XMLType _getXMLType(const char* itr, const char* itrEnd, size_t &toff)
{
    toff = 0;
    if (itr[1] == '/') {
        toff = 1;
        return XMLType::Close;
    } else if (itr[1] == '?') {
        toff = 1;
        return XMLType::Processing;
    } else if (itr[1] == '!') {
        if ((itr + sizeof("<!DOCTYPE>") - 1 < itrEnd) && (!memcmp(itr + 2, "DOCTYPE", sizeof("DOCTYPE") - 1)) && ((itr[2 + sizeof("DOCTYPE") - 1] == '>') || (isspace((unsigned char)itr[2 + sizeof("DOCTYPE") - 1])))) {
            toff = sizeof("!DOCTYPE") - 1;
            return XMLType::Doctype;
        } else if ((itr + sizeof("<![CDATA[]]>") - 1 < itrEnd) && (!memcmp(itr + 2, "[CDATA[", sizeof("[CDATA[") - 1))) {
            toff = sizeof("![CDATA[") - 1;
            return XMLType::CData;
        } else if ((itr + sizeof("<!---->") - 1 < itrEnd) && (!memcmp(itr + 2, "--", sizeof("--") - 1))) {
            toff = sizeof("!--") - 1;
            return XMLType::Comment;
        } else if (itr + sizeof("<!>") - 1 < itrEnd) {
            toff = sizeof("!") - 1;
            return XMLType::DoctypeChild;
        }
        return XMLType::Open;
    }
    return XMLType::Open;
}


/************************************************************************/
/* External Class Implementation                                        */
/************************************************************************/

const char* xmlNodeTypeToString(TVG_UNUSED SvgNodeType type)
{
#ifdef THORVG_LOG_ENABLED
    static const char* TYPE_NAMES[] = {
        "Svg",
        "G",
        "Defs",
        "Animation",
        "Arc",
        "Circle",
        "Ellipse",
        "Image",
        "Line",
        "Path",
        "Polygon",
        "Polyline",
        "Rect",
        "Text",
        "TextArea",
        "Tspan",
        "Use",
        "Video",
        "ClipPath",
        "Mask",
        "CssStyle",
        "Symbol",
        "Marker",
        "Viewport",
        "Filter",
        "GaussianBlur",
        "Pattern",
        "Unknown",
    };
    return TYPE_NAMES[(int) type];
#endif
    return nullptr;
}


bool isIgnoreUnsupportedLogElements(TVG_UNUSED const char* tagName)
{
#ifdef THORVG_LOG_ENABLED
    const auto elementsNum = 1;
    const char* const elements[] = { "title" };

    for (unsigned int i = 0; i < elementsNum; ++i) {
        if (!strncmp(tagName, elements[i], strlen(tagName))) {
            return true;
        }
    }
    return false;
#else
    return true;
#endif
}

// the prefix of xlink:href is free to choose, href takes precedence over it
bool xmlIsHref(const SvgParserContext* ctx, const char* key, const char* href)
{
    if (STR_AS(key, "href")) return true;
    if (href) return false;
    auto colon = strchr(key, ':');
    if (!colon || !STR_AS(colon, ":href")) return false;
    for (auto i = ctx->namespaces.count; i > 0; --i) {
        auto& ns = ctx->namespaces[i - 1];
        if (ns.length == colon - key && !memcmp(key, ns.prefix, ns.length)) return ns.xlink;
    }
    return STR_AS(key, "xlink:href");
}

static bool _parseAttributes(const char* buf, unsigned bufLength, xmlAttributeCb func, const void* data, Array<XmlNamespace>* namespaces, unsigned depth)
{
    if (!buf) return false;

    const char *itr = buf, *itrEnd = buf + bufLength;
    char local[256];
    auto tmpBuf = bufLength < sizeof(local) ? local : tvg::malloc<char>(bufLength + 1);

    if (!tmpBuf) return false;

    while (itr < itrEnd) {
        const char* p = svgUtilSkipWhiteSpace(itr, itrEnd);
        const char *key, *keyEnd, *value, *valueEnd;
        char* tval;

        if (p == itrEnd) goto success;

        key = p;
        for (keyEnd = key; keyEnd < itrEnd; keyEnd++) {
            if ((*keyEnd == '=') || (isspace((unsigned char)*keyEnd))) break;
        }
        if (keyEnd == itrEnd) goto error;
        if (keyEnd == key) {  // There is no key. This case is invalid, but explores the following syntax.
            itr = keyEnd + 1;
            continue;
        }

        if (*keyEnd == '=') value = keyEnd + 1;
        else {
            value = (const char*)memchr(keyEnd, '=', itrEnd - keyEnd);
            if (!value) goto error;
            value++;
        }
        value = svgUtilSkipWhiteSpace(value, itrEnd);
        if (value == itrEnd) goto error;

        if ((*value == '"') || (*value == '\'')) {
            valueEnd = (const char*)memchr(value + 1, *value, itrEnd - value - 1);
            if (!valueEnd) goto error;
            value++;
        } else {
            valueEnd = _xmlFindWhiteSpace(value, itrEnd);
        }

        itr = (valueEnd < itrEnd) ? valueEnd + 1 : valueEnd;

        value = svgUtilSkipWhiteSpace(value, valueEnd);
        if (value < valueEnd) valueEnd = svgUtilUnskipWhiteSpace(valueEnd, value);

        if (namespaces && (strncmp(key, "xmlns", 5) || (keyEnd - key > 5 && key[5] != ':'))) continue;
        memcpy(tmpBuf, key, keyEnd - key);
        tmpBuf[keyEnd - key] = '\0';

        tval = tmpBuf + (keyEnd - key) + 1;
        auto decodedLength = _xmlDecodeEntities(value, valueEnd, tval);
        if (decodedLength) {
            auto decodedEnd = svgUtilUnskipWhiteSpace(tval + decodedLength, tval);
            *const_cast<char*>(decodedEnd) = '\0';
            tval = const_cast<char*>(svgUtilSkipWhiteSpace(tval, decodedEnd));
        }

        if (namespaces) {
            if (*tval == '&') continue;  // an entity of the internal subset is not resolved
            auto prefix = keyEnd - key == 5 ? keyEnd : key + 6;
            namespaces->push({prefix, unsigned(keyEnd - prefix), depth, STR_AS(tval, "http://www.w3.org/2000/svg"), STR_AS(tval, "http://www.w3.org/1999/xlink")});
        } else if (!func((void*)data, tmpBuf, tval)) {
            if (_unsupported(tmpBuf, tval)) {
                TVGLOG("SVG", "Unsupported attributes used [Elements type: %s][Id : %s][Attribute: %s][Value: %s]", xmlNodeTypeToString(((SvgParserContext*)data)->parser->node->type), ((SvgParserContext*)data)->parser->node->id ? ((SvgParserContext*)data)->parser->node->id : "NO_ID", tmpBuf, tval ? tval : "NONE");
            }
        }
    }

success:
    if (tmpBuf != local) tvg::free(tmpBuf);
    return true;

error:
    if (tmpBuf != local) tvg::free(tmpBuf);
    return false;
}

bool xmlParseAttributes(const char* buf, unsigned bufLength, xmlAttributeCb func, const void* data)
{
    return _parseAttributes(buf, bufLength, func, data, nullptr, 0);
}

bool xmlParse(const char* buf, unsigned bufLength, bool strip, xmlCb func, SvgParserContext* ctx)
{
    auto& namespaces = ctx->namespaces;
    namespaces.clear();
    unsigned depth = 0, skip = 0;
    const char *itr = buf, *itrEnd = buf + bufLength;

    while (itr < itrEnd) {
        if (itr[0] == '<') {
            //Invalid case
            if (itr + 1 >= itrEnd) return false;

            size_t toff = 0;
            XMLType type = _getXMLType(itr, itrEnd, toff);

            const char* p;
            if (type == XMLType::CData) p = _xmlFindEndCdataTag(itr + 1 + toff, itrEnd);
            else if (type == XMLType::DoctypeChild) p = _xmlFindDoctypeChildEndTag(itr + 1 + toff, itrEnd);
            else if (type == XMLType::Comment) p = _xmlFindEndCommentTag(itr + 1 + toff, itrEnd);
            else p = _xmlFindEndTag(itr + 1 + toff, itrEnd);

            if (p) {
                //Invalid case: '<' nested
                if (*p == '<' && type != XMLType::Doctype) return false;
                const char *start, *end;

                start = itr + 1 + toff;
                end = p;

                switch (type) {
                    case XMLType::Open: {
                        if (p[-1] == '/') {
                            type = XMLType::OpenEmpty;
                            end--;
                        }
                        break;
                    }
                    case XMLType::CData: {
                        if (!memcmp(p - 2, "]]", 2)) end -= 2;
                        break;
                    }
                    case XMLType::Processing: {
                        if (p[-1] == '?') end--;
                        break;
                    }
                    case XMLType::Comment: {
                        if (!memcmp(p - 2, "--", 2)) end -= 2;
                        break;
                    }
                    default: {
                        break;
                    }
                }

                if (strip && (type != XMLType::CData)) {
                    start = svgUtilSkipWhiteSpace(start, end);
                    end = svgUtilUnskipWhiteSpace(end, start);
                }

                auto open = type == XMLType::Open || type == XMLType::OpenEmpty;
                if (open) ++depth;
                if (!skip && (open || type == XMLType::Close)) {
                    auto attrs = xmlFindAttributesTag(start, end - start);
                    if (open && _xmlHasNamespace(attrs, end)) {
                        _parseAttributes(attrs, end - attrs, nullptr, nullptr, &namespaces, depth);
                    }
                    auto colon = static_cast<const char*>(memchr(start, ':', attrs - start));
                    auto len = colon ? unsigned(colon - start) : 0u;
                    auto svg = !colon;
                    for (auto& ns : namespaces) {
                        if (len == ns.length && !memcmp(start, ns.prefix, len)) svg = ns.svg;
                    }
                    if (!svg) skip = depth;
                    else if (colon) start = colon + 1;
                }
                if (!skip && !func(ctx, type, start, (unsigned int)(end - start))) return false;
                if (depth && (type == XMLType::Close || type == XMLType::OpenEmpty)) {
                    if (skip == depth) skip = 0;
                    while (!namespaces.empty() && namespaces.last().depth == depth)
                        namespaces.pop();
                    --depth;
                }

                itr = p + 1;
            } else {
                return false;
            }
        } else {
            const char *p, *end;

            if (strip && ctx->openedTag != OpenedTagType::Text) {
                p = itr;
                p = svgUtilSkipWhiteSpace(p, itrEnd);
                if (p != itr) {
                    if (!func(ctx, XMLType::Ignored, itr, (unsigned int)(p - itr))) return false;
                    itr = p;
                }
            }

            p = _xmlFindStartTag(itr, itrEnd);
            if (!p) p = itrEnd;

            end = p;
            if (strip && ctx->openedTag != OpenedTagType::Text) end = svgUtilUnskipWhiteSpace(end, itr);

            if (!skip && itr != end) {
                auto length = (unsigned int)(end - itr);
                if (memchr(itr, '&', length)) {
                    auto decoded = tvg::malloc<char>(length + 1);
                    if (!decoded) return false;
                    auto decodedLength = _xmlDecodeEntities(itr, end, decoded);
                    auto result = func(ctx, XMLType::Data, decoded, decodedLength);
                    tvg::free(decoded);
                    if (!result) return false;
                } else if (!func(ctx, XMLType::Data, itr, length)) return false;
            }

            if (strip && (end < p) && !func(ctx, XMLType::Ignored, end, (unsigned int)(p - end))) return false;

            itr = p;
        }
    }
    return true;
}

char* xmlRemoveCSSComments(const char* buf, unsigned bufLength)
{
    if (!memchr(buf, '/', bufLength)) return nullptr;

    auto copy = tvg::malloc<char>(bufLength + 1);
    memcpy(copy, buf, bufLength);
    copy[bufLength] = 0;
    auto end = copy + bufLength;
    for (auto p = copy; (p = const_cast<char*>(xmlFindCSS(p, end, "/"))) < end; ++p) {
        if (p[1] != '*') continue;
        auto close = strstr(p + 2, "*/");
        auto next = close ? close + 2 : end;
        memset(p, ' ', next - p);
        p = next - 1;
    }
    return copy;
}

bool xmlParseW3CAttribute(const char* buf, unsigned bufLength, xmlAttributeCb func, const void* data)
{
    if (!buf) return false;

    auto copy = xmlRemoveCSSComments(buf, bufLength);
    if (copy) buf = copy;
    const auto end = buf + bufLength;
    if (buf == end) return true;

    auto kmem = tvg::malloc<char>(end - buf + 1);
    auto vmem = tvg::malloc<char>(end - buf + 1);
    auto key = kmem;
    auto val = vmem;

    do {
        auto sep = (const char*)memchr(buf, ':', end - buf);
        auto next = (const char*)memchr(buf, ';', end - buf);
        for (auto p = buf; next && (p = (const char*)memchr(p, '(', next - p));) {
            p = (const char*)memchr(p, ')', end - p);
            if (!p) break;
            if (p > next) next = (const char*)memchr(p, ';', end - p);
        }
        if (!sep) sep = end;
        if (!next) next = end;

        key[0] = '\0';
        val[0] = '\0';

        if (sep < end && next >= end) {
            memcpy(key, buf, sep - buf);
            key[sep - buf] = '\0';

            memcpy(val, sep + 1, end - sep - 1);
            val[end - sep - 1] = '\0';
        } else if (sep < end && sep < next) {
            memcpy(key, buf, sep - buf);
            key[sep - buf] = '\0';

            memcpy(val, sep + 1, next - sep - 1);
            val[next - sep - 1] = '\0';
        } else if (next < end) {
            memcpy(key, buf, next - buf);
            key[next - buf] = '\0';
        }
        if (key[0]) {
            key = const_cast<char*>(svgUtilSkipWhiteSpace(key, key + strlen(key)));
            key[svgUtilUnskipWhiteSpace(key + strlen(key) , key) - key] = '\0';
            for (auto p = key; *p; ++p)
                *p = tolower((unsigned char)*p);
            val = const_cast<char*>(svgUtilSkipWhiteSpace(val, val + strlen(val)));
            val[svgUtilUnskipWhiteSpace(val + strlen(val) , val) - val] = '\0';

            if (!func((void*)data, key, val)) {
                if (!_unsupported(key, val)) {
                    TVGLOG("SVG", "Unsupported attributes used [Elements type: %s][Id : %s][Attribute: %s][Value: %s]", xmlNodeTypeToString(((SvgParserContext*)data)->parser->node->type), ((SvgParserContext*)data)->parser->node->id ? ((SvgParserContext*)data)->parser->node->id : "NO_ID", key, val ? val : "NONE");
                }
            }
        }
        if (next >= end) break;
        buf = next + 1;
    } while (true);

    tvg::free(copy);
    tvg::free(kmem);
    tvg::free(vmem);

    return true;
}

const char* xmlFindCSS(const char* p, const char* end, const char* delims)
{
    char quote = 0;
    for (; p < end; ++p) {
        if (*p == '\\') ++p;
        else if (quote) {
            if (*p == quote) quote = 0;
        } else if (*p == '\'' || *p == '"') quote = *p;
        else if (*p && strchr(delims, *p)) return p;
    }
    return end;
}

static bool _matchesMedia(const char* query, const char* end)
{
    if (svgUtilSkipWhiteSpace(query, end) == end) return true;
    while (query < end) {
        auto next = (const char*)memchr(query, ',', end - query);
        if (!next) next = end;
        query = svgUtilSkipWhiteSpace(query, next);
        auto len = svgUtilUnskipWhiteSpace(next, query) - query;
        if ((len == 3 && !strncasecmp(query, "all", 3)) || (len == 6 && !strncasecmp(query, "screen", 6))) return true;
        query = next + 1;
    }
    return false;
}

const char* xmlParseCSSAttribute(const char* buf, unsigned bufLength, char** selectors, const char** attrs, unsigned* attrsLength)
{
    auto end = buf + bufLength;
    while (true) {
        auto itr = svgUtilSkipWhiteSpace(buf, end);
        if (itr == end) return nullptr;
        if (*itr == '}') {
            buf = itr + 1;
            continue;
        }

        auto open = xmlFindCSS(itr, end, *itr == '@' ? "{;" : "{");
        if (open == end) return nullptr;
        if (*itr == '@' && strncmp(itr, "@font-face", 10)) {
            buf = open + 1;
            if (*open == ';' || (!strncasecmp(itr, "@media", 6) && _matchesMedia(itr + 6, open))) continue;
            for (auto depth = 1; depth > 0; ++buf) {
                buf = xmlFindCSS(buf, end, "{}");
                if (buf == end) return nullptr;
                depth += *buf == '{' ? 1 : -1;
            }
            continue;
        }

        auto close = xmlFindCSS(open + 1, end, "}");
        *attrs = open + 1;
        *attrsLength = close - *attrs;
        *selectors = duplicate(itr, svgUtilUnskipWhiteSpace(open, itr) - itr);
        return close < end ? close + 1 : end;
    }
}

const char* xmlFindAttributesTag(const char* buf, unsigned bufLength)
{
    const char *itr = buf, *itrEnd = buf + bufLength;

    for (; itr < itrEnd; itr++) {
        if (!isspace((unsigned char)*itr)) {
            //User skip tagname and already gave it the attributes.
            if (*itr == '=') return buf;
        } else {
            return itr;
        }
    }

    return itrEnd;
}
