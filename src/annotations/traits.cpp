/* SPDX-FileCopyrightText: 2022 Marco Martin <mart@kde.org>
 * SPDX-FileCopyrightText: 2024 Noah Davis <noahadvs@gmail.com>
 * SPDX-License-Identifier: LGPL-2.0-or-later
 */

#include "traits.h"

#include <QLocale>
#include <QTextBoundaryFinder>

#include "stackblur.h"
#include "utils.h"

// Whether the values of the traits without std::optional are considered valid.
bool Traits::Geometry::isValid() const
{
    return !path.isEmpty();
}
bool Traits::Interactive::isValid() const
{
    return !path.isEmpty();
}
bool Traits::Visual::isValid() const
{
    return !rect.isEmpty();
}
bool Traits::Image::isValid() const
{
    return !pixels.isNull();
}
bool Traits::Stroke::isValid() const
{
    return !path.isEmpty();
}
bool Traits::Fill::isValid() const
{
    switch (index()) {
    case Fill::Brush:
        return std::get<Fill::Brush>(*this) != Qt::NoBrush;
    case Fill::Blur:
    case Fill::Pixelate:
        return true;
    default:
        return false;
    }
}
bool Traits::Highlight::isValid() const
{
    return true;
}
bool Traits::Arrow::isValid() const
{
    return true;
}
bool Traits::Text::isValid() const
{
    return brush != Qt::NoBrush //
        && (index() == Traits::Text::Number || !text().isEmpty());
}
bool Traits::Shadow::isValid() const
{
    return true;
}
bool Traits::Meta::Delete::isValid() const
{
    return true;
}
bool Traits::Meta::Crop::isValid() const
{
    return true;
}
bool Traits::Meta::Transform::isValid() const
{
    return true;
}
// Stroke

QPen Traits::Stroke::defaultPen()
{
    return {Qt::NoBrush, 1.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin};
}

int Traits::Text::textFlags() const
{
    return (index() == Text::String ? Qt::AlignLeft | Qt::AlignTop : Qt::AlignCenter) //
        | Qt::TextDontClip | Qt::TextExpandTabs | Qt::TextIncludeTrailingSpaces;
}

QString Traits::Text::text() const
{
    if (index() == String) {
        return std::get<String>(*this);
    } else if (index() == Number) {
        return QLocale::system().toString(std::get<Number>(*this));
    }
    return {};
}

// ImageEffects

static QImage effectTile(const QImage &backing, const QRectF &rect)
{
    if (backing.isNull()) {
        return {};
    }
    const auto pixels = Utils::rectScaled(rect, backing.devicePixelRatio()).toAlignedRect();
    if (pixels.isEmpty()) {
        return {};
    }
    return pixels == backing.rect() ? backing : backing.copy(pixels);
}

#ifdef Q_OS_WIN
static qreal clampStrength(qreal strength)
#else
static constexpr qreal clampStrength(qreal strength)
#endif
{
    if (std::isnan(strength)) {
        return 0.0;
    } else if (std::isinf(strength)) {
        return 1.0;
    }
    return std::clamp(strength, 0.0, 1.0);
}

Traits::ImageEffects::Blur::Blur(qreal strength)
    : m_strength(strength)
{
}

qreal Traits::ImageEffects::Blur::strength() const
{
    return m_strength;
}

void Traits::ImageEffects::Blur::setStrength(qreal strength)
{
    strength = clampStrength(strength);
    if (m_strength == strength) {
        return;
    }
    m_strength = strength;
    m_backingStoreCache = {};
}

QImage Traits::ImageEffects::Blur::image(const std::function<QImage()> &getImage, const QRectF &rect, qreal dpr, quint64 backdropRevision) const
{
    if (m_backingStoreCache.isNull() || m_backingStoreCache.devicePixelRatio() != dpr || m_backdropRevision != backdropRevision) {
        m_backdropRevision = backdropRevision;
        m_backingStoreCache = getImage ? getImage() : QImage{};
        if (m_backingStoreCache.isNull()) {
            return m_backingStoreCache;
        }
        const auto min = StackBlur::minRadius();
        const auto max = StackBlur::maxRadius();
        // Scales with DPR to keep the effect looking similar for different image DPRs.
        const qreal dynamicMin = 1 * dpr;
        const qreal dynamicMax = 64 * dpr;
        const auto radius = qRound(Utils::clamp(m_strength * (dynamicMax - dynamicMin) + dynamicMin, min, max));
        StackBlur::blur(m_backingStoreCache, radius, radius);
        m_backingStoreCache.setDevicePixelRatio(dpr);
    }
    return effectTile(m_backingStoreCache, rect);
}

