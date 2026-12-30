#include "documentscanner.h"

#include <QFileInfo>
#include <QImage>
#include <QImageReader>
#include <QImageWriter>
#include <QPointF>
#include <QtConcurrent/QtConcurrent>

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace {

// Rows in bands of 32, one band a task.
template<typename Body>
void bands(int rows, Body body)
{
    std::vector<int> starts;
    for (int y = 0; y < rows; y += 32)
        starts.push_back(y);
    QtConcurrent::blockingMap(starts, [&](int from) {
        for (int y = from; y < std::min(rows, from + 32); ++y)
            body(y);
    });
}

QImage readUpright(const QString &path)
{
    QImageReader reader(path);
    reader.setAutoTransform(true);
    return reader.read().convertToFormat(QImage::Format_RGB888);
}

// A box blur of a grey image, radius r, in two passes.
void boxBlur(std::vector<float> &values, int width, int height, int r)
{
    std::vector<float> out(values.size());
    for (int y = 0; y < height; ++y) {
        float sum = 0;
        int count = 0;
        for (int x = -r; x < width + r; ++x) {
            if (x + r < width) { sum += values[size_t(y) * width + size_t(x + r)]; ++count; }
            if (x - r - 1 >= 0) { sum -= values[size_t(y) * width + size_t(x - r - 1)]; --count; }
            if (x >= 0 && x < width) out[size_t(y) * width + size_t(x)] = sum / std::max(count, 1);
        }
    }
    for (int x = 0; x < width; ++x) {
        float sum = 0;
        int count = 0;
        for (int y = -r; y < height + r; ++y) {
            if (y + r < height) { sum += out[size_t(y + r) * width + size_t(x)]; ++count; }
            if (y - r - 1 >= 0) { sum -= out[size_t(y - r - 1) * width + size_t(x)]; --count; }
            if (y >= 0 && y < height) values[size_t(y) * width + size_t(x)] = sum / std::max(count, 1);
        }
    }
}

double cross(QPointF o, QPointF a, QPointF b)
{
    return (a.x() - o.x()) * (b.y() - o.y()) - (a.y() - o.y()) * (b.x() - o.x());
}

double area(const std::array<QPointF, 4> &q)
{
    double sum = 0;
    for (int i = 0; i < 4; ++i)
        sum += q[size_t(i)].x() * q[size_t((i + 1) % 4)].y() - q[size_t((i + 1) % 4)].x() * q[size_t(i)].y();
    return std::abs(sum) / 2;
}

// The 3x3 map from the unit square's corners (0,0) (1,0) (1,1) (0,1) to
// the four points (a projective transform, solved directly).
std::array<double, 9> squareTo(const std::array<QPointF, 4> &p)
{
    const double x0 = p[0].x(), y0 = p[0].y(), x1 = p[1].x(), y1 = p[1].y();
    const double x2 = p[2].x(), y2 = p[2].y(), x3 = p[3].x(), y3 = p[3].y();
    const double dx1 = x1 - x2, dx2 = x3 - x2, dy1 = y1 - y2, dy2 = y3 - y2;
    const double sx = x0 - x1 + x2 - x3, sy = y0 - y1 + y2 - y3;
    const double det = dx1 * dy2 - dx2 * dy1;
    double g = 0, h = 0;
    if (std::abs(det) > 1e-12) {
        g = (sx * dy2 - dx2 * sy) / det;
        h = (dx1 * sy - sx * dy1) / det;
    }
    return { x1 - x0 + g * x1, x3 - x0 + h * x3, x0,
             y1 - y0 + g * y1, y3 - y0 + h * y3, y0,
             g, h, 1 };
}

} // namespace

DocumentScanner::DocumentScanner(QObject *parent)
    : QObject(parent)
{
}

void DocumentScanner::setBusy(bool busy)
{
    if (busy == busy_)
        return;
    busy_ = busy;
    Q_EMIT busyChanged();
}

