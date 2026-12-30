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

#include "tvgMath.h" /* to include math.h before cstring */
#include "tvgShape.h"
#include "tvgText.h"
#include "tvgCompressor.h"
#include "tvgFill.h"
#include "tvgStr.h"
#include "tvgShape.h"
#include "tvgLoaderMgr.h"
#include "tvgSvgCommon.h"
#include "tvgSvgBuilder.h"
#include "tvgSvgPath.h"
#include "tvgSvgParser.h"
#include "tvgSvgUtil.h"

/************************************************************************/
/* Internal Class Implementation                                        */
/************************************************************************/

static bool _recognizeShape(const SvgNode* node, Shape* shape, const Box& vBox, Array<uint32_t>* arcJoins = nullptr);
static Paint* _textBuildHelper(SvgParserContext& ctx, const SvgNode* node, const Box& vBox, const string& svgPath);
static Paint* _applyClip(SvgParserContext& ctx, Paint* paint, Paint* content, const SvgNode* node, const SvgNode* clipNode, const Box& vBox, const string& svgPath, const Matrix& transform);
static Scene* _sceneBuildHelper(SvgParserContext& ctx, const SvgNode* node, const Box& vBox, const string& svgPath, bool mask, int depth);
static Paint* _applyPatternProperty(SvgParserContext& ctx, Shape* vg, SvgNode* node, SvgNode* patternNode, const Box& vBox, const string& svgPath, bool stroke);
static Matrix _calculateAspectRatioMatrix(AspectRatioAlign align, AspectRatioMeetOrSlice meetOrSlice, float width, float height, const Box& box);

static inline bool _isGroupType(SvgNodeType type)
{
    if (type == SvgNodeType::Doc || type == SvgNodeType::Marker || type == SvgNodeType::Viewport || type == SvgNodeType::G || type == SvgNodeType::Use || type == SvgNodeType::ClipPath || type == SvgNodeType::Symbol || type == SvgNodeType::Filter) return true;
    return false;
}


//According to: https://www.w3.org/TR/SVG11/coords.html#ObjectBoundingBoxUnits (the last paragraph)
//a stroke width should be ignored for bounding box calculations
static Box _bounds(Paint* paint)
{
    float x, y, w, h;
    if (paint->bounds(&x, &y, &w, &h) != Result::Success) return {};
    return {x, y, w, h};
}

static Box _objectBoundingBox(const Box& ratio, const Box& bounds)
{
    return {bounds.x + ratio.x * bounds.w, bounds.y + ratio.y * bounds.h, ratio.w * bounds.w, ratio.h * bounds.h};
}

static Shape* _rectClip(const Box& box, const Matrix& transform)
{
    auto clip = Shape::gen();
    clip->appendRect(box.x, box.y, box.w, box.h);
    clip->transform(transform);
    return clip;
}

static inline bool _validBox(const Box& b)
{
    return b.w > 0.0f && b.h > 0.0f;
}

static void _transformMultiply(const Matrix* mBBox, Matrix* gradTransf)
{
    gradTransf->e13 = gradTransf->e13 * mBBox->e11 + mBBox->e13;
    gradTransf->e12 *= mBBox->e11;
    gradTransf->e11 *= mBBox->e11;

    gradTransf->e23 = gradTransf->e23 * mBBox->e22 + mBBox->e23;
    gradTransf->e22 *= mBBox->e22;
    gradTransf->e21 *= mBBox->e22;
}

static LinearGradient* _applyLinearGradientProperty(SvgStyleGradient* g, const Box& vBox, const Box& viewport, int opacity)
{
    if (g->stops.empty()) return nullptr;

    Fill::ColorStop* stops;
    auto fillGrad = LinearGradient::gen();
    auto isTransform = (g->transform ? true : false);
    auto& finalTransform = fillGrad->transform();
    if (isTransform) finalTransform = *g->transform;

    if (g->userSpace) {
        fillGrad->linear(g->linear.x1 * (g->linear.isX1Percentage ? vBox.w : viewport.w),
                         g->linear.y1 * (g->linear.isY1Percentage ? vBox.h : viewport.h),
                         g->linear.x2 * (g->linear.isX2Percentage ? vBox.w : viewport.w),
                         g->linear.y2 * (g->linear.isY2Percentage ? vBox.h : viewport.h));
    } else {
        Matrix m = {vBox.w, 0, vBox.x, 0, vBox.h, vBox.y, 0, 0, 1};
        if (isTransform) _transformMultiply(&m, &finalTransform);
        else finalTransform = m;
        fillGrad->linear(g->linear.x1, g->linear.y1, g->linear.x2, g->linear.y2);
    }

    // A non-invertible gradient transform paints nothing, so drop the paint.
    // TODO: inverse() cannot be used here since it fails for certain values; it should be improved.
    auto det = (double)finalTransform.e11 * (double)finalTransform.e22 - (double)finalTransform.e12 * (double)finalTransform.e21;
    if (fabs(det) <= DBL_EPSILON) {
        delete(fillGrad);
        return nullptr;
    }

    fillGrad->spread(g->spread);

    //Update the stops
    stops = tvg::malloc<Fill::ColorStop>(g->stops.count * sizeof(Fill::ColorStop));
    auto prevOffset = 0.0f;
    for (uint32_t i = 0; i < g->stops.count; ++i) {
        auto colorStop = &g->stops[i];
        //Use premultiplied color
        stops[i].r = colorStop->r;
        stops[i].g = colorStop->g;
        stops[i].b = colorStop->b;
        stops[i].a = static_cast<uint8_t>((colorStop->a * opacity) / 255);
        stops[i].offset = colorStop->offset;
        //check the offset corner cases - refer to: https://svgwg.org/svg2-draft/pservers.html#StopNotes
        if (colorStop->offset < prevOffset) stops[i].offset = prevOffset;
        else if (colorStop->offset > 1) stops[i].offset = 1;
        prevOffset = stops[i].offset;
    }
    fillGrad->colorStops(stops, g->stops.count);
    tvg::free(stops);
    return fillGrad;
}

static RadialGradient* _applyRadialGradientProperty(SvgStyleGradient* g, const Box& vBox, const Box& viewport, int opacity)
{
    if (g->stops.empty()) return nullptr;

    Fill::ColorStop *stops;
    auto fillGrad = RadialGradient::gen();
    auto isTransform = (g->transform ? true : false);
    auto& finalTransform = fillGrad->transform();
    if (isTransform) finalTransform = *g->transform;

    if (g->userSpace) {
        //The radius scaling is done according to the Units section:
        //https://www.w3.org/TR/2015/WD-SVG2-20150915/coords.html
        auto diag = sqrtf(powf(vBox.w, 2.0f) + powf(vBox.h, 2.0f)) / sqrtf(2.0f);
        auto viewportDiag = sqrtf(powf(viewport.w, 2.0f) + powf(viewport.h, 2.0f)) / sqrtf(2.0f);
        fillGrad->radial(g->radial.cx * (g->radial.isCxPercentage ? vBox.w : viewport.w),
                         g->radial.cy * (g->radial.isCyPercentage ? vBox.h : viewport.h),
                         g->radial.r * (g->radial.isRPercentage ? diag : viewportDiag),
                         g->radial.fx * (g->radial.isFxPercentage ? vBox.w : viewport.w),
                         g->radial.fy * (g->radial.isFyPercentage ? vBox.h : viewport.h),
                         g->radial.fr * (g->radial.isFrPercentage ? diag : viewportDiag));
    } else {
        Matrix m = {vBox.w, 0, vBox.x, 0, vBox.h, vBox.y, 0, 0, 1};
        if (isTransform) _transformMultiply(&m, &finalTransform);
        else finalTransform = m;
        fillGrad->radial(g->radial.cx, g->radial.cy, g->radial.r, g->radial.fx, g->radial.fy, g->radial.fr);
    }

    // A non-invertible gradient transform paints nothing, so drop the paint.
    // TODO: inverse() cannot be used here since it fails for certain values; it should be improved.
    auto det = (double)finalTransform.e11 * (double)finalTransform.e22 - (double)finalTransform.e12 * (double)finalTransform.e21;
    if (fabs(det) <= DBL_EPSILON) {
        delete(fillGrad);
        return nullptr;
    }

    fillGrad->spread(g->spread);

    //Update the stops
    stops = tvg::malloc<Fill::ColorStop>(g->stops.count * sizeof(Fill::ColorStop));
    auto prevOffset = 0.0f;
    for (uint32_t i = 0; i < g->stops.count; ++i) {
        auto colorStop = &g->stops[i];
        //Use premultiplied color
        stops[i].r = colorStop->r;
        stops[i].g = colorStop->g;
        stops[i].b = colorStop->b;
        stops[i].a = static_cast<uint8_t>((colorStop->a * opacity) / 255);
        stops[i].offset = colorStop->offset;
        //check the offset corner cases - refer to: https://svgwg.org/svg2-draft/pservers.html#StopNotes
        if (colorStop->offset < prevOffset) stops[i].offset = prevOffset;
        else if (colorStop->offset > 1) stops[i].offset = 1;
        prevOffset = stops[i].offset;
    }
    fillGrad->colorStops(stops, g->stops.count);
    tvg::free(stops);
    return fillGrad;
}


static void _appendRect(Shape* shape, float x, float y, float w, float h, float rx, float ry)
{
    if (w <= 0 || h <= 0) return;
    auto halfW = w * 0.5f;
    auto halfH = h * 0.5f;

    //clamping cornerRadius by minimum size
    if (rx > halfW) rx = halfW;
    if (ry > halfH) ry = halfH;

    if (rx == 0 || ry == 0) {
        to<ShapeImpl>(shape)->grow(5, 4);
        shape->moveTo(x, y);
        shape->lineTo(x + w, y);
        shape->lineTo(x + w, y + h);
        shape->lineTo(x, y + h);
        shape->close();
    } else {
        auto hrx = rx * PATH_KAPPA;
        auto hry = ry * PATH_KAPPA;

        to<ShapeImpl>(shape)->grow(10, 17);
        shape->moveTo(x + rx, y);
        shape->lineTo(x + w - rx, y);
        shape->cubicTo(x + w - rx + hrx, y, x + w, y + ry - hry, x + w, y + ry);
        shape->lineTo(x + w, y + h - ry);
        shape->cubicTo(x + w, y + h - ry + hry, x + w - rx + hrx, y + h, x + w - rx, y + h);
        shape->lineTo(x + rx, y + h);
        shape->cubicTo(x + rx - hrx, y + h, x, y + h - ry + hry, x, y + h - ry);
        shape->lineTo(x, y + ry);
        shape->cubicTo(x, y + ry - hry, x + rx - hrx, y, x + rx, y);
        shape->close();
    }
}


static void _appendCircle(Shape* shape, float cx, float cy, float rx, float ry)
{
    // Resolve unspecified or invalid radii from the other axis (SVG 2).
    if (rx < 0.0f) rx = ry;
    else if (ry < 0.0f) ry = rx;
    if (rx <= 0.0f || ry <= 0.0f) return;

    auto rxKappa = rx * PATH_KAPPA;
    auto ryKappa = ry * PATH_KAPPA;

    to<ShapeImpl>(shape)->grow(6, 13);
    shape->moveTo(cx + rx, cy);
    shape->cubicTo(cx + rx, cy + ryKappa, cx + rxKappa, cy + ry, cx, cy + ry);
    shape->cubicTo(cx - rxKappa, cy + ry, cx - rx, cy + ryKappa, cx - rx, cy);
    shape->cubicTo(cx - rx, cy - ryKappa, cx - rxKappa, cy - ry, cx, cy - ry);
    shape->cubicTo(cx + rxKappa, cy - ry, cx + rx, cy - ryKappa, cx + rx, cy);
    shape->close();
}