Traits::ImageEffects::Pixelate::Pixelate(qreal strength)
    : m_strength(strength)
{
}

qreal Traits::ImageEffects::Pixelate::strength() const
{
    return m_strength;
}

void Traits::ImageEffects::Pixelate::setStrength(qreal strength)
{
    strength = clampStrength(strength);
    if (m_strength == strength) {
        return;
    }
    m_strength = strength;
    m_backingStoreCache = {};
}

QImage Traits::ImageEffects::Pixelate::image(const std::function<QImage()> &getImage, const QRectF &rect, qreal dpr, quint64 backdropRevision) const
{
    if (m_backingStoreCache.isNull() || m_backingStoreCache.devicePixelRatio() != dpr || m_backdropRevision != backdropRevision) {
        m_backdropRevision = backdropRevision;
        m_backingStoreCache = getImage ? getImage() : QImage{};
        if (m_backingStoreCache.isNull()) {
            return m_backingStoreCache;
        }
        // 1x would have no effect and a fractional scale would look bad, so 2x is the minimum.
        static const qreal min = 2;
        // Scales with DPR to keep the effect looking similar for different image DPRs.
        const qreal dynamicMin = min * dpr;
        const qreal dynamicMax = 16 * dpr;
        const auto factor = std::max(std::round(m_strength * (dynamicMax - dynamicMin) + dynamicMin), min);
        auto scaleDown = QTransform::fromScale(1 / factor, 1 / factor);
        auto scaleUp = QTransform::fromScale(factor, factor);
        // Smooth when scaling down to average out the colors.
        m_backingStoreCache = m_backingStoreCache.transformed(scaleDown, Qt::SmoothTransformation);
        m_backingStoreCache = m_backingStoreCache.transformed(scaleUp, Qt::FastTransformation);
        m_backingStoreCache.setDevicePixelRatio(dpr);
    }
    return effectTile(m_backingStoreCache, rect);
}

// Functions

Traits::Translation Traits::unTranslateScale(qreal sx, qreal sy, const QPointF &oldPoint)
{
    return {-oldPoint.x() * sx + oldPoint.x(), -oldPoint.y() * sy + oldPoint.y()};
}

Traits::Scale Traits::scaleForSize(const QSizeF &oldSize, const QSizeF &newSize)
{
    // We should never divide by zero and we don't need fractional sizes less than 1.
    auto absWidth = std::abs(oldSize.width());
    auto absHeight = std::abs(oldSize.height());
    auto wSign = std::copysign(1.0, oldSize.width());
    auto hSign = std::copysign(1.0, oldSize.height());
    // Don't allow an absolute size less than 1x1.
    const auto wDivisor = std::max(1.0, absWidth) * wSign;
    const auto hDivisor = std::max(1.0, absHeight) * hSign;
    return {newSize.width() / wDivisor, newSize.height() / hDivisor};
}

QPainterPath Traits::minPath(const QPainterPath &path)
{
    if (path.isEmpty()) {
        auto start = path.elementCount() > 0 ? path.elementAt(0) : QPainterPath::Element{};
        QPainterPath dotPath(start);
        dotPath.lineTo(start.x + 0.0001, start.y);
        return dotPath;
    }
    return path;
}

QPainterPath Traits::arrowHead(const QLineF &mainLine, qreal strokeWidth)
{
    const auto &end = mainLine.p2();
    // This should leave a decently sized gap between the arrow head and shaft
    // and a decently sized length for all stroke widths.
    // Arrow head length will grow with stroke width.
    const qreal length = qMax(8.0, strokeWidth * 3.0);
    const qreal angle = mainLine.angle() + 180;
    auto headLine1 = QLineF::fromPolar(length, angle + 30).translated(end);
    auto headLine2 = QLineF::fromPolar(length, angle - 30).translated(end);
    QPainterPath path(headLine1.p2());
    path.lineTo(end);
    path.lineTo(headLine2.p2());
    return path;
}