QVariantList DocumentScanner::findPage(const QImage &image, bool *found)
{
    const QVariantList whole = { 0.0, 0.0, 1.0, 0.0, 1.0, 1.0, 0.0, 1.0 };
    if (found)
        *found = false;
    if (image.isNull())
        return whole;
    // A small grey copy, smoothed
    const QImage small = image.scaled(480, 480, Qt::KeepAspectRatio, Qt::SmoothTransformation)
                             .convertToFormat(QImage::Format_Grayscale8);
    const int width = small.width(), height = small.height();
    std::vector<float> grey(size_t(width) * height);
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x)
            grey[size_t(y) * width + x] = small.constScanLine(y)[x];
    boxBlur(grey, width, height, 2);
    // Otsu's threshold: the page brighter than what it lies on
    std::array<int, 256> histogram = {};
    for (float v : grey)
        ++histogram[size_t(std::clamp(int(v), 0, 255))];
    const double total = double(grey.size());
    double sumAll = 0;
    for (int i = 0; i < 256; ++i)
        sumAll += i * double(histogram[size_t(i)]);
    double sumBelow = 0, weightBelow = 0, bestVariance = -1;
    int threshold = 128;
    for (int t = 0; t < 256; ++t) {
        weightBelow += histogram[size_t(t)];
        if (weightBelow == 0 || weightBelow == total)
            continue;
        sumBelow += t * double(histogram[size_t(t)]);
        const double meanBelow = sumBelow / weightBelow;
        const double meanAbove = (sumAll - sumBelow) / (total - weightBelow);
        const double variance = weightBelow * (total - weightBelow) * (meanBelow - meanAbove) * (meanBelow - meanAbove);
        if (variance > bestVariance) {
            bestVariance = variance;
            threshold = t;
        }
    }
    // The largest bright region
    std::vector<int> label(grey.size(), 0);
    int bestLabel = 0;
    size_t bestSize = 0;
    std::vector<int> stack;
    int next = 0;
    for (int start = 0; start < int(grey.size()); ++start) {
        if (label[size_t(start)] || grey[size_t(start)] <= threshold)
            continue;
        ++next;
        size_t size = 0;
        stack.assign(1, start);
        label[size_t(start)] = next;
        while (!stack.empty()) {
            const int at = stack.back();
            stack.pop_back();
            ++size;
            const int x = at % width, y = at / width;
            const int neighbours[4] = { x > 0 ? at - 1 : -1, x + 1 < width ? at + 1 : -1,
                                        y > 0 ? at - width : -1, y + 1 < height ? at + width : -1 };
            for (int n : neighbours)
                if (n >= 0 && !label[size_t(n)] && grey[size_t(n)] > threshold) {
                    label[size_t(n)] = next;
                    stack.push_back(n);
                }
        }
        if (size > bestSize) {
            bestSize = size;
            bestLabel = next;
        }
    }
    if (bestSize < grey.size() / 10)
        return whole;
    // Its outline: the outermost pixels of each row, and their convex hull
    std::vector<QPointF> points;
    for (int y = 0; y < height; ++y) {
        int first = -1, last = -1;
        for (int x = 0; x < width; ++x)
            if (label[size_t(y) * width + x] == bestLabel) {
                if (first < 0) first = x;
                last = x;
            }
        if (first >= 0) {
            points.emplace_back(first, y);
            points.emplace_back(last + 1, y);
        }
    }
    std::sort(points.begin(), points.end(), [](QPointF a, QPointF b) {
        return a.x() < b.x() || (a.x() == b.x() && a.y() < b.y());
    });
    std::vector<QPointF> hull(2 * points.size());
    size_t k = 0;
    for (size_t i = 0; i < points.size(); ++i) {
        while (k >= 2 && cross(hull[k - 2], hull[k - 1], points[i]) <= 0) --k;
        hull[k++] = points[i];
    }
    for (size_t i = points.size() - 1, lower = k + 1; i > 0; --i) {
        while (k >= lower && cross(hull[k - 2], hull[k - 1], points[i - 1]) <= 0) --k;
        hull[k++] = points[i - 1];
    }
    hull.resize(k > 1 ? k - 1 : k);
    if (hull.size() < 4)
        return whole;
    // Four hull points: the extremes along the diagonals, then each moved
    // to the hull point that makes the quadrilateral largest.
    std::array<QPointF, 4> quad = { hull[0], hull[0], hull[0], hull[0] };
    for (QPointF p : hull) {
        if (p.x() + p.y() < quad[0].x() + quad[0].y()) quad[0] = p;	// top left
        if (p.x() - p.y() > quad[1].x() - quad[1].y()) quad[1] = p;	// top right
        if (p.x() + p.y() > quad[2].x() + quad[2].y()) quad[2] = p;	// bottom right
        if (p.x() - p.y() < quad[3].x() - quad[3].y()) quad[3] = p;	// bottom left
    }
    for (int round = 0; round < 3; ++round)
        for (size_t corner = 0; corner < 4; ++corner) {
            std::array<QPointF, 4> best = quad;
            double bestArea = area(quad);
            for (QPointF p : hull) {
                std::array<QPointF, 4> trial = quad;
                trial[corner] = p;
                const double a = area(trial);
                bool convex = true;
                for (int i = 0; i < 4; ++i)
                    if (cross(trial[size_t(i)], trial[size_t((i + 1) % 4)], trial[size_t((i + 2) % 4)]) <= 0)
                        convex = false;
                if (convex && a > bestArea) {
                    bestArea = a;
                    best = trial;
                }
            }
            quad = best;
        }
    const double page = area(quad), frame = double(width) * height;
    if (page < 0.15 * frame || page > 0.97 * frame)
        return whole;
    if (found)
        *found = true;
    QVariantList corners;
    for (QPointF p : quad)
        corners << std::clamp(p.x() / width, 0.0, 1.0) << std::clamp(p.y() / height, 0.0, 1.0);
    return corners;
}