// The values alternate between the horizontal and vertical ones.
static void _resolvePercentage(void* geometry, const bool* isPercentage, int count, const Box& vBox)
{
    auto values = static_cast<float*>(geometry);
    for (auto i = 0; i < count; ++i) {
        if (isPercentage[i]) values[i] *= (i & 1) ? vBox.h : vBox.w;
    }
}

static Box _userSpaceBox(Box box, const bool* isPercentage, const Box& vBox)
{
    _resolvePercentage(&box, isPercentage, 4, vBox);
    return box;
}

static Matrix _useTransform(const SvgNode* node, const Box& vBox)
{
    auto use = node->node.use;
    _resolvePercentage(&use, use.isPercentage, 2, vBox);
    return node->transform * Matrix{1, 0, use.x, 0, 1, use.y, 0, 0, 1};
}

static Matrix _nodeTransform(const SvgNode* node, const Box& vBox)
{
    if (node->type == SvgNodeType::Use) return _useTransform(node, vBox);
    return node->transform ? *node->transform : tvg::identity();
}

static Paint* _transformClip(Paint* paint, const Matrix& transform)
{
    // A mask does not follow the transform of its paint, so move both of them in a scene.
    if (paint->mask(nullptr) != MaskMethod::None) {
        auto scene = Scene::gen();
        scene->add(paint);
        paint = scene;
    }
    paint->transform(transform * paint->transform());
    return paint;
}

static Paint* _buildClipChild(SvgParserContext& ctx, SvgNode* node, const Box& vBox, const string& svgPath)
{
    if (!node->style->display) return nullptr;
    if (node->type == SvgNodeType::Text) return _textBuildHelper(ctx, node, vBox, svgPath);

    Paint* paint;
    if (node->type == SvgNodeType::Use) {
        // The SVG standard allows only for 'use' nodes that point directly to a basic shape or a text.
        if (node->child.count != 1 || node->child[0]->type == SvgNodeType::Use) return nullptr;
        paint = _buildClipChild(ctx, node->child[0], vBox, svgPath);
        if (!paint) return nullptr;
        paint = _transformClip(paint, _useTransform(node, vBox));
    } else {
        auto shape = Shape::gen();
        if (node->style->hidden || !_recognizeShape(node, shape, vBox)) {
            Paint::rel(shape);
            return nullptr;
        }
        if (node->transform) shape->transform(*node->transform);
        shape->fillRule(node->style->clipRule);
        shape->fill(255, 255, 255, 255);
        paint = shape;
    }

    // Apply Clip Chaining
    auto clipNode = node->style->clipPath.node;
    if (!clipNode || clipNode->style->clipPath.applying) return paint;
    auto clipped = _applyClip(ctx, paint, paint, node, clipNode, vBox, svgPath, _nodeTransform(node, vBox));
    if (!clipped) Paint::rel(paint);
    return clipped;
}

static float _textAdvance(Text* text)
{
    if (text->length() == 0) return 0.0f;
    auto& fm = to<TextImpl>(text)->fm;
    return fm.size.x / fm.scale;
}

// Paint::bounds() covers the stroke as well, which the object bounding box must ignore.
static void _geometryBounds(Paint* paint, const Matrix& m, BBox& box)
{
    if (paint->type() == Type::Scene) {
        for (auto child : static_cast<Scene*>(paint)->paints())
            _geometryBounds(child, m * child->transform(), box);
        return;
    }

    auto shape = Shape::gen();
    if (paint->type() == Type::Shape) {
        const PathCommand* cmds;
        const Point* pts;
        uint32_t cmdsCnt, ptsCnt;
        static_cast<Shape*>(paint)->path(&cmds, &cmdsCnt, &pts, &ptsCnt);
        shape->appendPath(cmds, cmdsCnt, pts, ptsCnt);
    } else if (paint->type() == Type::Text) {
        auto text = static_cast<Text*>(paint);
        TextMetrics tm;
        if (text->metrics(tm) == Result::Success) shape->appendRect(0.0f, 0.0f, _textAdvance(text), tm.ascent - tm.descent);
    } else {
        auto w = 0.0f, h = 0.0f;
        static_cast<Picture*>(paint)->size(&w, &h);
        shape->appendRect(0.0f, 0.0f, w, h);
    }
    shape->transform(m);

    float x, y, w, h;
    if (shape->bounds(&x, &y, &w, &h) == Result::Success && w < FLT_MAX && h < FLT_MAX) {
        box.min = tvg::min(box.min, {x, y});
        box.max = tvg::max(box.max, {x + w, y + h});
    }
    Paint::rel(shape);
}

static Box _localBounds(Paint* content, const SvgNode* node, const Box& vBox, const Matrix& transform)
{
    if (node->type == SvgNodeType::Image) {
        auto image = node->node.image;
        _resolvePercentage(&image, image.isPercentage, 4, vBox);
        if (image.hasWidth && image.hasHeight) return {image.x, image.y, image.w, image.h};
    }
    BBox box;
    box.init();
    if (content->type() == Type::Shape) _geometryBounds(content, tvg::identity(), box);
    else if (node->type >= SvgNodeType::Circle && node->type <= SvgNodeType::Rect && node->type != SvgNodeType::Image) {
        auto shape = Shape::gen();
        _recognizeShape(node, shape, vBox);
        auto bounds = _bounds(shape);
        Paint::rel(shape);
        return bounds;
    } else {
        Matrix inv;
        if (!inverse(&transform, &inv)) inv = tvg::identity();
        _geometryBounds(content, inv * content->transform(), box);
    }
    if (box.min.x > box.max.x) return {};
    return {box.min.x, box.min.y, box.w(), box.h()};
}

static Matrix _compositionTransform(Paint* content, const SvgNode* node, const SvgNode* compNode, SvgNodeType type, const Box& vBox, const Matrix& transform)
{
    auto m = transform;
    auto userSpace = (type == SvgNodeType::Mask) ? compNode->node.mask.maskContentUserSpace : compNode->node.clip.userSpace;
    if (compNode->transform) m *= *compNode->transform;
    if (!userSpace) {
        auto bbox = _localBounds(content, node, vBox, transform);
        m *= {bbox.w, 0, bbox.x, 0, bbox.h, bbox.y, 0, 0, 1};
    }
    return m;
}

static Paint* _clipperUnion(SvgParserContext& ctx, Paint* content, const SvgNode* node, const SvgNode* clipNode, const Box& vBox, const string& svgPath, const Matrix& transform)
{
    Paint* unionRegion = nullptr;
    Scene* scene = nullptr;
    for (auto& p : clipNode->child) {
        auto clipped = _buildClipChild(ctx, p, vBox, svgPath);
        if (!clipped) continue;
        if (!unionRegion) unionRegion = clipped;
        else {
            if (!scene) {
                scene = Scene::gen();
                scene->add(unionRegion);
                unionRegion = scene;
            }
            scene->add(clipped);
        }
    }

    return unionRegion ? _transformClip(unionRegion, _compositionTransform(content, node, clipNode, SvgNodeType::ClipPath, vBox, transform)) : nullptr;
}

static Paint* _applyClip(SvgParserContext& ctx, Paint* paint, Paint* content, const SvgNode* node, const SvgNode* clipNode, const Box& vBox, const string& svgPath, const Matrix& transform)
{
    clipNode->style->clipPath.applying = true;
    auto region = _clipperUnion(ctx, content, node, clipNode, vBox, svgPath, transform);
    if (!region) {
        clipNode->style->clipPath.applying = false;
        return nullptr;
    }

    paint->mask(region, MaskMethod::Alpha);

    if (auto innerClipNode = clipNode->style->clipPath.node) {
        if (!innerClipNode->style->clipPath.applying) {
            auto scene = Scene::gen();
            scene->add(paint);
            paint = _applyClip(ctx, scene, content, node, innerClipNode, vBox, svgPath, transform);
            if (!paint) {
                scene->opacity(0);
                paint = scene;
            }
        }
    }
    clipNode->style->clipPath.applying = false;
    return paint;
}

static Scene* _applyMask(SvgParserContext& ctx, Paint* content, Scene* target, const SvgNode* node, const SvgNode* maskNode, const Box& vBox, const string& svgPath, const Matrix& transform, bool wrap)
{
    maskNode->style->mask.applying = true;

    Scene* result = target;
    if (auto mask = _sceneBuildHelper(ctx, maskNode, vBox, svgPath, true, 0)) {
        auto& maskData = maskNode->node.mask;
        mask->transform(maskData.maskContentUserSpace ? transform : _compositionTransform(content, node, maskNode, SvgNodeType::Mask, vBox, transform));

        auto box = maskData.userSpace ? _userSpaceBox(maskData.box, maskData.isPercentage, vBox) : _objectBoundingBox(maskData.box, _localBounds(content, node, vBox, transform));
        mask->clip(_rectClip(box, transform));

        if (wrap) {
            auto scene = Scene::gen();
            scene->add(target);
            result = scene;
        }
        result->mask(mask, maskNode->style->maskType == SvgMaskType::Luminance ? MaskMethod::Luma : MaskMethod::Alpha);
    }

    maskNode->style->mask.applying = false;
    return result;
}

static Paint* _applyComposition(SvgParserContext& ctx, Paint* paint, const SvgNode* node, const Box& vBox, const string& svgPath, const Matrix& transform)
{
    auto clipNode = node->style->clipPath.node;
    auto maskNode = node->style->mask.node;
    if (clipNode && clipNode->style->clipPath.applying) clipNode = nullptr;
    if (maskNode && maskNode->style->mask.applying) maskNode = nullptr;

    if (!clipNode && !maskNode) return paint;
    if ((clipNode && clipNode->child.empty()) || (maskNode && maskNode->child.empty())) {
        // The accessor may refer to its content.
        paint->visible(false);
        return paint;
    }

    auto scene = Scene::gen();
    scene->add(paint);

    if (clipNode) {
        auto clipped = _applyClip(ctx, scene, paint, node, clipNode, vBox, svgPath, transform);
        if (!clipped) {
            scene->visible(false);
            return scene;
        }
        scene = static_cast<Scene*>(clipped);
    }

    if (maskNode) scene = _applyMask(ctx, paint, scene, node, maskNode, vBox, svgPath, transform, clipNode != nullptr);

    return scene;
}

struct SvgPaintContext
{
    struct Gradient
    {
        Paint* target;
        Fill* fill;
        bool userSpace;
    };

    SvgPaintContext* previous;
    const SvgStyleProperty* style;
    Box view;
    Array<Gradient> gradients;
    const Matrix* markerTransform;
    Shape* markerSource;

    void resolve(Paint* source, const Matrix& transform)
    {
        if (gradients.empty()) return;
        Matrix map = {}, inv = {};
        inverse(&transform, &inv);
        BBox box;
        box.init();
        _geometryBounds(source, inv * source->transform(), box);
        if (box.max.x > box.min.x && box.max.y > box.min.y) map = {box.w(), 0, box.min.x, 0, box.h(), box.min.y, 0, 0, 1};
        for (auto& g : gradients) {
            auto m = tvg::identity();
            for (auto p = g.target->parent(); p; p = p->parent())
                m = const_cast<Paint*>(p)->transform() * m;
            m *= g.target->transform();
            if (g.target->type() == Type::Text) m *= to<TextImpl>(g.target)->shape->transform();
            if (g.target->parent() && inverse(&m, &inv)) {
                auto& gradient = g.fill->transform();
                gradient = inv * transform * (g.userSpace ? gradient : map * gradient);
            }
            g.target->unref();
        }
    }
};