QPainterPath Traits::createTextPath(OptTuple &traits)
{
    auto &geometry = std::get<Geometry::Opt>(traits);
    auto &text = std::get<Text::Opt>(traits);
    if (!geometry) {
        return {};
    }
    if (!text) {
        return geometry->path;
    }
    const auto &start = geometry->path.elementCount() > 0 ? geometry->path.elementAt(0) : QPainterPath::Element{};
    QRectF rect{start, start};
    QFontMetricsF fm(text->font);
    QPainterPath path{start};
    if (text->index() == Text::String) {
        QSizeF size;
        if (text->orientation == Text::Vertical) {
            size = verticalTextLayout(text->font, text->text()).size;
        } else {
            // Same as QPainter's default
            const auto tabStopDistance = qRound(fm.horizontalAdvance(u'x') * 8);
            size = fm.size(text->textFlags(), text->text(), tabStopDistance);
        }
        size.rwidth() = std::max(size.width(), fm.height());
        size.rheight() = std::max(size.height(), fm.height());
        // TODO: RTL language reversal
        rect.adjust(0, -fm.height() / 2, size.width(), size.height() - fm.height() / 2);
        path.addRect(rect);
    } else if (text->index() == Text::Number) {
        auto margin = fm.capHeight() * 1.33;
        rect.adjust(-margin, -margin, margin, margin);
        path.addEllipse(rect);
    }
    text->layoutRect = rect;
    return text->transform.isIdentity() ? path : text->transform.map(path);
}

Traits::VerticalTextLayout Traits::verticalTextLayout(const QFont &font, const QString &text)
{
    const QFontMetricsF fm(font);
    VerticalTextLayout layout;
    layout.rowHeight = fm.height();
    // Square cells unless a glyph is wider, so every column has the same width.
    layout.columnWidth = fm.height();
    qsizetype lineStart = 0;
    qsizetype rows = 0;
    while (true) {
        qsizetype lineEnd = text.indexOf(u'\n', lineStart);
        if (lineEnd < 0) {
            lineEnd = text.size();
        }
        VerticalTextLayout::Column column{layout.cells.size(), 0, lineStart, lineEnd};
        const QStringView line = QStringView(text).sliced(lineStart, lineEnd - lineStart);
        QTextBoundaryFinder graphemes(QTextBoundaryFinder::Grapheme, line.data(), line.size());
        qsizetype start = 0;
        for (qsizetype end = graphemes.toNextBoundary(); end > 0; end = graphemes.toNextBoundary()) {
            layout.columnWidth = std::max(layout.columnWidth, fm.horizontalAdvance(line.sliced(start, end - start).toString()));
            layout.cells.append({QRectF{}, lineStart + start, lineStart + end});
            start = end;
        }
        column.cellCount = layout.cells.size() - column.firstCell;
        rows = std::max(rows, column.cellCount);
        layout.columns.append(column);
        if (lineEnd == text.size()) {
            break;
        }
        lineStart = lineEnd + 1;
    }
    for (qsizetype c = 0; c < layout.columns.size(); ++c) {
        const auto &column = layout.columns[c];
        for (qsizetype r = 0; r < column.cellCount; ++r) {
            layout.cells[column.firstCell + r].rect = {c * layout.columnWidth, r * layout.rowHeight, layout.columnWidth, layout.rowHeight};
        }
    }
    layout.size = {layout.columns.size() * layout.columnWidth, std::max<qsizetype>(rows, 1) * layout.rowHeight};
    return layout;
}

qsizetype Traits::VerticalTextLayout::positionAt(const QPointF &point) const
{
    if (columns.isEmpty() || columnWidth <= 0 || rowHeight <= 0) {
        return 0;
    }
    const auto c = std::clamp<qsizetype>(std::floor(point.x() / columnWidth), 0, columns.size() - 1);
    const auto &column = columns[c];
    // Carets sit on cell boundaries, so the nearest boundary is the rounded row.
    const auto row = std::clamp<qsizetype>(qRound(point.y() / rowHeight), 0, column.cellCount);
    return row < column.cellCount ? cells[column.firstCell + row].start : column.end;
}