QImage DocumentScanner::flatten(const QImage &source, const QVariantList &corners, const QString &style)
{
    if (source.isNull() || corners.size() != 8)
        return {};
    const QImage image = source.convertToFormat(QImage::Format_RGB888);
    std::array<QPointF, 4> quad;
    for (int i = 0; i < 4; ++i)
        quad[size_t(i)] = QPointF(corners[2 * i].toDouble() * image.width(), corners[2 * i + 1].toDouble() * image.height());
    const auto length = [](QPointF a, QPointF b) { return std::hypot(a.x() - b.x(), a.y() - b.y()); };
    double width = std::max(length(quad[0], quad[1]), length(quad[3], quad[2]));
    double height = std::max(length(quad[0], quad[3]), length(quad[1], quad[2]));
    const double cap = 4096.0 / std::max(width, height);
    if (cap < 1) {
        width *= cap;
        height *= cap;
    }
    const int w = std::max(16, int(width)), h = std::max(16, int(height));
    const std::array<double, 9> m = squareTo(quad);
    QImage out(w, h, QImage::Format_RGB888);
    const int sw = image.width(), sh = image.height();
    bands(h, [&](int y) {
        uchar *row = out.scanLine(y);
        const double v = (y + 0.5) / h;
        for (int x = 0; x < w; ++x) {
            const double u = (x + 0.5) / w;
            const double z = m[6] * u + m[7] * v + m[8];
            const double sx = (m[0] * u + m[1] * v + m[2]) / z - 0.5, sy = (m[3] * u + m[4] * v + m[5]) / z - 0.5;
            const int x0 = std::clamp(int(std::floor(sx)), 0, sw - 2), y0 = std::clamp(int(std::floor(sy)), 0, sh - 2);
            const double fx = std::clamp(sx - x0, 0.0, 1.0), fy = std::clamp(sy - y0, 0.0, 1.0);
            const uchar *a = image.constScanLine(y0) + 3 * x0, *b = image.constScanLine(y0 + 1) + 3 * x0;
            for (int c = 0; c < 3; ++c) {
                const double top = a[c] * (1 - fx) + a[3 + c] * fx, bottom = b[c] * (1 - fx) + b[3 + c] * fx;
                row[3 * x + c] = uchar(std::lround(top * (1 - fy) + bottom * fy));
            }
        }
    });
    if (style == QLatin1String("original"))
        return out;
    // The page's light, from a heavily blurred small copy of its luma; each
    // pixel over it, so paper comes out white, then the ink deepened.
    const int bw = std::max(8, w / 8), bh = std::max(8, h / 8);
    std::vector<float> light(size_t(bw) * bh);
    const QImage tiny = out.scaled(bw, bh, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    for (int y = 0; y < bh; ++y)
        for (int x = 0; x < bw; ++x) {
            const uchar *p = tiny.constScanLine(y) + 3 * x;
            light[size_t(y) * bw + x] = 0.299f * p[0] + 0.587f * p[1] + 0.114f * p[2];
        }
    // The brightest of the neighbourhood first (the paper, not the ink)
    std::vector<float> paper(light.size());
    const int r = 3;
    for (int y = 0; y < bh; ++y)
        for (int x = 0; x < bw; ++x) {
            float most = 0;
            for (int dy = -r; dy <= r; ++dy)
                for (int dx = -r; dx <= r; ++dx) {
                    const int yy = std::clamp(y + dy, 0, bh - 1), xx = std::clamp(x + dx, 0, bw - 1);
                    most = std::max(most, light[size_t(yy) * bw + xx]);
                }
            paper[size_t(y) * bw + x] = most;
        }
    boxBlur(paper, bw, bh, 4);
    const bool grey = style == QLatin1String("grey");
    bands(h, [&](int y) {
        uchar *row = out.scanLine(y);
        const float gy = std::clamp((y + 0.5f) / h * bh - 0.5f, 0.0f, float(bh - 1));
        const int y0 = std::min(int(gy), bh - 2 < 0 ? 0 : bh - 2);
        const float fy = gy - y0;
        for (int x = 0; x < w; ++x) {
            const float gx = std::clamp((x + 0.5f) / w * bw - 0.5f, 0.0f, float(bw - 1));
            const int x0 = std::min(int(gx), bw - 2 < 0 ? 0 : bw - 2);
            const float fx = gx - x0;
            const float l = (paper[size_t(y0) * bw + x0] * (1 - fx) + paper[size_t(y0) * bw + x0 + 1] * fx) * (1 - fy) +
                            (paper[size_t(y0 + 1) * bw + x0] * (1 - fx) + paper[size_t(y0 + 1) * bw + x0 + 1] * fx) * fy;
            const float gain = 245.0f / std::max(l, 24.0f);
            uchar *p = row + 3 * x;
            if (grey) {
                const float value = (0.299f * p[0] + 0.587f * p[1] + 0.114f * p[2]) * gain / 255.0f;
                const uchar g = uchar(std::clamp(std::pow(std::clamp(value, 0.0f, 1.0f), 1.6f) * 255.0f, 0.0f, 255.0f));
                p[0] = p[1] = p[2] = g;
            } else {
                for (int c = 0; c < 3; ++c) {
                    const float value = std::clamp(p[c] * gain / 255.0f, 0.0f, 1.0f);
                    p[c] = uchar(std::clamp(std::pow(value, 1.4f) * 255.0f, 0.0f, 255.0f));
                }
            }
        }
    });
    return out;
}

void DocumentScanner::detect(const QString &path)
{
    setBusy(true);
    QtConcurrent::run([path] {
        bool found = false;
        const QVariantList corners = findPage(readUpright(path), &found);
        return std::make_pair(corners, found);
    }).then(this, [this, path](const std::pair<QVariantList, bool> &result) {
        setBusy(false);
        Q_EMIT detected(path, result.first, result.second);
    });
}

void DocumentScanner::scan(const QString &path, const QVariantList &corners, const QString &style)
{
    setBusy(true);
    QtConcurrent::run([path, corners, style] {
        const QImage page = flatten(readUpright(path), corners, style);
        if (page.isNull())
            return QStringLiteral("!The page could not be cut out");
        const QFileInfo info(path);
        const QString target = info.absolutePath() + QLatin1Char('/') + info.completeBaseName() + QStringLiteral("_scan.jpg");
        QImageWriter writer(target, "jpeg");
        writer.setQuality(92);
        return writer.write(page) ? target : QStringLiteral("!") + writer.errorString();
    }).then(this, [this](const QString &result) {
        setBusy(false);
        if (result.startsWith(QLatin1Char('!')))
            Q_EMIT scanned({}, result.mid(1));
        else
            Q_EMIT scanned(result, {});
    });
}