static void _copyGradients(SvgPaintContext* context, const Paint* from, Paint* copy)
{
    if (from->type() == Type::Scene) {
        auto child = static_cast<Scene*>(copy)->paints().begin();
        for (auto paint : static_cast<const Scene*>(from)->paints())
            _copyGradients(context, paint, *child++);
        return;
    }
    auto shape = [](const Paint* paint) {
        return paint->type() == Type::Text ? to<TextImpl>(paint)->shape : static_cast<const Shape*>(paint);
    };
    for (; context; context = context->previous) {
        for (uint32_t i = 0; i < context->gradients.count; ++i) {
            auto gradient = context->gradients[i];
            if (gradient.target != from) continue;
            gradient.fill = const_cast<Fill*>(gradient.fill == shape(from)->fill() ? shape(copy)->fill() : shape(copy)->strokeFill());
            if (!gradient.fill) continue;
            gradient.target = copy;
            copy->ref();
            context->gradients.push(gradient);
        }
    }
}

struct SvgFilterSource
{
    const SvgNode* filter;
    Paint* paint;
    Matrix transform;
    Box bbox, view, region;
    uint32_t count;
    SvgPaintContext* context;
};

static uint32_t _paintCount(Paint* paint)
{
    uint32_t count = 0;
    auto counter = [](const Paint* paint, void* data) {
        auto& count = *static_cast<uint32_t*>(data);
        const Paint* mask;
        if (paint->mask(&mask) != MaskMethod::None) count += _paintCount(const_cast<Paint*>(mask));
        ++count;
        return true;
    };
    auto accessor = Accessor::gen();
    accessor->set(paint, counter, &count);
    delete (accessor);
    return count;
}

static void _applyEffect(const SvgFilterSource& source, Scene* scene, const SvgGaussianBlurNode& gauss)
{
    auto userSpace = !source.filter || source.filter->node.filter.primitiveUserSpace;
    auto w = userSpace ? 1.0f : source.bbox.w;
    auto h = userSpace ? 1.0f : source.bbox.h;
    auto& m = source.transform;
    auto sigmaX = 1.25f * hypotf(m.e11 * gauss.stdDevX * w, m.e12 * gauss.stdDevY * h);
    auto sigmaY = 1.25f * hypotf(m.e21 * gauss.stdDevX * w, m.e22 * gauss.stdDevY * h);
    if (gauss.type == SvgFilterEffect::DropShadow) {
        auto dx = m.e11 * gauss.dx * w + m.e12 * gauss.dy * h;
        auto dy = m.e21 * gauss.dx * w + m.e22 * gauss.dy * h;
        auto& color = gauss.color;
        scene->add(SceneEffect::DropShadow, color.r, color.g, color.b, int(MULTIPLY(color.a, gauss.opacity)),
                   double(90.0f + rad2deg(atan2f(dy, dx))), double(hypotf(dx, dy)), double(sigmaX), 55);
    } else if (gauss.type == SvgFilterEffect::Fill) {
        scene->add(SceneEffect::Fill, gauss.color.r, gauss.color.g, gauss.color.b, gauss.opacity);
    } else if (tvg::equal(sigmaX, sigmaY)) {
        if (!tvg::zero(sigmaX)) scene->add(SceneEffect::GaussianBlur, double(sigmaX), 0, gauss.edgeModeWrap, 55);
    } else {
        if (!tvg::zero(sigmaX)) scene->add(SceneEffect::GaussianBlur, double(sigmaX), 1, gauss.edgeModeWrap, 55);
        if (!tvg::zero(sigmaY)) scene->add(SceneEffect::GaussianBlur, double(sigmaY), 2, gauss.edgeModeWrap, 55);
    }
}

// The opacity is ignored by a parent with effects and blends the layers of a drop shadow separately, thus it needs a scene of its own.
static Scene* _groupOpacity(Paint* paint, uint8_t opacity)
{
    auto group = Scene::gen();
    group->add(paint);
    group->opacity(opacity);
    auto scene = Scene::gen();
    scene->add(group);
    return scene;
}

static Scene* _filterResult(SvgFilterSource& source, int32_t index, Box& region, int depth);

static Scene* _filterInput(SvgFilterSource& source, int32_t index, Box& region, int depth, bool isolate = false)
{
    auto scene = _filterResult(source, index, region, depth + 1);
    auto& full = source.region;
    if (!scene || (!isolate && region.x == full.x && region.y == full.y && region.w == full.w && region.h == full.h)) return scene;
    scene->clip(_rectClip(region, source.transform));
    auto result = Scene::gen();
    result->add(scene);
    return result;
}

static Scene* _filterResult(SvgFilterSource& source, int32_t index, Box& region, int depth)
{
    constexpr uint32_t COUNT_MAX = 100000;

    region = source.region;
    if (depth > 512 || ++source.count > COUNT_MAX) {
        TVGERR("SVG", "Too many filter inputs - stopped at depth %d! Svg file may be incorrectly formatted.", depth);
        return nullptr;
    }

    if (index <= SvgFilterInput::SourceGraphic) {
        auto paint = source.paint;
        if (paint->parent()) {
            source.count += _paintCount(paint);
            if (source.count > COUNT_MAX) return nullptr;
            paint = paint->duplicate();
            _copyGradients(source.context, source.paint, paint);
        }
        auto scene = Scene::gen();
        scene->add(paint);
        if (index == SvgFilterInput::SourceAlpha) scene->add(SceneEffect::Fill, 0, 0, 0, 255);
        return scene;
    }

    auto node = source.filter->node.filter.content->child[index - 1];
    auto& effect = node->node.gaussianBlur;
    auto userSpace = source.filter->node.filter.primitiveUserSpace;
    Scene* scene = nullptr;

    switch (effect.type) {
        case SvgFilterEffect::Blur:
        case SvgFilterEffect::Fill:
        case SvgFilterEffect::DropShadow: {
            scene = _filterInput(source, effect.input, region, depth);
            if (scene) _applyEffect(source, scene, effect);
            break;
        }
        case SvgFilterEffect::Offset: {
            auto& m = source.transform;
            scene = _filterInput(source, effect.input, region, depth, true);
            if (!scene) break;
            auto dx = effect.dx * (userSpace ? 1.0f : source.bbox.w);
            auto dy = effect.dy * (userSpace ? 1.0f : source.bbox.h);
            scene->translate(dx * m.e11 + dy * m.e12, dx * m.e21 + dy * m.e22);
            break;
        }
        case SvgFilterEffect::Opacity: {
            scene = _filterInput(source, effect.input, region, depth);
            if (scene && effect.opacity < 255) scene = _groupOpacity(scene, effect.opacity);
            break;
        }
        case SvgFilterEffect::Blend: {
            Box box;
            scene = _filterInput(source, effect.input, region, depth);
            auto back = _filterInput(source, effect.input2, box, depth);
            region.add(box);
            if (scene && back) {
                auto top = scene;
                scene = Scene::gen();
                scene->add(back);
                scene->add(top);
                if (effect.blend != BlendMethod::Normal) {
                    top->blend(effect.blend);
                    scene->blend(BlendMethod::Composition);
                }
            } else if (back) scene = back;
            break;
        }
        case SvgFilterEffect::Merge: {
            // Go from the top to the bottom, so that the topmost reference takes the source graphic itself and the others its duplicates.
            Paint* next = nullptr;
            for (auto i = node->child.count; i > 0; --i) {
                if (node->child[i - 1]->type != SvgNodeType::GaussianBlur) continue;
                Box box;
                auto child = _filterInput(source, node->child[i - 1]->node.gaussianBlur.input, box, depth);
                if (i == node->child.count) region = box;
                else region.add(box);
                if (!child) continue;
                if (!scene) scene = Scene::gen();
                scene->add(child, next);
                next = child;
            }
            break;
        }
        default: break;
    }

    if (effect.hasBox[0] || effect.hasBox[1] || effect.hasBox[2] || effect.hasBox[3]) {
        auto box = userSpace ? _userSpaceBox(effect.box, effect.isPercentage, source.view) : _objectBoundingBox(effect.box, source.bbox);
        if (!effect.hasBox[0]) box.x = region.x;
        if (!effect.hasBox[1]) box.y = region.y;
        if (!effect.hasBox[2]) box.w = region.w;
        if (!effect.hasBox[3]) box.h = region.h;
        region = source.region;
        region.intersect(box);
    }

    if (effect.type == SvgFilterEffect::Flood) {
        auto opacity = MULTIPLY(effect.color.a, effect.opacity);
        if (opacity == 0 || !_validBox(region)) return nullptr;
        auto flood = _rectClip(region, source.transform);
        flood->fill(effect.color.r, effect.color.g, effect.color.b, opacity);
        scene = Scene::gen();
        scene->add(flood);
    }
    return scene;
}

static Paint* _applyFilterNode(SvgFilterSource& source, Paint* paint, const SvgNode* node)
{
    auto& filter = node->node.filter;
    source.filter = node;
    source.paint = paint;
    source.count = 0;
    source.region = filter.filterUserSpace ? _userSpaceBox(filter.box, filter.isPercentage, source.view) : _objectBoundingBox(filter.box, source.bbox);

    auto region = source.region;
    auto& results = filter.content->node.filter.results;
    auto scene = results.empty() ? nullptr : _filterResult(source, results.last().output, region, 0);
    if (!scene) {
        paint->visible(false);
        return paint;
    }
    if (!paint->parent()) {
        paint->visible(false);
        scene->add(paint);
    }
    scene->clip(_rectClip(region, source.transform));
    return scene;
}

static Paint* _applyFilter(SvgParserContext& ctx, Paint* paint, const SvgNode* node, const Box& vBox, const Matrix& transform)
{
    auto& filter = node->style->filter;
    if (!filter.count) return paint;
    auto functions = ctx.filterFunctions.data + filter.first;
    auto needsBounds = false;
    for (uint32_t i = 0; i < filter.count; ++i) {
        if (functions[i].effect.type != SvgFilterEffect::Reference) continue;
        if (!functions[i].node) return paint;
        auto& ref = functions[i].node->node.filter;
        if (!ref.filterUserSpace || !ref.primitiveUserSpace) needsBounds = true;
        auto& results = ref.content->node.filter.results;
        if (!results.empty() && results.last().output == SvgFilterInput::Unsupported) return paint;
    }

    SvgFilterSource source = {nullptr, paint, transform, needsBounds ? _localBounds(paint, node, vBox, transform) : Box{}, vBox, {}, 0, ctx.context};
    auto opacity = paint->opacity();
    paint->opacity(255);
    for (uint32_t i = 0; i < filter.count; ++i) {
        auto& effect = functions[i].effect;
        if (effect.type == SvgFilterEffect::Reference) {
            paint = _applyFilterNode(source, paint, functions[i].node);
        } else if (effect.type == SvgFilterEffect::Opacity) {
            paint = _groupOpacity(paint, effect.opacity);
        } else {
            auto scene = Scene::gen();
            scene->add(paint);
            source.filter = nullptr;
            if (effect.curColor) effect.color = node->style->color;
            _applyEffect(source, scene, effect);
            paint = scene;
        }
    }
    return opacity < 255 ? _groupOpacity(paint, opacity) : paint;
}