QRectF Traits::VerticalTextLayout::cursorRect(qsizetype position) const
{
    for (qsizetype c = 0; c < columns.size(); ++c) {
        const auto &column = columns[c];
        if (position < column.start || position > column.end) {
            continue;
        }
        qsizetype row = column.cellCount;
        for (qsizetype r = 0; r < column.cellCount; ++r) {
            if (position <= cells[column.firstCell + r].start) {
                row = r;
                break;
            }
        }
        return {c * columnWidth, row * rowHeight, columnWidth, rowHeight};
    }
    return {0, 0, columnWidth, rowHeight};
}

QList<QRectF> Traits::VerticalTextLayout::selectionRects(qsizetype from, qsizetype to) const
{
    QList<QRectF> rects;
    if (from > to) {
        std::swap(from, to);
    }
    for (const auto &column : columns) {
        QRectF united;
        for (qsizetype r = 0; r < column.cellCount; ++r) {
            const auto &cell = cells[column.firstCell + r];
            if (cell.start >= from && cell.end <= to) {
                united |= cell.rect;
            }
        }
        if (!united.isEmpty()) {
            rects.append(united);
        }
    }
    return rects;
}

void Traits::drawText(QPainter *painter, const Text &text)
{
    if (text.index() != Text::String || text.orientation != Text::Vertical) {
        painter->drawText(text.layoutRect, text.textFlags(), text.text());
        return;
    }
    const auto string = text.text();
    const auto layout = verticalTextLayout(text.font, string);
    const auto origin = text.layoutRect.topLeft();
    for (const auto &cell : layout.cells) {
        painter->drawText(cell.rect.translated(origin), Qt::AlignCenter | Qt::TextDontClip, string.sliced(cell.start, cell.end - cell.start));
    }
}

QPainterPath Traits::createStrokePath(const OptTuple &traits, const QPen *otherPen)
{
    auto &geometry = std::get<Geometry::Opt>(traits);
    auto &stroke = std::get<Stroke::Opt>(traits);
    if (!geometry || !stroke) {
        return {};
    }
    const auto &pen = otherPen ? *otherPen : stroke->pen;
    QPainterPathStroker stroker(pen);
    auto minPath = Traits::minPath(geometry->path); // Will always have at least 2 points.
    if (auto &arrow = std::get<Arrow::Opt>(traits)) {
        const int size = minPath.elementCount();
        const QLineF lastLine{minPath.elementAt(size - 2), minPath.elementAt(size - 1)};
        auto arrowHead = Traits::arrowHead(lastLine, pen.widthF());
        return stroker.createStroke(minPath) | stroker.createStroke(arrowHead);
    } else {
        return stroker.createStroke(minPath);
    }
}

QPainterPath Traits::createInteractivePath(const OptTuple &traits)
{
    auto &geometry = std::get<Geometry::Opt>(traits);
    auto &stroke = std::get<Stroke::Opt>(traits);
    QPainterPath mousePath;
    if (geometry && geometry->isValid()) {
        mousePath = geometry->path;
    }
    // Ensure you can click anywhere within the bounds.
    mousePath.setFillRule(Qt::WindingFill);
    if (stroke && stroke->isValid()) {
        mousePath |= stroke->path;
    }
    // If it's somehow still empty, force it to be clickable.
    mousePath = Traits::minPath(mousePath);
    // Add an extra 1px all around. Each bounding rect corner moves out 0.5px.
    QPen pen{Qt::NoBrush, 1.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin};
    QPainterPathStroker stroker(pen);
    mousePath |= stroker.createStroke(mousePath);
    return mousePath.simplified();
}

QRectF Traits::createVisualRect(const OptTuple &traits)
{
    auto &geometry = std::get<Geometry::Opt>(traits);
    auto &stroke = std::get<Stroke::Opt>(traits);
    if (!geometry) {
        return {};
    }
    QRectF visualRect;
    if (stroke) {
        visualRect = stroke->path.boundingRect() | geometry->path.boundingRect();
    } else {
        visualRect = geometry->path.boundingRect();
    }
    // Add Shadow margins if not empty.
    auto &shadow = std::get<Shadow::Opt>(traits);
    if (shadow && shadow->enabled && !visualRect.isEmpty()) {
        visualRect += Shadow::margins;
    }
    return visualRect;
}