static Paint* _applyEffects(SvgParserContext& ctx, Paint* paint, const SvgNode* node, const Box& vBox, const string& svgPath, const Matrix& transform)
{
    paint = _applyFilter(ctx, paint, node, vBox, transform);
    paint = _applyComposition(ctx, paint, node, vBox, svgPath, transform);
    if (node->style->blendMode != BlendMethod::Normal) paint->blend(node->style->blendMode);
    return paint;
}

static Fill* _applyGradient(SvgParserContext& ctx, Paint* target, SvgStyleGradient* g, const Box& box, int opacity)
{
    // a context gradient belongs to the outermost element it's passed from, its bounding box is applied by resolve() later
    SvgPaintContext* source = nullptr;
    for (auto context = ctx.context; context; context = context->previous) {
        if (g != context->style->fill.paint.gradient && g != context->style->stroke.paint.gradient) break;
        source = context;
    }
    auto bounds = source ? (g->userSpace ? source->view : Box{0, 0, 1, 1}) : box;
    auto& viewport = ctx.parser->global;
    Fill* fill;
    if (g->type == SvgGradientType::Linear) fill = _applyLinearGradientProperty(g, bounds, viewport, opacity);
    else fill = _applyRadialGradientProperty(g, bounds, viewport, opacity);
    if (fill && source) {
        target->ref();
        source->gradients.push({target, fill, g->userSpace});
    } else if (fill && target->type() == Type::Text) {
        Matrix inv;
        auto m = target->transform() * to<TextImpl>(target)->shape->transform();
        if (inverse(&m, &inv)) fill->transform() = inv * fill->transform();
    }
    return fill;
}

static void _applyDash(const SvgDash& dash, Shape* vg, float scale = 1.0f)
{
    if (dash.array.empty()) return;

    if (scale == 1.0f && !(dash.pathLength > 0.0f)) {
        vg->strokeDash(dash.array.data, dash.array.count, dash.offset);
        return;
    }
    if (dash.pathLength > 0.0f) {
        const PathCommand* cmds;
        const Point* pts;
        uint32_t cmdsCnt, ptsCnt;
        vg->path(&cmds, &cmdsCnt, &pts, &ptsCnt);
        scale = tvg::length(cmds, cmdsCnt, pts, ptsCnt, true) / dash.pathLength;
    }
    Array<float> array(dash.array.count);
    for (auto& p : dash.array)
        array.push(p * scale);
    vg->strokeDash(array.data, array.count, dash.offset * scale);
}

static void _applyStroke(SvgParserContext& ctx, SvgStyleProperty* style, Shape* vg, const Box& vBox, bool mask = false)
{
    auto& paint = style->stroke.paint;
    // must precede the stroke properties, the stroke width doesn't belong to the object bounding box
    auto bbox = paint.gradient && !paint.gradient->userSpace ? _bounds(vg) : vBox;
    vg->strokeWidth(style->stroke.width);
    vg->strokeCap(style->stroke.cap);
    vg->strokeJoin(style->stroke.join);
    vg->strokeMiterlimit(style->stroke.miterlimit);
    _applyDash(style->stroke.dash, vg);
    if (mask) {
        vg->strokeFill(255, 255, 255, 255);
        return;
    }

    if (paint.none || (paint.gradient && paint.gradient->stops.empty())) {
        vg->strokeWidth(0.0f);
        return;
    }
    if (paint.gradient) {
        auto fill = _applyGradient(ctx, vg, paint.gradient, bbox, style->stroke.opacity);
        if (fill) {
            vg->strokeFill(fill);
            return;
        }
    }
    auto color = paint.curColor ? style->color : paint.color;
    if (color.a == 0) vg->strokeWidth(0.0f);
    else vg->strokeFill(color.r, color.g, color.b, MULTIPLY(style->stroke.opacity, color.a));
}

static Scene* _buildMarkers(SvgParserContext& ctx, SvgNode* node, Shape* shape, const Box& vBox, const string& svgPath, const Array<uint32_t>& arcJoins)
{
    auto refs = node->style->markers;
    if ((!refs[0] && !refs[1] && !refs[2]) || ctx.markerDepth >= 16) return nullptr;

    const PathCommand* cmds;
    const Point* pts;
    uint32_t cmdsCnt;
    shape->path(&cmds, &cmdsCnt, &pts, nullptr);
    if (cmdsCnt < 2) return nullptr;

    Scene* scene = nullptr;
    auto draw = [&](int index, Point point, float angle) {
        if (!refs[index] || ctx.markerCount >= 100000) return;
        auto target = ctx.markers[refs[index] - 1].node;
        if (!target) return;
        auto& marker = target->node.marker;
        auto& view = marker.view;
        auto scale = marker.userSpace ? 1.0f : node->style->stroke.width;
        if (marker.applying || view.w <= 0 || view.h <= 0 || scale <= 0) return;

        auto box = view.hasViewBox ? Box{view.vx, view.vy, view.vw, view.vh} : Box{0, 0, view.w, view.h};
        if (!_validBox(box)) return;
        auto fit = _calculateAspectRatioMatrix(view.align, view.meetOrSlice, view.w, view.h, box);
        Matrix m = {scale, 0, point.x, 0, scale, point.y, 0, 0, 1};
        if (index == 0 && marker.reverse) angle += 180.0f;
        tvg::rotate(&m, marker.autoOrient ? angle : marker.angle);
        tvg::translateR(&m, -(Point{view.x, view.y} * fit));

        marker.applying = true;
        ++ctx.markerDepth;
        ++ctx.markerCount;
        auto markerTransform = m * fit;
        SvgPaintContext context{ctx.context, node->style, vBox, {}, &markerTransform, shape};
        ctx.context = &context;
        Paint* item = _sceneBuildHelper(ctx, target, box, svgPath, false, 0);
        ctx.context = context.previous;
        --ctx.markerDepth;
        marker.applying = false;
        item = _transformClip(item, markerTransform);
        context.resolve(shape, tvg::identity());
        if (target->style->overflowHidden) item->clip(_rectClip({0, 0, view.w, view.h}, m));
        if (!scene) scene = Scene::gen();
        scene->add(item);
    };

    auto bisect = [](float incoming, float outgoing) {
        // opposite directions take the bisector on the counterclockwise side of the incoming one
        constexpr auto limit = 180.0f * (1.0f - FLOAT_EPSILON);
        auto delta = outgoing - incoming;
        if (delta >= limit) delta -= 360.0f;
        else if (delta < limit - 360.0f) delta += 360.0f;
        return incoming + delta * 0.5f;
    };
    auto start = *pts++;
    auto point = start;
    auto atStart = [&](const Point& p) {
        return tvg::length(p, start) <= FLOAT_EPSILON * std::max(1.0f, tvg::length(start));
    };
    float incoming = 0, first = 0;
    uint32_t join = 0;
    for (uint32_t i = 1; i < cmdsCnt; ++i) {
        auto cmd = cmds[i];
        if (cmd == PathCommand::MoveTo) {
            draw(1, point, incoming);
            point = start = *pts++;
            continue;
        }
        auto end = (cmd == PathCommand::Close) ? start : pts[cmd == PathCommand::CubicTo ? 2 : 0];
        auto out = end - point;
        auto in = out;
        if (cmd == PathCommand::CubicTo) {
            if (pts[0] != point) out = pts[0] - point;
            else if (pts[1] != point) out = pts[1] - point;
            if (pts[1] != end) in = end - pts[1];
            else if (pts[0] != end) in = end - pts[0];
            pts += 3;
        } else if (cmd == PathCommand::LineTo) ++pts;
        if (cmd == PathCommand::Close && atStart(point)) {
            incoming = first;
            continue;
        }
        auto angle = rad2deg(tvg::atan(out));
        if (cmds[i - 1] == PathCommand::MoveTo) {
            // the start of a closed subpath takes its closing segment into account, find the last point apart from the start
            auto last = pts;
            for (auto j = i + 1; j < cmdsCnt && cmds[j] != PathCommand::MoveTo; ++j) {
                if (cmds[j] == PathCommand::Close) {
                    auto prev = last - 1;
                    while (prev > pts - 1 && atStart(*prev))
                        --prev;
                    if (!atStart(*prev)) angle = bisect(rad2deg(tvg::atan(start - *prev)), angle);
                    break;
                }
                last += cmds[j] == PathCommand::CubicTo ? 3 : 1;
            }
            first = angle;
        } else angle = bisect(incoming, angle);
        if (join < arcJoins.count && arcJoins[join] == i) ++join;
        else draw(i == 1 ? 0 : 1, point, angle);
        incoming = cmd == PathCommand::Close ? first : rad2deg(tvg::atan(in));
        point = end;
    }
    draw(2, point, incoming);
    return scene;
}

static Paint* _applyProperty(SvgParserContext& ctx, SvgNode* node, Shape* vg, const Box& vBox, const string& svgPath, bool clip, const Array<uint32_t>& arcJoins)
{
    SvgStyleProperty* style = node->style;

    if (node->type == SvgNodeType::Doc || !node->style->display) return vg;

    Paint* fillPattern = nullptr;
    //If fill property is nullptr then do nothing
    if (style->fill.paint.none) {
        //Do nothing
    } else if (style->fill.paint.gradient) {
        auto bBox = style->fill.paint.gradient->userSpace ? vBox : _bounds(vg);
        auto fill = _applyGradient(ctx, vg, style->fill.paint.gradient, bBox, style->fill.opacity);
        if (fill) vg->fill(fill);
        else if (!style->fill.paint.gradient->stops.empty()) {
            auto color = style->fill.paint.curColor ? style->color : style->fill.paint.color;
            vg->fill(color.r, color.g, color.b, MULTIPLY(style->fill.opacity, color.a));
        }
    } else if ((fillPattern = _applyPatternProperty(ctx, vg, node, style->fill.paint.pattern, vBox, svgPath, false))) {
        // Drawn along with the shape
    } else if (style->fill.paint.curColor) {
        //Apply the current style color
        vg->fill(style->color.r, style->color.g, style->color.b, MULTIPLY(style->fill.opacity, style->color.a));
    } else {
        //Apply the fill color
        vg->fill(style->fill.paint.color.r, style->fill.paint.color.g, style->fill.paint.color.b, MULTIPLY(style->fill.opacity, style->fill.paint.color.a));
    }

    vg->fillRule(style->fill.fillRule);
    vg->order(style->paintOrder.strokeFirst);
    vg->opacity(style->opacity);

    if (node->type == SvgNodeType::G || node->type == SvgNodeType::Use) {
        if (style->flags & SvgStyleFlags::BlendMode) vg->blend(style->blendMode);
        return vg;
    }

    auto strokePattern = _applyPatternProperty(ctx, vg, node, style->stroke.paint.pattern, vBox, svgPath, true);
    if (!strokePattern) _applyStroke(ctx, style, vg, vBox);

    Paint* content = vg;
    auto markers = _buildMarkers(ctx, node, vg, vBox, svgPath, arcJoins);
    if (markers || fillPattern || strokePattern) {
        auto group = Scene::gen();
        vg->opacity(255);
        auto order = style->paintOrder;
        if (order.markers == 1) group->add(markers);
        if (fillPattern || strokePattern || order.markers == 2) {
            auto fill = fillPattern ? fillPattern : vg;
            auto stroke = strokePattern ? strokePattern : vg;
            if (fill == stroke) {
                stroke = vg->duplicate();
                static_cast<Shape*>(stroke)->fill(0, 0, 0, 0);
                _copyGradients(ctx.context, vg, stroke);
                vg->strokeWidth(0);
            } else if (fillPattern && strokePattern) Paint::rel(vg);
            group->add(order.strokeFirst ? stroke : fill);
            if (order.markers == 2) group->add(markers);
            group->add(order.strokeFirst ? fill : stroke);
        } else group->add(vg);
        if (order.markers == 3) group->add(markers);
        group->opacity(style->opacity);
        content = group;
    }

    //apply transform after the local space shape bbox for gradient acquisition
    if (node->transform && !clip) content->transform(*node->transform);

    return _applyEffects(ctx, content, node, vBox, svgPath, _nodeTransform(node, vBox));
}