void Traits::fastInitOptTuple(OptTuple &traits)
{
    auto &geometry = std::get<Geometry::Opt>(traits);
    if (geometry) {
        // Set Geometry::path from Font and Text/Number if empty.
        auto &text = std::get<Text::Opt>(traits);
        if (geometry->path.isEmpty() && text) {
            geometry->path = Traits::createTextPath(traits);
        }
        // Set Stroke::path from Geometry and Arrow if empty.
        auto &stroke = std::get<Stroke::Opt>(traits);
        if (stroke && stroke->path.isEmpty()) {
            stroke->path = createStrokePath(traits);
        }
        // Set Visual::rect from Stroke and Geometry if empty.
        auto &visual = std::get<Visual::Opt>(traits);
        if (visual && visual->rect.isEmpty()) {
            visual->rect = createVisualRect(traits);
        }
    }
}

void Traits::initOptTuple(OptTuple &traits)
{
    fastInitOptTuple(traits);
    auto &interactive = std::get<Interactive::Opt>(traits);
    if (interactive && interactive->path.isEmpty()) {
        // Set Interactive::path from Stroke and Geometry if empty.
        interactive->path = createInteractivePath(traits);
    }
}

template<typename T>
void clearForInitHelper(Traits::OptTuple &traits)
{
    auto &traitOpt = std::get<std::optional<T>>(traits);
    if (!traitOpt) {
        return;
    }
    auto &trait = traitOpt.value();
    if constexpr (std::same_as<T, Traits::Interactive>) {
        trait.path.clear();
    } else if constexpr (std::same_as<T, Traits::Visual>) {
        trait.rect = {};
    } else if constexpr (std::same_as<T, Traits::Stroke>) {
        trait.path.clear();
    } else if constexpr (std::same_as<T, Traits::Text>) {
        auto &geometry = std::get<Traits::Geometry::Opt>(traits);
        if (!geometry || geometry->path.isEmpty()) {
            return;
        }
        // Creation may move the (untransformed) geometry directly before reinitializing.
        // After a transform its bounding rect no longer gives us an authored anchor.
        const auto bounds = trait.transform.isIdentity() ? geometry->path.boundingRect() : trait.layoutRect;
        if (trait.index() == Traits::Text::String) {
            const QFontMetricsF fm(trait.font);
            geometry->path = QPainterPath{bounds.topLeft() + QPointF{0, fm.height() / 2}};
        } else if (trait.index() == Traits::Text::Number) {
            geometry->path = QPainterPath{bounds.center()};
        }
    }
}

void Traits::clearForInit(OptTuple &traits)
{
    clearForInitHelper<Interactive>(traits);
    clearForInitHelper<Visual>(traits);
    clearForInitHelper<Stroke>(traits);
    clearForInitHelper<Text>(traits);
}

void Traits::reInitTraits(OptTuple &traits)
{
    clearForInit(traits);
    initOptTuple(traits);
}

void Traits::transformTraits(const QTransform &transform, OptTuple &traits)
{
    if (transform.isIdentity()) {
        return;
    }
    auto &geometry = std::get<Geometry::Opt>(traits);
    auto &text = std::get<Text::Opt>(traits);
    const bool onlyTranslating = transform.type() == QTransform::TxTranslate;
    if (text) {
        text->transform *= transform;
    }
    // A text path containing only its anchor still uses authored coordinates.
    if (geometry && (!text || !geometry->path.isEmpty())) {
        if (onlyTranslating) {
            geometry->path.translate(transform.dx(), transform.dy());
        } else {
            geometry->path = transform.map(geometry->path);
        }
    }
    auto &interactive = std::get<Interactive::Opt>(traits);
    if (interactive && onlyTranslating) {
        interactive->path.translate(transform.dx(), transform.dy());
    } else if (interactive) {
        interactive->path = transform.map(interactive->path);
    }
    auto &stroke = std::get<Stroke::Opt>(traits);
    if (stroke && onlyTranslating) {
        // If the stroke already has the arrow in it,
        // we shouldn't need to completely regenerate the stroke with QPainterPathStroker.
        stroke->path.translate(transform.dx(), transform.dy());
    } else if (stroke) {
        stroke->path = transform.map(stroke->path);
    }
    auto &visual = std::get<Visual::Opt>(traits);
    if (visual && onlyTranslating) {
        visual->rect.translate(transform.dx(), transform.dy());
    } else if (visual) {
        // Recompute bounds so the shadow margin stays in document pixels.
        visual->rect = geometry ? createVisualRect(traits) : transform.mapRect(visual->rect);
    }
}

// Whether the std::optionals are considered valid.
template<typename T>
bool Traits::isValidTraitOpt(const Traits::OptTuple &traits, bool isNullValid)
{
    auto &traitOpt = std::get<std::optional<T>>(traits);
    if (!traitOpt) {
        return isNullValid;
    }
    auto &trait = traitOpt.value();

    if constexpr (std::same_as<T, Traits::Geometry>) {
        return trait.isValid();
    }
    if constexpr (std::same_as<T, Traits::Interactive>) {
        return trait.isValid();
    }
    if constexpr (std::same_as<T, Traits::Visual>) {
        return trait.isValid();
    }
    if constexpr (std::same_as<T, Meta::Delete>) {
        return trait.isValid();
    }
    if constexpr (std::same_as<T, Meta::Transform>) {
        return trait.isValid();
    }

    // Traits that depend on geometry
    auto &geometry = std::get<Traits::Geometry::Opt>(traits);
    const bool validGeometry = geometry && geometry->isValid();
    if constexpr (std::same_as<T, Image>) {
        return validGeometry && trait.isValid();
    }
    if constexpr (std::same_as<T, Stroke>) {
        return validGeometry && trait.isValid();
    }
    if constexpr (std::same_as<T, Fill>) {
        return validGeometry && trait.isValid();
    }
    if constexpr (std::same_as<T, Text>) {
        return validGeometry && trait.isValid();
    }
    if constexpr (std::same_as<T, Meta::Crop>) {
        return validGeometry && trait.isValid();
    }

    // Traits that depend on vector graphic traits
    auto &stroke = std::get<Stroke::Opt>(traits);
    auto &fill = std::get<Fill::Opt>(traits);
    auto &text = std::get<Text::Opt>(traits);
    const bool validStroke = stroke && stroke->isValid();
    const bool validFill = fill && fill->isValid();
    const bool validText = text && text->isValid();
    const bool validImage = std::get<Image::Opt>(traits).has_value() && std::get<Image::Opt>(traits)->isValid();
    if constexpr (std::same_as<T, Highlight>) {
        return validGeometry && (validImage || validStroke || validFill || validText) //
            && trait.isValid();
    }
    if constexpr (std::same_as<T, Arrow>) {
        return validGeometry && (validImage || validStroke || validFill || validText) //
            && trait.isValid();
    }
    if constexpr (std::same_as<T, Shadow>) {
        return validGeometry && (validImage || validStroke || validFill || validText) //
            && trait.isValid();
    }
    return false;
}

template<typename... Ts>
bool isValidHelper(const Traits::OptTuple &traits)
{
    return (Traits::isValidTraitOpt<Ts>(traits, true) && ...);
}

bool Traits::isValid(const OptTuple &traits)
{
    return isValidHelper<Geometry, Interactive, Visual, Image, Stroke, Fill, Highlight, Arrow, Text, Shadow, Meta::Delete, Meta::Crop, Meta::Transform>(traits);
}

bool Traits::isVisible(const OptTuple &traits)
{
    return Traits::isValidTraitOpt<Visual>(traits, false) //
        && Traits::isValidTraitOpt<Geometry>(traits, false) //
        && (Traits::isValidTraitOpt<Image>(traits, false) //
            || Traits::isValidTraitOpt<Stroke>(traits, false) //
            || Traits::isValidTraitOpt<Fill>(traits, false) //
            || Traits::isValidTraitOpt<Text>(traits, false));
}

bool Traits::canBeVisible(const OptTuple &traits)
{
    return std::get<Visual::Opt>(traits) //
        && std::get<Geometry::Opt>(traits) //
        && (std::get<Image::Opt>(traits) //
            || std::get<Stroke::Opt>(traits) //
            || std::get<Fill::Opt>(traits) //
            || std::get<Text::Opt>(traits));
}

QPainterPath Traits::geometryPath(const OptTuple &traits)
{
    auto &geometry = std::get<Geometry::Opt>(traits);
    return geometry ? geometry->path : QPainterPath{};
}