static bool _recognizeShape(const SvgNode* node, Shape* shape, const Box& vBox, Array<uint32_t>* arcJoins)
{
    switch (node->type) {
        case SvgNodeType::Path: {
            if (node->node.path.path) {
                if (!svgPathToShape(node->node.path.path, to<ShapeImpl>(shape)->rs.path, arcJoins)) {
                    TVGERR("SVG", "Invalid path information.");
                    return false;
                }
            }
            break;
        }
        case SvgNodeType::Ellipse: {
            auto ellipse = node->node.ellipse;
            _resolvePercentage(&ellipse, ellipse.isPercentage, 4, vBox);
            _appendCircle(shape, ellipse.cx, ellipse.cy, ellipse.rx, ellipse.ry);
            break;
        }
        case SvgNodeType::Polygon: {
            if (node->node.polygon.pts.count < 2) break;
            auto pts = node->node.polygon.pts.begin();
            shape->moveTo(pts[0], pts[1]);
            for (pts += 2; pts < node->node.polygon.pts.end(); pts += 2) {
                shape->lineTo(pts[0], pts[1]);
            }
            shape->close();
            break;
        }
        case SvgNodeType::Polyline: {
            if (node->node.polyline.pts.count < 2) break;
            auto pts = node->node.polyline.pts.begin();
            shape->moveTo(pts[0], pts[1]);
            for (pts += 2; pts < node->node.polyline.pts.end(); pts += 2) {
                shape->lineTo(pts[0], pts[1]);
            }
            break;
        }
        case SvgNodeType::Circle: {
            auto circle = node->node.circle;
            _resolvePercentage(&circle, circle.isPercentage, 2, vBox);
            if (circle.isPercentage[2]) circle.r *= tvg::length({vBox.w, vBox.h}) / sqrtf(2.0f);
            _appendCircle(shape, circle.cx, circle.cy, circle.r, circle.r);
            break;
        }
        case SvgNodeType::Rect: {
            auto rect = node->node.rect;
            _resolvePercentage(&rect, rect.isPercentage, 6, vBox);
            if (!rect.hasRx) rect.rx = rect.ry;
            if (!rect.hasRy) rect.ry = rect.rx;
            _appendRect(shape, rect.x, rect.y, rect.w, rect.h, rect.rx, rect.ry);
            break;
        }
        case SvgNodeType::Line: {
            auto line = node->node.line;
            _resolvePercentage(&line, line.isPercentage, 4, vBox);
            shape->moveTo(line.x1, line.y1);
            shape->lineTo(line.x2, line.y2);
            break;
        }
        default: {
            return false;
        }
    }
    return true;
}

static Paint* _shapeBuildHelper(SvgParserContext& ctx, SvgNode* node, const Box& vBox, const string& svgPath)
{
    auto shape = Shape::gen();
    Array<uint32_t> arcJoins;
    if (!_recognizeShape(node, shape, vBox, node->style->markers[1] ? &arcJoins : nullptr)) {
        Paint::rel(shape);
        return nullptr;
    }
    // Resolve the reference box before adding the stroke, separately for each instance.
    auto transform = node->transform;
    Matrix adjusted;
    if (transform && node->style->fillBox && (node->style->flags & SvgStyleFlags::TransformOrigin)) {
        auto box = _bounds(shape);
        auto ratio = node->style->originRatio;
        Point origin = {box.x + (ratio.x ? ratio.x * box.w : node->style->origin.x), box.y + (ratio.y ? ratio.y * box.h : node->style->origin.y)};
        adjusted = *transform;
        translate(&adjusted, origin);
        translateR(&adjusted, -origin);
        node->transform = &adjusted;
    }
    auto paint = _applyProperty(ctx, node, shape, vBox, svgPath, false, arcJoins);
    node->transform = transform;
    return paint;
}

static Paint* _imageBuildHelper(SvgParserContext& ctx, SvgNode* node, const Box& vBox, const string& svgPath)
{
    if (!node->node.image.href || !strlen(node->node.image.href)) return nullptr;

    auto picture = Picture::gen();

    auto href = node->node.image.href;
    if (!strncmp(href, "data:", sizeof("data:") - 1)) {
        href += sizeof("data:") - 1;
        char* decoded = nullptr;
        size_t size;
        auto mimetype = svgParseImageDataUri(href, &decoded, size);
        if (!mimetype || picture->load(decoded, size, mimetype) != Result::Success) {
            Paint::rel(picture);
            tvg::free(decoded);
            return nullptr;
        }
        ctx.images.push(decoded);
    } else {
        if (!strncmp(href, "file://", sizeof("file://") - 1)) href += sizeof("file://") - 1;
        //TODO: protect against recursive svg image loading
        //Temporarily disable embedded svg:
        const char *dot = strrchr(href, '.');
        auto svg = dot && !strncasecmp(dot, ".svg", 4);
        string imagePath = href;
        auto url = !strncasecmp(href, "https://", 8) || !strncasecmp(href, "http://", 7);
        if (!url && strncmp(href, "/", 1)) {
            auto last = svgPath.find_last_of("/");
            imagePath = svgPath.substr(0, (last == string::npos ? 0 : last + 1)) + imagePath;
        }
        auto resolver = ctx.resolver;
        auto valid = resolver && !resolver->fallback && resolver->func(picture, imagePath.c_str(), resolver->data);
        if (!valid && !svg && !url) valid = (picture->load(imagePath.c_str()) == Result::Success);
        if (!valid && resolver && resolver->fallback) valid = resolver->func(picture, imagePath.c_str(), resolver->data);
        if (!valid) {
            if (svg) TVGLOG("SVG", "Embedded svg file is disabled.");
            Paint::rel(picture);
            return nullptr;
        }
    }

    float w, h;
    auto image = node->node.image;
    _resolvePercentage(&image, image.isPercentage, 4, vBox);
    if (picture->size(&w, &h) != Result::Success || w <= 0 || h <= 0 || (image.hasWidth && image.w <= 0) || (image.hasHeight && image.h <= 0)) {
        Paint::rel(picture);
        return nullptr;
    }
    auto width = image.hasWidth ? image.w : (image.hasHeight ? image.h * w / h : w);
    auto height = image.hasHeight ? image.h : width * h / w;
    auto fit = _calculateAspectRatioMatrix(image.align, image.meetOrSlice, width, height, {0, 0, w, h});
    auto position = node->transform * Matrix{1, 0, image.x, 0, 1, image.y, 0, 0, 1};
    picture->transform(position * fit);
    picture->filter(node->style->imageRendering);
    picture->opacity(node->style->opacity);
    Paint* content = picture;
    if (image.meetOrSlice == AspectRatioMeetOrSlice::Slice && image.align != AspectRatioAlign::None) {
        auto layer = Scene::gen();
        layer->add(picture);
        layer->clip(_rectClip({0, 0, width, height}, position));
        content = layer;
    }
    return _applyEffects(ctx, content, node, vBox, svgPath, _nodeTransform(node, vBox));
}


static Matrix _calculateAspectRatioMatrix(AspectRatioAlign align, AspectRatioMeetOrSlice meetOrSlice, float width, float height, const Box& box)
{
    auto sx = width / box.w;
    auto sy = height / box.h;
    auto tvx = box.x * sx;
    auto tvy = box.y * sy;

    if (align == AspectRatioAlign::None) return {sx, 0, -tvx, 0, sy, -tvy, 0, 0, 1};

    //Scale
    if (meetOrSlice == AspectRatioMeetOrSlice::Meet) {
        if (sx < sy) sy = sx;
        else sx = sy;
    } else {
        if (sx < sy) sx = sy;
        else sy = sx;
    }

    //Align
    tvx = box.x * sx;
    tvy = box.y * sy;
    auto tvw = box.w * sx;
    auto tvh = box.h * sy;

    switch (align) {
        case AspectRatioAlign::XMinYMin: {
            break;
        }
        case AspectRatioAlign::XMidYMin: {
            tvx -= (width - tvw) * 0.5f;
            break;
        }
        case AspectRatioAlign::XMaxYMin: {
            tvx -= width - tvw;
            break;
        }
        case AspectRatioAlign::XMinYMid: {
            tvy -= (height - tvh) * 0.5f;
            break;
        }
        case AspectRatioAlign::XMidYMid: {
            tvx -= (width - tvw) * 0.5f;
            tvy -= (height - tvh) * 0.5f;
            break;
        }
        case AspectRatioAlign::XMaxYMid: {
            tvx -= width - tvw;
            tvy -= (height - tvh) * 0.5f;
            break;
        }
        case AspectRatioAlign::XMinYMax: {
            tvy -= height - tvh;
            break;
        }
        case AspectRatioAlign::XMidYMax: {
            tvx -= (width - tvw) * 0.5f;
            tvy -= height - tvh;
            break;
        }
        case AspectRatioAlign::XMaxYMax: {
            tvx -= width - tvw;
            tvy -= height - tvh;
            break;
        }
        default: {
            break;
        }
    }

    return {sx, 0, -tvx, 0, sy, -tvy, 0, 0, 1};
}

static SvgSymbolNode _symbolGeometry(SvgSymbolNode symbol, const SvgNode* node, const Box& vBox)
{
    _resolvePercentage(&symbol, symbol.isPercentage, 4, vBox);
    if (node->type == SvgNodeType::Use) {
        auto use = node->node.use;
        _resolvePercentage(&use, use.isPercentage, 4, vBox);
        if (use.isWidthSet) symbol.w = use.w;
        if (use.isHeightSet) symbol.h = use.h;
    }
    if (!symbol.hasViewBox) symbol.vx = symbol.vy = 0.0f;
    return symbol;
}

static Matrix _symbolTransform(const SvgNode* node, Box& vBox)
{
    auto mUseTransform = _useTransform(node, vBox);
    auto symbol = _symbolGeometry(node->node.use.symbol->node.symbol, node, vBox);
    auto width = symbol.w;
    auto height = symbol.h;
    auto vw = (symbol.hasViewBox ? symbol.vw : width);
    auto vh = (symbol.hasViewBox ? symbol.vh : height);
    vBox = {symbol.vx, symbol.vy, vw, vh};

    auto mViewBox = tvg::identity();
    if ((!tvg::equal(width, vw) || !tvg::equal(height, vh)) && vw > 0 && vh > 0) {
        mViewBox = _calculateAspectRatioMatrix(symbol.align, symbol.meetOrSlice, width, height, vBox);
    } else if (!tvg::zero(symbol.vx) || !tvg::zero(symbol.vy)) {
        mViewBox = {1, 0, -symbol.vx, 0, 1, -symbol.vy, 0, 0, 1};
    }

    // mSceneTransform = mUseTransform * mSymbolTransform * mViewBox
    Matrix mSceneTransform = mViewBox;
    if (node->node.use.symbol->transform) {
        mSceneTransform = *node->node.use.symbol->transform * mViewBox;
    }
    if (width <= 0.0f || height <= 0.0f) vBox = {};
    return mUseTransform * mSceneTransform;
}

static Scene* _useBuildHelper(SvgParserContext& ctx, const SvgNode* node, const Box& vBox, const string& svgPath, int depth)
{
    SvgPaintContext context{ctx.context, node->style, vBox, {}, nullptr, nullptr};
    ctx.context = &context;
    auto scene = _sceneBuildHelper(ctx, node, vBox, svgPath, false, depth + 1);
    ctx.context = context.previous;
    context.resolve(scene, _useTransform(node, vBox));

    if (node->node.use.symbol) {
        if (node->node.use.symbol->style->overflowHidden) {
            auto symbol = _symbolGeometry(node->node.use.symbol->node.symbol, node, vBox);
            auto viewBoxClip = Shape::gen();
            viewBoxClip->appendRect(0, 0, symbol.w, symbol.h);

            // mClipTransform = mUseTransform * mSymbolTransform
            Matrix mClipTransform = _useTransform(node, vBox);
            if (node->node.use.symbol->transform) {
                mClipTransform = mClipTransform * *node->node.use.symbol->transform;
            }
            viewBoxClip->transform(mClipTransform);

            auto clippingLayer = Scene::gen();
            clippingLayer->clip(viewBoxClip);
            clippingLayer->add(scene);
            return clippingLayer;
        }
        return scene;
    }

    return scene;
}

static SvgPaint _contextPaint(const SvgPaintContext* context, SvgPaint paint)
{
    if (paint.context == SvgContextPaint::None) return paint;
    if (context) return paint.context == SvgContextPaint::Fill ? context->style->fill.paint : context->style->stroke.paint;
    paint.none = true;
    return paint;
}

// Text::outline() covers a solid color only, thus use the stroke of the glyph shape which is in the font units.
static void _applyTextStroke(SvgParserContext& ctx, const SvgStyleProperty* style, const SvgPaint& paint, Text* text, const Box& bbox)
{
    if (text->length() == 0) return;

    auto impl = to<TextImpl>(text);
    auto shape = impl->shape;
    auto scale = impl->fm.scale;
    auto& stroke = style->stroke;
    shape->strokeWidth(stroke.width * scale);
    shape->strokeCap(stroke.cap);
    shape->strokeJoin(stroke.join);
    shape->strokeMiterlimit(stroke.miterlimit);
    shape->order(style->paintOrder.strokeFirst);
    _applyDash(stroke.dash, shape, scale);

    if (paint.gradient) {
        if (auto fill = _applyGradient(ctx, text, paint.gradient, bbox, stroke.opacity)) {
            shape->strokeFill(fill);
            return;
        }
    }
    auto& color = paint.curColor ? style->color : paint.color;
    shape->strokeFill(color.r, color.g, color.b, MULTIPLY(stroke.opacity, color.a));
}

static void _applyTextFill(SvgParserContext& ctx, SvgStyleProperty* style, Text* text, const Box& vBox, const Box& bbox, bool bold)
{
    auto outline = _contextPaint(ctx.context, style->stroke.paint);
    auto stroke = !outline.none && !outline.pattern && style->stroke.width > 0.0f;
    // If fill property is nullptr then do nothing
    auto paint = _contextPaint(ctx.context, style->fill.paint);
    if (paint.none) {
        //Do nothing
    } else if (paint.gradient) {
        // Text::fill() scales the points to the font units, but not those of a duplicate, thus fill the glyph shape without it
        to<ShapeImpl>(to<TextImpl>(text)->shape)->rs.fill = _applyGradient(ctx, text, paint.gradient, paint.gradient->userSpace ? vBox : bbox, style->fill.opacity);
    } else if (!paint.pattern) {
        const auto& color = paint.curColor ? style->color : paint.color;
        auto opacity = MULTIPLY(style->fill.opacity, color.a);
        if (stroke) to<TextImpl>(text)->shape->fill(color.r, color.g, color.b, opacity);
        else {
            text->fill(color.r, color.g, color.b);
            if (!bold && style->fontWeight >= SvgFontWeight::Weight600) text->outline(style->fontSize * 0.03f, color.r, color.g, color.b);
            text->opacity(opacity);
        }
    }
    if (stroke) _applyTextStroke(ctx, style, outline, text, outline.gradient && outline.gradient->userSpace ? vBox : bbox);
    if (style->hidden) text->opacity(0);
}

static void _processText(const SvgNode* node, SvgXmlSpace xmlSpace, char*& trail)
{
    if (node->xmlSpace != SvgXmlSpace::None) xmlSpace = node->xmlSpace;

    if (auto src = node->node.text.text) {
        auto dst = src;
        for (; *src; ++src) {
            auto space = isspace((unsigned char)*src);
            auto collapsible = space && xmlSpace != SvgXmlSpace::Preserve;
            if (collapsible && trail) continue;
            trail = collapsible ? dst : nullptr;
            *dst++ = space ? ' ' : *src;
        }
        *dst = '\0';
    }
    for (auto child : node->child) {
        if (child->type == SvgNodeType::Tspan && child->style->display) _processText(child, xmlSpace, trail);
    }
}

static SvgBaseline _effectiveBaseline(const SvgStyleProperty* style)
{
    if (style->alignmentBaseline != SvgBaseline::Auto) return style->alignmentBaseline;
    return style->dominantBaseline;
}

static void _applyTextBaseline(Text* text, SvgBaseline baseline, Matrix& transform)
{
    if (baseline == SvgBaseline::Auto || baseline == SvgBaseline::Alphabetic) return;

    TextMetrics tm;
    if (text->metrics(tm) != Result::Success) return;  // ascent > 0, descent < 0

    auto shift = 0.0f;
    // baseline geometry: https://www.w3.org/TR/css-inline-3/#baseline-types
    // hanging/mathematical are synthesized from the ascent when the font provides no baseline table,
    // see https://www.w3.org/TR/css-inline-3/#baseline-synthesis-fonts
    switch (baseline) {
        case SvgBaseline::BeforeEdge: shift = tm.ascent; break;
        case SvgBaseline::AfterEdge: shift = tm.descent; break;
        case SvgBaseline::Central: shift = 0.5f * (tm.ascent + tm.descent); break;
        case SvgBaseline::Middle: {  // half the x-height (top extent of 'x')
            GlyphMetrics gm;
            if (text->metrics("x", gm) == Result::Success && gm.max.y > 0.0f) shift = 0.5f * gm.max.y;
            else shift = 0.27f * tm.ascent;  // fallback when the 'x' glyph is missing
            break;
        }
        case SvgBaseline::Hanging: shift = 0.8f * tm.ascent; break;
        case SvgBaseline::Mathematical: shift = 0.5f * tm.ascent; break;
        default: return;
    }

    translateR(&transform, {0.0f, shift});
    text->transform(transform);
}

// the i-th closest weight in hundreds, see https://www.w3.org/TR/css-fonts-3/#font-style-matching
static int _closestWeight(int weight, int i)
{
    if (weight > 5) return i <= 9 - weight ? weight + i : 9 - i;
    if (weight == 4) {
        if (i < 2) return 4 + i;
        weight = 5;
    }
    return i < weight ? weight - i : i + 1;
}

static string _compact(const char* family)
{
    string name;
    for (; *family; ++family) {
        if (*family != ' ') name += *family;
    }
    return name;
}

// fonts are registered by their file names, such as NotoSans-BoldItalic
static string _faceName(const string& family, int weight, bool italic)
{
    static constexpr const char* weights[] = {"", "Thin", "ExtraLight", "Light", "Regular", "Medium", "SemiBold", "Bold", "ExtraBold", "Black"};
    auto name = family + '-';
    if (weight != 4 || !italic) name += weights[weight];
    if (italic) name += "Italic";
    return name;
}

static bool _applyFontFamily(Text* text, const SvgStyleProperty* style, bool& bold, bool& italic)
{
    const char* p = style->fontFamily;
    if (!p) return false;
    auto weight = static_cast<int>(style->fontWeight) / 100;
    Array<char> name(strlen(p) + 1);
    do {
        auto start = svgUtilSkipWhiteSpace(p, nullptr);
        p = svgParseFontFamily(start, name.data);
        if (!p) return false;
        if (weight == 4 && !style->italic && *name.data && text->font(name.data) == Result::Success) {
            bold = italic = false;
            return true;
        }
        auto compact = _compact(name.data);
        if (compact.empty()) continue;
        for (int i = 0; i < 18; ++i) {
            auto w = _closestWeight(weight, i % 9);
            bold = w > 5;
            italic = (i < 9) == style->italic;
            if (w == 4 && !italic) {
                if (i && text->font(name.data) == Result::Success) return true;
                // A registered alias may retain the spaces collapsed by CSS.
                string raw(start, p - start);
                if (raw != name.data && text->font(raw.c_str()) == Result::Success) return true;
                if (compact != name.data && text->font(compact.c_str()) == Result::Success) return true;
            }
            if (text->font(_faceName(compact, w, italic).c_str()) == Result::Success) return true;
        }
    } while (*p++ == ',');
    return false;
}

static Text* _buildText(const char* utf8, const Point& pos, const SvgNode* node, bool& bold)
{
    if (node->style->fontSize <= 0.0f) return nullptr;

    auto text = Text::gen();

    //TODO: handle def values of font and size as used in a system?
    auto size = node->style->fontSize * 0.75f;  // 1 pt = 1/72; 1 in = 96 px; -> 72/96 = 0.75
    bool italic;
    if (!_applyFontFamily(text, node->style, bold, italic)) {
        bold = italic = false;
        text->font(nullptr);         //fallback to any available font
    }
    text->size(size);
    if (!italic && node->style->italic) text->italic();

    text->text(utf8);

    TextMetrics tm;
    text->metrics(tm);
    Matrix textTransform = {1, 0, pos.x, 0, 1, pos.y - tm.ascent, 0, 0, 1};
    text->transform(textTransform);

    _applyTextBaseline(text, _effectiveBaseline(node->style), textTransform);

    return text;
}

static float _applySpacing(Text* text, float letterSpacing, float& last, float& scale)
{
    GlyphMetrics gm = {};
    auto utf8 = text->text();
    for (auto p = utf8 + strlen(utf8); p > utf8;) {
        if ((*--p & 0xc0) != 0x80 && text->metrics(p, gm) == Result::Success) break;
    }

    last = gm.advance;
    scale = 1.0f;
    auto length = text->length();
    if (length == 0) return 0.0f;
    auto advance = _textAdvance(text);
    auto spacing = letterSpacing * (length - 1);

    // Text::spacing() scales advances, so match the origin of the last glyph.
    auto origin = advance - gm.advance;
    if (spacing != 0.0f && origin > 0.0f) {
        scale = std::max(0.0f, 1.0f + spacing / origin);
        text->spacing(scale, 1.0f);
    }
    return advance + spacing;
}

struct SvgTextLayout
{
    struct Run
    {
        const SvgNode* node;
        Text* text;
        bool bold;
        float spacing;
    };

    Array<Run> runs;
    uint32_t chunk = 0;
    uint32_t current = 0;
    float gap = 0.0f;
    float last = 0.0f;
    Point pos = {};