QRectF Traits::geometryPathBounds(const OptTuple &traits)
{
    auto &geometry = std::get<Geometry::Opt>(traits);
    return geometry ? geometry->path.boundingRect() : QRectF{};
}

QPainterPath Traits::interactivePath(const OptTuple &traits)
{
    auto &interactive = std::get<Interactive::Opt>(traits);
    return interactive ? interactive->path : QPainterPath{};
}

QRectF Traits::visualRect(const OptTuple &traits)
{
    auto &visual = std::get<Visual::Opt>(traits);
    return visual ? visual->rect : QRectF{};
}

// QDebug operator<< declarations

// Traits

QDebug operator<<(QDebug debug, const Traits::Geometry &trait)
{
    using namespace Traits;
    QDebugStateSaver stateSaver(debug);
    debug.nospace();
    debug << "Geometry" << '(';
    debug << (const void *)&trait;
    debug << ",\n    path=" << trait.path;
    debug << ')';
    return debug;
}

QDebug operator<<(QDebug debug, const Traits::Interactive &trait)
{
    using namespace Traits;
    QDebugStateSaver stateSaver(debug);
    debug.nospace();
    debug << "Interactive" << '(';
    debug << (const void *)&trait;
    debug << ",\n    path=" << trait.path;
    debug << ')';
    return debug;
}

QDebug operator<<(QDebug debug, const Traits::Visual &trait)
{
    using namespace Traits;
    QDebugStateSaver stateSaver(debug);
    debug.nospace();
    debug << "Visual" << '(';
    debug << (const void *)&trait;
    debug << ",\n    rect=" << trait.rect;
    debug << ')';
    return debug;
}

QDebug operator<<(QDebug debug, const Traits::Stroke &trait)
{
    using namespace Traits;
    QDebugStateSaver stateSaver(debug);
    debug.nospace();
    debug << "Stroke" << '(';
    debug << (const void *)&trait;
    debug << ",\n    pen=" << trait.pen;
    debug << ",\n    path=" << trait.path;
    debug << ')';
    return debug;
}

QDebug operator<<(QDebug debug, const Traits::Fill &trait)
{
    using namespace Traits;
    QDebugStateSaver stateSaver(debug);
    debug.nospace();
    debug << "Fill" << '(';
    debug << (const void *)&trait;
    debug << ", ";
    switch (trait.index()) {
    case Fill::Brush:
        debug << std::get<Fill::Brush>(trait);
        break;
    case Fill::Blur:
        debug << std::get<Fill::Blur>(trait);
        break;
    case Fill::Pixelate:
        debug << std::get<Fill::Pixelate>(trait);
        break;
    default:
        break;
    }
    debug << ')';
    return debug;
}

QDebug operator<<(QDebug debug, const Traits::Highlight &trait)
{
    using namespace Traits;
    QDebugStateSaver stateSaver(debug);
    debug.nospace();
    debug << "Highlight" << '(';
    debug << (const void *)&trait;
    debug << ')';
    return debug;
}

QDebug operator<<(QDebug debug, const Traits::Arrow &trait)
{
    using namespace Traits;
    QDebugStateSaver stateSaver(debug);
    debug.nospace();
    debug << "Arrow" << '(';
    debug << (const void *)&trait;
    debug << ')';
    return debug;
}

QDebug operator<<(QDebug debug, const Traits::Text &trait)
{
    using namespace Traits;
    QDebugStateSaver stateSaver(debug);
    debug.nospace();
    debug << "Text" << '(';
    debug << (const void *)&trait;
    debug << ",\n    text=" << trait.text();
    debug << ",\n    brush=" << trait.brush;
    debug << ",\n    font=" << trait.font;
    debug << ')';
    return debug;
}

QDebug operator<<(QDebug debug, const Traits::Shadow &trait)
{
    using namespace Traits;
    QDebugStateSaver stateSaver(debug);
    debug.nospace();
    debug << "Shadow" << '(';
    debug << (const void *)&trait;
    debug << ",\n    enabled=" << trait.enabled;
    debug << ')';
    return debug;
}

QDebug operator<<(QDebug debug, const Traits::Meta::Delete &trait)
{
    using namespace Traits;
    QDebugStateSaver stateSaver(debug);
    debug.nospace();
    debug << "Delete" << '(';
    debug << (const void *)&trait;
    debug << ')';
    return debug;
}