    void position(const float* p)
    {
        if (p[0] != FLT_MAX || p[1] != FLT_MAX) anchor();
        if (p[0] != FLT_MAX) pos.x = p[0];
        if (p[1] != FLT_MAX) pos.y = p[1];
        pos += Point{p[2], p[3]};
    }

    void anchor()
    {
        if (chunk == runs.count) return;
        auto shift = runs[chunk].node->style->textAnchor * (runs[chunk].text->transform().e13 + gap - pos.x);
        for (; chunk < runs.count; ++chunk)
            runs[chunk].text->transform().e13 += shift;
    }
};

static void _layoutText(const SvgNode* node, const Box& vBox, SvgTextLayout& layout, float shift, int depth)
{
    if (depth > 2192) {
        TVGERR("SVG", "Infinite recursive call - stopped after %d calls! Svg file may be incorrectly formatted.", depth);
        return;
    }
    const auto& run = node->node.text;
    float pos[] = {run.x, run.y, run.dx, run.dy, run.textLength};
    _resolvePercentage(pos, run.isPercentage, 5, vBox);
    if ((run.text && *run.text) || !node->child.empty()) {
        layout.position(pos);
    }
    auto style = node->style;
    if (style->baselineShiftBase == SvgFontBase::None) shift += style->baselineShift;
    else shift += style->baselineShift * (style->baselineShiftBase == SvgFontBase::Own ? style : node->parent->style)->fontSize;

    auto first = layout.runs.count;
    auto begin = layout.pos.x;
    // shortcut: keep textLength in one chunk until length adjustment spans anchored chunks.
    auto count = pos[4] > 0.0f ? 0u : run.positions.count;
    uint32_t index = 0;
    for (auto word = run.text; word && *word;) {
        if (index && index <= count) {
            auto position = run.positions[index - 1];
            _resolvePercentage(position.values, position.isPercentage, 4, vBox);
            layout.position(position.values);
        }
        char* next;
        if (index++ < count) {
            next = word + 1;
            while ((*next & 0xc0) == 0x80) ++next;
        } else {
            auto space = style->wordSpacing != 0.0f ? strchr(word, ' ') : nullptr;
            next = space ? space + 1 : word + strlen(word);
        }
        auto end = *next;
        *next = '\0';
        bool bold;
        if (auto text = _buildText(word, {layout.pos.x, layout.pos.y - shift}, node, bold)) {
            float spacing;
            layout.pos.x += _applySpacing(text, style->letterSpacing, layout.last, spacing);
            layout.gap = style->letterSpacing + (next[-1] == ' ' ? style->wordSpacing : 0.0f);
            layout.pos.x += layout.gap;
            layout.runs.push({node, text, bold, spacing});
        }
        *next = end;
        word = next;
    }
    for (auto child : node->child) {
        if (child->type == SvgNodeType::Tspan && child->style->display) _layoutText(child, vBox, layout, shift, depth + 1);
    }

    if (pos[4] <= 0.0f || layout.chunk > first || layout.runs.count == first) return;

    auto fixed = run.spacingAndGlyphs ? 0.0f : layout.last;
    auto ratio = std::max(0.0f, (pos[4] - fixed) / (layout.pos.x - layout.gap - begin - fixed));
    if (!std::isfinite(ratio)) return;
    for (auto p = layout.runs.data + first; p < layout.runs.end(); ++p) {
        auto& m = p->text->transform();
        m.e13 = begin + (m.e13 - begin) * ratio;
        if (run.spacingAndGlyphs) scaleR(&m, {ratio, 1.0f});
        else {
            p->spacing *= ratio;
            p->text->spacing(p->spacing, 1.0f);
        }
    }
    layout.pos.x = begin + pos[4] + layout.gap;
}

static Paint* _buildTextRuns(SvgParserContext& ctx, const SvgNode* node, const Box& vBox, const string& svgPath, int depth, SvgTextLayout& layout)
{
    if (depth > 2192) {
        TVGERR("SVG", "Infinite recursive call - stopped after %d calls! Svg file may be incorrectly formatted.", depth);
        return nullptr;
    }
    auto begin = layout.current;
    while (layout.current < layout.runs.count && layout.runs[layout.current].node == node)
        ++layout.current;
    if (layout.current == begin && node->child.empty()) return nullptr;

    Paint* paint;
    auto overlapped = node->style->opacity < 255 && !node->style->stroke.paint.none;
    auto filtered = node->style->filter.count > 0 && !node->style->hidden;
    if (layout.current == begin + 1 && node->child.empty() && !overlapped && !filtered) {
        paint = layout.runs[begin].text;
        paint->opacity(MULTIPLY(paint->opacity(), node->style->opacity));
    } else {
        auto scene = Scene::gen();
        for (auto i = begin; i < layout.current; ++i)
            scene->add(layout.runs[i].text);
        for (auto child : node->child) {
            if (child->type != SvgNodeType::Tspan || !child->style->display) continue;
            if (auto run = _buildTextRuns(ctx, child, vBox, svgPath, depth + 1, layout)) scene->add(run);
        }
        scene->opacity(node->style->opacity);
        paint = scene;
    }
    if (node->type == SvgNodeType::Text && node->transform) paint->transform(*node->transform * paint->transform());

    return _applyEffects(ctx, paint, node, vBox, svgPath, _nodeTransform(node, vBox));
}

static Paint* _textBuildHelper(SvgParserContext& ctx, const SvgNode* node, const Box& vBox, const string& svgPath)
{
    // Handle xml:space
    auto xmlSpace = node->xmlSpace;
    for (auto n = node->parent; xmlSpace == SvgXmlSpace::None && n; n = n->parent)
        xmlSpace = n->xmlSpace;
    char lead;
    auto trail = &lead;  // the last collapsible space, the leading ones collapse as well
    _processText(node, xmlSpace, trail);
    if (trail) *trail = '\0';

    SvgTextLayout layout;
    _layoutText(node, vBox, layout, 0.0f, 0);
    layout.anchor();
    if (layout.runs.empty()) return nullptr;

    Box bounds = {};
    for (auto& run : layout.runs) {
        auto style = run.node->style;
        auto fill = _contextPaint(ctx.context, style->fill.paint).gradient;
        auto stroke = _contextPaint(ctx.context, style->stroke.paint).gradient;
        if ((!fill || fill->userSpace) && (!stroke || stroke->userSpace)) continue;
        BBox box;
        box.init();
        for (auto& item : layout.runs)
            _geometryBounds(item.text, item.text->transform(), box);
        bounds = {box.min.x, box.min.y, box.w(), box.h()};
        break;
    }
    for (auto& run : layout.runs)
        _applyTextFill(ctx, run.node->style, run.text, vBox, bounds, run.bold);

    return _buildTextRuns(ctx, node, vBox, svgPath, 0, layout);
}

static Scene* _sceneBuildHelper(SvgParserContext& ctx, const SvgNode* node, const Box& vBox, const string& svgPath, bool mask, int depth)
{
    /* Exception handling: Prevent invalid SVG data input.
       The size is the arbitrary value, we need an experimental size. */
    if (depth > 2192) {
        TVGERR("SVG", "Infinite recursive call - stopped after %d calls! Svg file may be incorrectly formatted.", depth);
        return nullptr;
    }

    if (!_isGroupType(node->type) && !mask) return nullptr;

    auto scene = Scene::gen();
    auto viewBox = vBox;
    // For a Symbol node, the viewBox transformation has to be applied first - see _symbolTransform()
    if (!mask && node->type != SvgNodeType::Symbol && node->type != SvgNodeType::Viewport) {
        if (node->type == SvgNodeType::Use) {
            scene->transform(node->node.use.symbol ? _symbolTransform(node, viewBox) : _useTransform(node, vBox));
        } else if (node->transform) {
            scene->transform(*node->transform);
        }
    }
    if (!mask && ((!node->style->display && node->type != SvgNodeType::Marker) || node->style->opacity == 0)) return scene;
    if (node->type == SvgNodeType::Use && node->node.use.symbol && !_validBox(viewBox)) return scene;

    auto layer = scene;
    auto isolate = node->style->isolate;
    if (node->type == SvgNodeType::Viewport) {
        auto view = _symbolGeometry(node->node.symbol, node->parent, vBox);
        viewBox = view.hasViewBox ? Box{view.vx, view.vy, view.vw, view.vh} : Box{0, 0, view.w, view.h};
        if (view.w <= 0 || view.h <= 0 || !_validBox(viewBox)) return scene;
        scene->transform(node->transform * Matrix{1, 0, view.x, 0, 1, view.y, 0, 0, 1});
        if (node->style->overflowHidden) scene->clip(_rectClip({0, 0, view.w, view.h}, scene->transform()));
        if (view.hasViewBox) {
            layer = Scene::gen();
            layer->transform(_calculateAspectRatioMatrix(view.align, view.meetOrSlice, view.w, view.h, viewBox));
            scene->add(layer);
        }
    }

    for (auto child : node->child) {
        if (!child->style->display) continue;
        Paint* paint = nullptr;
        if (child->type == SvgNodeType::ClipPath || child->type == SvgNodeType::Filter || child->type == SvgNodeType::Marker || child->type == SvgNodeType::Pattern) continue;
        auto fill = child->style->fill.paint;
        auto stroke = child->style->stroke.paint;
        child->style->fill.paint = _contextPaint(ctx.context, fill);
        child->style->stroke.paint = _contextPaint(ctx.context, stroke);
        if (_isGroupType(child->type)) {
            if (child->type == SvgNodeType::Use) paint = _useBuildHelper(ctx, child, viewBox, svgPath, depth + 1);
            else if (!(child->type == SvgNodeType::Symbol && node->type != SvgNodeType::Use)) paint = _sceneBuildHelper(ctx, child, viewBox, svgPath, false, depth + 1);
        } else {
            if (child->type == SvgNodeType::Image) paint = _imageBuildHelper(ctx, child, viewBox, svgPath);
            else if (child->type == SvgNodeType::Text) paint = _textBuildHelper(ctx, child, viewBox, svgPath);
            else if (child->type != SvgNodeType::Mask) paint = _shapeBuildHelper(ctx, child, viewBox, svgPath);
        }
        child->style->fill.paint = fill;
        child->style->stroke.paint = stroke;
        if (paint) {
            // The scene omits the composition for the opacity if its only child is a shape or a picture.
            if (node->style->opacity < 255 && child->style->blendMode != BlendMethod::Normal) isolate = true;
            if (child->style->hidden && !_isGroupType(child->type) && child->type != SvgNodeType::Text) paint->opacity(0);
            // TODO: enable this only when accessible is enabled at thorvg v2 (for backward compat)
            if (child->id) {
                paint->id = djb2Encode(child->id);
                if (ctx.accessible) ctx.access.push({paint->id, paint, tvg::duplicate(child->id)});
            }
            layer->add(paint);
        }
    }
    if (!mask) scene->opacity(node->style->opacity);
    if (isolate) scene->blend(BlendMethod::Composition);

    if (node->type != SvgNodeType::Viewport) return (Scene*)_applyEffects(ctx, scene, node, vBox, svgPath, _nodeTransform(node, vBox));

    auto transform = layer == scene ? scene->transform() : scene->transform() * layer->transform();
    return (Scene*)_applyEffects(ctx, scene, node, viewBox, svgPath, transform);
}