QDebug operator<<(QDebug debug, const Traits::Meta::Crop &trait)
{
    using namespace Traits;
    QDebugStateSaver stateSaver(debug);
    debug.nospace();
    debug << "Crop" << '(';
    debug << (const void *)&trait;
    debug << ')';
    return debug;
}

QDebug operator<<(QDebug debug, const Traits::Meta::Transform &trait)
{
    using namespace Traits;
    QDebugStateSaver stateSaver(debug);
    debug.nospace();
    debug << "Transform" << '(';
    debug << (const void *)&trait;
    debug << ", " << trait.matrix;
    debug << ')';
    return debug;
}

// ImageEffects

QDebug operator<<(QDebug debug, const Traits::ImageEffects::Blur &ref)
{
    using namespace Traits::ImageEffects;
    QDebugStateSaver stateSaver(debug);
    debug.nospace();
    debug << "Blur" << '(';
    debug << (const void *)&ref;
    debug << ", strength=" << ref.strength();
    debug << ')';
    return debug;
}

QDebug operator<<(QDebug debug, const Traits::ImageEffects::Pixelate &ref)
{
    using namespace Traits::ImageEffects;
    QDebugStateSaver stateSaver(debug);
    debug.nospace();
    debug << "Pixelate" << '(';
    debug << (const void *)&ref;
    debug << ", strength=" << ref.strength();
    debug << ')';
    return debug;
}

// Optionals
// clang-format off
#define OPTIONAL_DEBUG_DEF(ClassName)\
QDebug operator<<(QDebug debug, const Traits::ClassName::Opt &optional)\
{\
    using namespace Traits;\
    QDebugStateSaver stateSaver(debug);\
    debug.nospace();\
    debug << "Opt" << '<';\
    if (optional.has_value()) {\
        debug << optional.value();\
    } else {\
        debug << #ClassName << "(0x0)";\
    }\
    debug << ">(" << &optional << ')';\
    return debug;\
}
// clang-format on
OPTIONAL_DEBUG_DEF(Geometry)
OPTIONAL_DEBUG_DEF(Interactive)
OPTIONAL_DEBUG_DEF(Visual)
OPTIONAL_DEBUG_DEF(Stroke)
OPTIONAL_DEBUG_DEF(Fill)
OPTIONAL_DEBUG_DEF(Highlight)
OPTIONAL_DEBUG_DEF(Arrow)
OPTIONAL_DEBUG_DEF(Text)
OPTIONAL_DEBUG_DEF(Shadow)
OPTIONAL_DEBUG_DEF(Meta::Delete)
OPTIONAL_DEBUG_DEF(Meta::Crop)
OPTIONAL_DEBUG_DEF(Meta::Transform)
#undef OPTIONAL_DEBUG_DEF

QDebug operator<<(QDebug debug, const Traits::OptTuple &optTuple)
{
    using namespace Traits;
    QDebugStateSaver stateSaver(debug);
    debug.nospace();
    debug << "OptTuple" << '(';
    debug << (const void *)&optTuple;
    debug << ",\n  " << std::get<Traits::Geometry::Opt>(optTuple);
    debug << ",\n  " << std::get<Traits::Interactive::Opt>(optTuple);
    debug << ",\n  " << std::get<Traits::Visual::Opt>(optTuple);
    debug << ",\n  " << std::get<Traits::Stroke::Opt>(optTuple);
    debug << ",\n  " << std::get<Traits::Fill::Opt>(optTuple);
    debug << ",\n  " << std::get<Traits::Highlight::Opt>(optTuple);
    debug << ",\n  " << std::get<Traits::Arrow::Opt>(optTuple);
    debug << ",\n  " << std::get<Traits::Text::Opt>(optTuple);
    debug << ",\n  " << std::get<Traits::Shadow::Opt>(optTuple);
    debug << ",\n  " << std::get<Traits::Meta::Delete::Opt>(optTuple);
    debug << ",\n  " << std::get<Traits::Meta::Crop::Opt>(optTuple);
    debug << ",\n  " << std::get<Traits::Meta::Transform::Opt>(optTuple);
    debug << ')';
    return debug;
}

#include "moc_traits.cpp"