static bool _patternCellRect(const SvgPatternNode& pat, const Box& bbox, const Box& view, Box& cell)
{
    cell = pat.patternUserSpace ? _userSpaceBox(pat.box, pat.isPercentage, view) : _objectBoundingBox(pat.box, bbox);
    return _validBox(cell) && (!pat.hasViewBox || _validBox(pat.vbox));
}

static Matrix _patternContentTransform(const SvgPatternNode& pat, const Box& bbox, const Box& cell)
{
    if (pat.hasViewBox) return _calculateAspectRatioMatrix(pat.align, pat.meetOrSlice, cell.w, cell.h, pat.vbox);
    if (!pat.contentUserSpace) return {bbox.w, 0, 0, 0, bbox.h, 0, 0, 0, 1};
    return tvg::identity();
}

static Box _transformBounds(const Box& bounds, const Matrix& matrix)
{
    auto lt = Point{bounds.x, bounds.y} * matrix;
    auto lb = Point{bounds.x, bounds.y + bounds.h} * matrix;
    auto rt = Point{bounds.x + bounds.w, bounds.y} * matrix;
    auto rb = Point{bounds.x + bounds.w, bounds.y + bounds.h} * matrix;

    auto min = tvg::min(tvg::min(lt, lb), tvg::min(rt, rb));
    auto max = tvg::max(tvg::max(lt, lb), tvg::max(rt, rb));

    return {min.x, min.y, max.x - min.x, max.y - min.y};
}

static bool _patternTileGrid(const Box& cell, const Box& bbox, const Matrix* transform, float& startX, float& startY, int& cols, int& rows)
{
    auto box = bbox;
    Matrix inv;
    if (transform && !tvg::inverse(transform, &inv)) return false;
    if (transform) box = _transformBounds(bbox, inv);

    startX = cell.x + floorf((box.x - cell.x) / cell.w) * cell.w;
    startY = cell.y + floorf((box.y - cell.y) / cell.h) * cell.h;
    auto w = ceilf((box.x + box.w - startX) / cell.w);
    auto h = ceilf((box.y + box.h - startY) / cell.h);
    // the negated condition rejects NaN as well
    if (!(w >= 1 && h >= 1 && w * h <= 1000000)) return false;
    cols = int(w);
    rows = int(h);
    return true;
}

static Paint* _applyPatternProperty(SvgParserContext& ctx, Shape* vg, SvgNode* node, SvgNode* patternNode, const Box& vBox, const string& svgPath, bool stroke)
{
    if (!patternNode || patternNode->node.pattern.content->child.empty()) return nullptr;
    auto& pat = patternNode->node.pattern;

    if (pat.applying) {
        TVGLOG("SVG", "Circular pattern reference detected; skipped.");
        return nullptr;
    }

    auto bbox = _bounds(vg);
    if (!_validBox(bbox) && !(stroke && pat.patternUserSpace)) return nullptr;

    // Context patterns on markers are anchored in the source element's user space.
    auto patternBox = bbox;
    auto view = vBox;
    auto transform = pat.transform;
    Matrix local;
    auto source = ctx.context;
    if (source && source->markerTransform && (patternNode == source->style->fill.paint.pattern || patternNode == source->style->stroke.paint.pattern)) {
        auto m = tvg::identity();
        for (auto p = node; p && p->type != SvgNodeType::Marker; p = p->parent) {
            if (p->transform) m = *p->transform * m;
        }
        m = *source->markerTransform * m;
        if (!inverse(&m, &local)) return nullptr;
        if (transform) local *= *transform;
        transform = &local;
        patternBox = _bounds(source->markerSource);
        view = source->view;
    }
    Box cell;
    if (!_patternCellRect(pat, patternBox, view, cell)) return nullptr;

    float startX, startY;
    int cols, rows;
    auto half = stroke ? node->style->stroke.width * 0.5f : 0.0f;
    if (stroke && node->style->stroke.join == StrokeJoin::Miter) half *= std::max(node->style->stroke.miterlimit, 1.0f);
    Box area = {bbox.x - half, bbox.y - half, bbox.w + half * 2.0f, bbox.h + half * 2.0f};
    if (!_patternTileGrid(cell, area, transform, startX, startY, cols, rows)) return nullptr;

    // nesting multiplies the tiles, limit the sum below an outermost pattern
    auto enclosing = ctx.patternTiles;
    if (enclosing == 0) ctx.patternCount = 0;
    auto tiles = std::max(enclosing, uint64_t(1)) * cols * rows;
    ctx.patternCount += tiles;
    if (ctx.patternCount > 1000000) return nullptr;

    auto contentTransform = _patternContentTransform(pat, patternBox, cell);

    pat.applying = true;

    auto accessible = ctx.accessible;
    ctx.accessible = false;
    ctx.patternTiles = tiles;
    auto context = ctx.context;
    ctx.context = nullptr;
    Paint* base = _sceneBuildHelper(ctx, pat.content, vBox, svgPath, true, 0);
    ctx.context = context;
    ctx.patternTiles = enclosing;
    ctx.accessible = accessible;
    auto tilesScene = Scene::gen();
    if (base) {
        base = _transformClip(base, contentTransform);
        auto bounds = _bounds(base);
        if (bounds.x < 0.0f || bounds.y < 0.0f || bounds.x + bounds.w > cell.w || bounds.y + bounds.h > cell.h) base->clip(_rectClip({0, 0, cell.w, cell.h}, tvg::identity()));
        for (int r = 0; r < rows; ++r) {
            for (int c = 0; c < cols; ++c) {
                auto copy = (r == rows - 1 && c == cols - 1) ? base : base->duplicate();
                if (!copy) continue;
                Matrix tileTransform = {1, 0, startX + c * cell.w, 0, 1, startY + r * cell.h, 0, 0, 1};
                if (transform) tileTransform = *transform * tileTransform;
                copy->transform(tileTransform * copy->transform());
                if (auto clip = copy->clip()) clip->transform(tileTransform);
                tilesScene->add(copy);
            }
        }
    }

    auto clipper = Shape::gen();
    if (!_recognizeShape(node, clipper, vBox)) {
        pat.applying = false;
        Paint::rel(tilesScene);
        Paint::rel(clipper);
        return nullptr;
    }
    if (stroke) {
        _applyStroke(ctx, node->style, clipper, vBox, true);
        tilesScene->mask(clipper, MaskMethod::Alpha);
        tilesScene->opacity(node->style->stroke.opacity);
    } else {
        clipper->fillRule(node->style->fill.fillRule);
        tilesScene->clip(clipper);
        tilesScene->opacity(node->style->fill.opacity);
    }

    pat.applying = false;
    return tilesScene;
}

static void _updateInvalidViewSize(Scene* scene, Box& vBox, float& w, float& h, SvgViewFlag viewFlag)
{
    auto useW = (viewFlag & SvgViewFlag::Width);
    auto useH = (viewFlag & SvgViewFlag::Height);
    auto bbox = _bounds(scene);

    if (!useW && !useH) {
        vBox = bbox;
    } else {
        vBox.w = useW ? w : bbox.w;
        vBox.h = useH ? h : bbox.h;
    }

    //the size would have 1x1 or percentage values.
    if (!useW) w *= vBox.w;
    if (!useH) h *= vBox.h;
}


static void _loadFonts(Array<FontFace>& fonts)
{
    if (fonts.empty()) return;

    for (auto& p : fonts) {
        if (!p.name || p.loader) continue;

        char* decoded = nullptr;
        auto name = p.weight == SvgFontWeight::Normal && !p.italic ? string(p.name) : _faceName(_compact(p.name), static_cast<int>(p.weight) / 100, p.italic);
        if (auto size = svgParseFontDataUri(p, &decoded)) p.loader = LoaderMgr::loader(name.c_str(), decoded, size, nullptr, {Type::Text, Ownership::Copy});
        tvg::free(decoded);
    }
}

static bool _hasUserSpaceGradients(SvgParserContext& ctx)
{
    for (auto& p : ctx.gradients) {
        if (p->userSpace) return true;
    }
    if (ctx.def) {
        for (auto& p : ctx.def->node.defs.gradients) {
            if (p->userSpace) return true;
        }
    }
    return false;
}


/************************************************************************/
/* External Class Implementation                                        */
/************************************************************************/

Scene* svgSceneBuild(SvgParserContext& ctx, Box vBox, float w, float h, AspectRatioAlign align, AspectRatioMeetOrSlice meetOrSlice, const string& svgPath, SvgViewFlag viewFlag)
{
    //TODO: aspect ratio is valid only if viewBox was set

    if (!ctx.doc || (ctx.doc->type != SvgNodeType::Doc)) return nullptr;

    _loadFonts(ctx.fonts);

    auto transform = ctx.doc->transform;
    ctx.doc->transform = nullptr;

    auto docNode = _sceneBuildHelper(ctx, ctx.doc, vBox, svgPath, false, 0);

    if (docNode && !(viewFlag & SvgViewFlag::Viewbox)) {
        auto prevW = vBox.w, prevH = vBox.h;
        _updateInvalidViewSize(docNode, vBox, w, h, viewFlag);
        if ((!tvg::equal(vBox.w, prevW) || !tvg::equal(vBox.h, prevH)) && _hasUserSpaceGradients(ctx)) {
            Paint::rel(docNode);
            for (auto& p : ctx.images) tvg::free(p);
            ctx.images.clear();
            for (auto& p : ctx.access)
                tvg::free(p.name);
            ctx.access.clear();
            ctx.markerCount = 0;
            docNode = _sceneBuildHelper(ctx, ctx.doc, vBox, svgPath, false, 0);
        }
    }

    auto viewBoxClip = Shape::gen();
    viewBoxClip->appendRect(0, 0, w, h);

    auto clippingLayer = Scene::gen();
    clippingLayer->clip(viewBoxClip);
    auto& color = ctx.doc->node.doc.background;
    if (color.a) {
        auto background = Shape::gen();
        background->appendRect(0, 0, w, h);
        background->fill(color.r, color.g, color.b, color.a);
        clippingLayer->add(background);
    }
    if (docNode) {
        if (ctx.doc->id) {
            docNode->id = djb2Encode(ctx.doc->id);
            if (ctx.accessible) ctx.access.push({docNode->id, docNode, tvg::duplicate(ctx.doc->id)});
        }
        // The clip and mask of a paint are not affected by its own transform.
        auto content = Scene::gen();
        content->add(docNode);
        docNode = content;
        if (!tvg::equal(w, vBox.w) || !tvg::equal(h, vBox.h)) {
            Matrix m = _calculateAspectRatioMatrix(align, meetOrSlice, w, h, vBox);
            docNode->transform(m);
        } else if (!tvg::zero(vBox.x) || !tvg::zero(vBox.y)) {
            docNode->translate(-vBox.x, -vBox.y);
        }
        clippingLayer->add(docNode);
    }

    ctx.doc->node.doc.vbox = vBox;
    ctx.doc->node.doc.w = w;
    ctx.doc->node.doc.h = h;

    if (transform) {
        if (!(ctx.doc->style->flags & SvgStyleFlags::TransformOrigin)) {
            translate(transform, {w * 0.5f, h * 0.5f});
            translateR(transform, {w * -0.5f, h * -0.5f});
        }
        auto viewport = Scene::gen();
        viewport->clip(static_cast<Shape*>(viewBoxClip->duplicate()));
        viewport->add(clippingLayer);
        viewBoxClip->transform(*transform);
        clippingLayer->transform(*transform);
        clippingLayer = viewport;
        tvg::free(transform);
    }

    auto root = Scene::gen();
    root->add(clippingLayer);

    return root;
}
