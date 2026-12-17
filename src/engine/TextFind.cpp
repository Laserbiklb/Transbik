#include "TextFind.h"
#include "Ml.h"
#include <QFile>
#include <QHash>
#include <QTextStream>
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <map>
#include <numeric>

namespace TextFind {

// ---------------------------------------------------------------- помощники картинок
namespace detail {

QImage resizeLinear(const QImage &src0, int W, int H) {
    // Точь-в-точь cv2.resize(INTER_LINEAR) для 8 бит: веса в целых числах (2048 = 1), проход по строкам в int,
    // проход по столбцам — как векторный код OpenCV: ((a >> 4)·β >> 16) + ((b >> 4)·β >> 16), потом (+2) >> 2
    const QImage src = src0.format() == QImage::Format_RGB888 ? src0 : src0.convertToFormat(QImage::Format_RGB888);
    QImage out(W, H, QImage::Format_RGB888);
    const int sw = src.width(), sh = src.height();
    if (sw <= 0 || sh <= 0 || W <= 0 || H <= 0)
        return out;
    struct Tap { int i0, i1; short a0, a1; };
    auto taps = [](int n, int srcN) {
        const double scale = 1.0 / (double(n) / srcN);
        std::vector<Tap> t(static_cast<size_t>(n));
        for (int d = 0; d < n; ++d) {
            float f = float((d + 0.5) * scale - 0.5);
            int s = int(std::floor(f));
            f -= float(s);
            if (s < 0) {
                f = 0;
                s = 0;
            }
            if (s >= srcN - 1) {
                f = 0;
                s = srcN - 1;
            }
            const short a0 = short(std::lrint((1.0f - f) * 2048.0f)), a1 = short(std::lrint(f * 2048.0f));
            t[size_t(d)] = {s, qMin(s + 1, srcN - 1), a0, a1};
        }
        return t;
    };
    const std::vector<Tap> tx = taps(W, sw), ty = taps(H, sh);
    std::vector<int> rowA(size_t(W) * 3), rowB(size_t(W) * 3);
    auto horiz = [&](int y, std::vector<int> &row) {
        const uchar *s = src.constScanLine(y);
        for (int x = 0; x < W; ++x) {
            const Tap &t = tx[size_t(x)];
            for (int c = 0; c < 3; ++c)
                row[size_t(x) * 3 + c] = t.i0 == t.i1 || t.a1 == 0 ? s[t.i0 * 3 + c] * 2048 : s[t.i0 * 3 + c] * t.a0 + s[t.i1 * 3 + c] * t.a1;
        }
    };
    int haveA = -1, haveB = -1;
    for (int y = 0; y < H; ++y) {
        const Tap &t = ty[size_t(y)];
        if (haveA != t.i0) {
            if (haveB == t.i0) {
                std::swap(rowA, rowB);
                std::swap(haveA, haveB);
            } else {
                horiz(t.i0, rowA);
                haveA = t.i0;
            }
        }
        if (haveB != t.i1) {
            horiz(t.i1, rowB);
            haveB = t.i1;
        }
        uchar *o = out.scanLine(y);
        for (int k = 0; k < W * 3; ++k) {
            const int s0 = std::clamp(rowA[size_t(k)] >> 4, -32768, 32767), s1 = std::clamp(rowB[size_t(k)] >> 4, -32768, 32767);
            const int r = ((s0 * t.a0) >> 16) + ((s1 * t.a1) >> 16);
            o[k] = uchar(std::clamp((r + 2) >> 2, 0, 255));
        }
    }
    return out;
}

std::vector<uint8_t> gray(const QImage &rgb) {
    const int w = rgb.width(), h = rgb.height();
    std::vector<uint8_t> g(size_t(w) * h);
    for (int y = 0; y < h; ++y) {
        const uchar *s = rgb.constScanLine(y);
        for (int x = 0; x < w; ++x, s += 3)
            g[size_t(y) * w + x] = uint8_t((s[0] * 4899 + s[1] * 9617 + s[2] * 1868 + (1 << 13)) >> 14);
    }
    return g;
}

int otsu(const std::vector<uint8_t> &g) {
    double hist[256] = {0};
    for (uint8_t v : g)
        hist[v] += 1;
    const double scale = 1.0 / qMax<size_t>(1, g.size());
    double mu = 0;
    for (int i = 0; i < 256; ++i)
        mu += i * hist[i] * scale;
    double q1 = 0, mu1 = 0, maxSigma = 0;
    int maxVal = 0;
    for (int i = 0; i < 256; ++i) {
        const double p = hist[i] * scale;
        mu1 *= q1;
        q1 += p;
        const double q2 = 1.0 - q1;
        if (std::min(q1, q2) < FLT_EPSILON || std::max(q1, q2) > 1.0 - FLT_EPSILON)
            continue;
        mu1 = (mu1 + i * p) / q1;
        const double mu2 = (mu - q1 * mu1) / q2;
        const double sigma = q1 * q2 * (mu1 - mu2) * (mu1 - mu2);
        if (sigma > maxSigma) {
            maxSigma = sigma;
            maxVal = i;
        }
    }
    return maxVal;
}

namespace {
// медиана набора чисел (чётное число — среднее двух средних, как np.median)
float median(std::vector<float> v) {
    if (v.empty())
        return 0;
    const size_t n = v.size(), m = n / 2;
    std::nth_element(v.begin(), v.begin() + m, v.end());
    const float hi = v[m];
    if (n % 2)
        return hi;
    const float lo = *std::max_element(v.begin(), v.begin() + m);
    return (lo + hi) / 2.0f;
}
}

std::vector<uint8_t> roughTextMask(const QImage &crop) {
    const int w = crop.width(), h = crop.height();
    std::vector<uint8_t> m(size_t(w) * h, 0);
    if (h < 6 || w < 6)
        return m;
    // фон — медиана края блока (две точки в толщину); доля края, близкая к нему
    std::vector<float> ch[3];
    auto take = [&](int x, int y) {
        const uchar *p = crop.constScanLine(y) + x * 3;
        for (int c = 0; c < 3; ++c)
            ch[c].push_back(p[c]);
    };
    for (int y = 0; y < 2; ++y)
        for (int x = 0; x < w; ++x)
            take(x, y);
    for (int y = h - 2; y < h; ++y)
        for (int x = 0; x < w; ++x)
            take(x, y);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < 2; ++x)
            take(x, y);
    for (int y = 0; y < h; ++y)
        for (int x = w - 2; x < w; ++x)
            take(x, y);
    const float bg[3] = {median(ch[0]), median(ch[1]), median(ch[2])};
    size_t close = 0;
    for (size_t i = 0; i < ch[0].size(); ++i) {
        const float d0 = ch[0][i] - bg[0], d1 = ch[1][i] - bg[1], d2 = ch[2][i] - bg[2];
        close += std::sqrt(d0 * d0 + d1 * d1 + d2 * d2) < 26.0f;
    }
    const double uni = double(close) / double(qMax<size_t>(1, ch[0].size()));
    if (uni > 0.8) {
        for (int y = 0; y < h; ++y) {
            const uchar *p = crop.constScanLine(y);
            for (int x = 0; x < w; ++x, p += 3) {
                const float d0 = p[0] - bg[0], d1 = p[1] - bg[1], d2 = p[2] - bg[2];
                m[size_t(y) * w + x] = std::sqrt(d0 * d0 + d1 * d1 + d2 * d2) > 60.0f;
            }
        }
    } else {
        const std::vector<uint8_t> g = gray(crop);
        const int t = otsu(g);
        size_t on = 0;
        for (size_t i = 0; i < g.size(); ++i)
            on += (m[i] = g[i] > t);
        if (double(on) / double(g.size()) > 0.5)
            for (uint8_t &v : m)
                v = 1 - v;
    }
    return m;
}

std::vector<Line> splitLines(const std::vector<uint8_t> &mask, int w, int h) {
    std::vector<Line> lines;
    long long total = 0;
    std::vector<long long> rows(size_t(h), 0);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            rows[size_t(y)] += mask[size_t(y) * w + x];
    for (long long r : rows)
        total += r;
    if (total < 8)
        return lines;
    const long long rmax = *std::max_element(rows.begin(), rows.end());
    const double lim = std::max(1.0, 0.02 * double(rmax));
    std::vector<std::pair<int, int>> runs;
    int start = -1;
    for (int y = 0; y < h; ++y) {
        const bool on = double(rows[size_t(y)]) > lim;
        if (on && start < 0)
            start = y;
        else if (!on && start >= 0) {
            runs.push_back({start, y});
            start = -1;
        }
    }
    if (start >= 0)
        runs.push_back({start, h});
    if (runs.empty())
        return lines;
    std::vector<int> heights;
    for (auto &r : runs)
        heights.push_back(r.second - r.first);
    std::sort(heights.begin(), heights.end());
    double med = heights[heights.size() / 2];
    std::vector<float> big;
    for (auto &r : runs)
        if (r.second - r.first >= 0.5 * med)
            big.push_back(float(r.second - r.first));
    if (big.empty())
        for (auto &r : runs)
            big.push_back(float(r.second - r.first));
    med = median(big);
    // точки над i, запятые, хвостики — к ближайшей строке
    std::vector<std::pair<int, int>> merged;
    for (auto [a, b] : runs) {
        if (!merged.empty() && (b - a) < 0.45 * med && (a - merged.back().second) < 0.35 * med)
            merged.back().second = b;
        else if (!merged.empty() && (merged.back().second - merged.back().first) < 0.45 * med && (a - merged.back().second) < 0.35 * med)
            merged.back().second = b;
        else
            merged.push_back({a, b});
    }
    std::vector<double> mass;
    for (auto [a, b] : merged) {
        if ((b - a) < std::max(3.0, 0.3 * med))
            continue;
        int x0 = -1, x1 = -1;
        long long sum = 0;
        for (int x = 0; x < w; ++x) {
            long long col = 0;
            for (int y = a; y < b; ++y)
                col += mask[size_t(y) * w + x];
            if (col > 0) {
                if (x0 < 0)
                    x0 = x;
                x1 = x;
            }
            sum += col;
        }
        if (x0 < 0)
            continue;
        lines.push_back({a, b, x0, x1 + 1});
        mass.push_back(double(sum));
    }
    if (lines.size() > 1) { // строки-«мусор» (несколько случайных точек) не считаем
        const double top = *std::max_element(mass.begin(), mass.end());
        std::vector<Line> kept;
        for (size_t i = 0; i < lines.size(); ++i)
            if (mass[i] >= 0.12 * top)
                kept.push_back(lines[i]);
        lines = kept;
    }
    return lines;
}

} // namespace detail

using namespace detail;

// ---------------------------------------------------------------- справочник букв
QStringList readCharDict(const QString &ymlPath, QString *error) {
    QFile f(ymlPath);
    QStringList out;
    if (!f.open(QIODevice::ReadOnly)) {
        if (error)
            *error = QStringLiteral("Не удалось открыть «%1»").arg(ymlPath);
        return out;
    }
    const QStringList lines = QString::fromUtf8(f.readAll()).split(QLatin1Char('\n'));
    bool inPost = false, inDict = false;
    for (QString line : lines) {
        if (line.endsWith(QLatin1Char('\r')))
            line.chop(1);
        if (!line.startsWith(QLatin1Char(' ')) && !line.isEmpty()) {
            inPost = line.startsWith(QLatin1String("PostProcess:"));
            inDict = false;
            continue;
        }
        if (!inPost)
            continue;
        // только отступ слева: сам знак может быть пробелом другого вида
        int lead = 0;
        while (lead < line.size() && line[lead] == QLatin1Char(' '))
            ++lead;
        const QString t = line.mid(lead);
        if (t.startsWith(QLatin1String("character_dict:"))) {
            inDict = true;
            continue;
        }
        if (!inDict)
            continue;
        if (t.isEmpty())
            continue;
        if (!t.startsWith(QLatin1String("- "))) { // список кончился
            inDict = false;
            continue;
        }
        // значение после «- »: в одинарных кавычках ('' — сама кавычка), в двойных (с \-escape) или как есть
        QString v = line.mid(line.indexOf(QLatin1String("- ")) + 2);
        if (v.startsWith(QLatin1Char('\'')) && v.endsWith(QLatin1Char('\'')) && v.size() >= 2) {
            v = v.mid(1, v.size() - 2).replace(QLatin1String("''"), QLatin1String("'"));
        } else if (v.startsWith(QLatin1Char('"')) && v.endsWith(QLatin1Char('"')) && v.size() >= 2) {
            const QString body = v.mid(1, v.size() - 2);
            QString r;
            for (int i = 0; i < body.size(); ++i) {
                if (body[i] == QLatin1Char('\\') && i + 1 < body.size()) {
                    const QChar e = body[++i];
                    if (e == QLatin1Char('n'))
                        r += QLatin1Char('\n');
                    else if (e == QLatin1Char('t'))
                        r += QLatin1Char('\t');
                    else if (e == QLatin1Char('x') && i + 2 < body.size()) {
                        r += QChar(body.mid(i + 1, 2).toUShort(nullptr, 16));
                        i += 2;
                    } else if (e == QLatin1Char('u') && i + 4 < body.size()) {
                        r += QChar(body.mid(i + 1, 4).toUShort(nullptr, 16));
                        i += 4;
                    } else if (e == QLatin1Char('U') && i + 8 < body.size()) {
                        const char32_t cp = body.mid(i + 1, 8).toUInt(nullptr, 16);
                        r += QString::fromUcs4(&cp, 1);
                        i += 8;
                    } else {
                        r += e;
                    }
                } else {
                    r += body[i];
                }
            }
            v = r;
        }
        out << v;
    }
    if (out.isEmpty()) {
        if (error)
            *error = QStringLiteral("В «%1» нет списка букв").arg(ymlPath);
        return out;
    }
    out.prepend(QStringLiteral("blank"));
    out << QStringLiteral(" ");
    return out;
}

// ---------------------------------------------------------------- порядок и повторы
std::vector<Box> readingOrder(std::vector<Box> boxes, int pageW, int pageH) {
    Q_UNUSED(pageH);
    std::stable_sort(boxes.begin(), boxes.end(), [](const Box &a, const Box &b) { return a.y < b.y; });
    std::vector<std::vector<Box>> rows;
    for (const Box &b : boxes) {
        const double cy = b.y + b.h / 2.0;
        bool placed = false;
        for (auto &r : rows) {
            double y0 = 1e300, y1 = -1e300;
            for (const Box &x : r) {
                y0 = std::min(y0, x.y);
                y1 = std::max(y1, x.y + x.h);
            }
            if (y0 <= cy && cy <= y1 && (y1 - y0) < pageW * 0.6) {
                r.push_back(b);
                placed = true;
                break;
            }
        }
        if (!placed)
            rows.push_back({b});
    }
    auto top = [](const std::vector<Box> &r) {
        double y = 1e300;
        for (const Box &x : r)
            y = std::min(y, x.y);
        return y;
    };
    std::stable_sort(rows.begin(), rows.end(), [&](const auto &a, const auto &b) { return top(a) < top(b); });
    std::vector<Box> out;
    for (auto &r : rows) {
        std::stable_sort(r.begin(), r.end(), [](const Box &a, const Box &b) { return a.x < b.x; });
        out.insert(out.end(), r.begin(), r.end());
    }
    return out;
}

std::vector<Box> suppress(std::vector<Box> boxes) {
    std::stable_sort(boxes.begin(), boxes.end(), [](const Box &a, const Box &b) { return a.score > b.score; });
    std::vector<Box> keep;
    for (const Box &b : boxes) {
        bool dup = false;
        for (const Box &k : keep) {
            const double ix = std::max(0.0, std::min(b.x + b.w, k.x + k.w) - std::max(b.x, k.x));
            const double iy = std::max(0.0, std::min(b.y + b.h, k.y + k.h) - std::max(b.y, k.y));
            const double inter = ix * iy, uni = b.w * b.h + k.w * k.h - inter, small = std::min(b.w * b.h, k.w * k.h);
            const double iou = uni > 0 ? inter / uni : 0.0, cover = small > 0 ? inter / small : 0.0;
            if (iou > 0.45 || cover > 0.8) {
                dup = true;
                break;
            }
        }
        if (!dup)
            keep.push_back(b);
    }
    return keep;
}

// ---------------------------------------------------------------- простой пузырь
namespace {
// Связные области (4 или 8 соседей): номер области у каждой точки (0 — фон), номера в порядке первой встречи при обходе строк
std::vector<int> components(const std::vector<uint8_t> &on, int w, int h, bool eight, int *count) {
    std::vector<int> lab(on.size(), 0);
    int n = 0;
    std::vector<int> stack;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const size_t k = size_t(y) * w + x;
            if (!on[k] || lab[k])
                continue;
            lab[k] = ++n;
            stack.push_back(int(k));
            while (!stack.empty()) {
                const int p = stack.back();
                stack.pop_back();
                const int px = p % w, py = p / w;
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx) {
                        if ((dx == 0 && dy == 0) || (!eight && dx != 0 && dy != 0))
                            continue;
                        const int nx = px + dx, ny = py + dy;
                        if (nx < 0 || ny < 0 || nx >= w || ny >= h)
                            continue;
                        const size_t q = size_t(ny) * w + nx;
                        if (on[q] && !lab[q]) {
                            lab[q] = n;
                            stack.push_back(int(q));
                        }
                    }
            }
        }
    if (count)
        *count = n;
    return lab;
}
}

bool isSimple(const QImage &page0, const Box &b) {
    const QImage page = page0.format() == QImage::Format_RGB888 ? page0 : page0.convertToFormat(QImage::Format_RGB888);
    const int H = page.height(), W = page.width();
    const int bx = int(b.x), by = int(b.y), bw = int(b.w), bh = int(b.h);
    const int pad = int(std::max(6.0, 0.14 * std::min(bw, bh)));
    const bool bubble = b.cls == QLatin1String("text_bubble");
    const int reach = bubble ? int(std::max(double(pad), 0.5 * std::min(bw, bh))) : pad;
    const int x0 = std::max(0, bx - reach), y0 = std::max(0, by - reach), x1 = std::min(W, bx + bw + reach), y1 = std::min(H, by + bh + reach);
    const int w = x1 - x0, h = y1 - y0;
    if (h < 8 || w < 8)
        return false;
    const int ix0 = bx - x0, iy0 = by - y0;
    // рамка блока внутри куска (как срез numpy: обрезается по куску)
    const int ia = qBound(0, ix0, w), ib = qBound(0, ix0 + bw, w), ja = qBound(0, iy0, h), jb = qBound(0, iy0 + bh, h);
    if (ib <= ia || jb <= ja)
        return false;
    // цвет фона — самый частый цвет внутри рамки (по 5 бит на канал)
    std::map<int, int> freq;
    for (int y = ja; y < jb; ++y) {
        const uchar *p = page.constScanLine(y0 + y) + (x0 + ia) * 3;
        for (int x = ia; x < ib; ++x, p += 3)
            ++freq[((p[0] >> 3) << 10) | ((p[1] >> 3) << 5) | (p[2] >> 3)];
    }
    int top = 0, best = -1;
    for (auto [k, c] : freq)
        if (c > best) {
            best = c;
            top = k;
        }
    const float center[3] = {float((top >> 10) & 31) * 8 + 4, float((top >> 5) & 31) * 8 + 4, float(top & 31) * 8 + 4};
    std::vector<float> near[3];
    long innerN = 0, nearN = 0;
    for (int y = ja; y < jb; ++y) {
        const uchar *p = page.constScanLine(y0 + y) + (x0 + ia) * 3;
        for (int x = ia; x < ib; ++x, p += 3) {
            const float d0 = p[0] - center[0], d1 = p[1] - center[1], d2 = p[2] - center[2];
            ++innerN;
            if (std::sqrt(d0 * d0 + d1 * d1 + d2 * d2) < 26.0f) {
                ++nearN;
                for (int c = 0; c < 3; ++c)
                    near[c].push_back(p[c]);
            }
        }
    }
    if (double(nearN) / double(innerN) < 0.4)
        return false;
    const float bg[3] = {median(near[0]), median(near[1]), median(near[2])};
    std::vector<float> dist(size_t(w) * h);
    for (int y = 0; y < h; ++y) {
        const uchar *p = page.constScanLine(y0 + y) + x0 * 3;
        for (int x = 0; x < w; ++x, p += 3) {
            const float d0 = p[0] - bg[0], d1 = p[1] - bg[1], d2 = p[2] - bg[2];
            dist[size_t(y) * w + x] = std::sqrt(d0 * d0 + d1 * d1 + d2 * d2);
        }
    }
    // фон пузыря: связная область цвета фона, которая занимает рамку блока
    std::vector<uint8_t> flat(dist.size());
    for (size_t i = 0; i < dist.size(); ++i)
        flat[i] = dist[i] < 26.0f;
    const std::vector<int> lab = components(flat, w, h, false, nullptr);
    std::map<int, long> cnt;
    for (int y = ja; y < jb; ++y)
        for (int x = ia; x < ib; ++x)
            if (const int l = lab[size_t(y) * w + x])
                ++cnt[l];
    if (cnt.empty())
        return false;
    long cMain = -1;
    int main = 0;
    for (auto [l, c] : cnt)
        if (c > cMain || (c == cMain && l > main)) {
            cMain = c;
            main = l;
        }
    if (double(cMain) < 0.45 * bw * bh)
        return false;
    // всё, что целиком окружено фоном пузыря (его «дырки»): заливка снаружи по 4 соседям
    std::vector<uint8_t> outside(size_t(w + 2) * (h + 2), 0);
    {
        const int W2 = w + 2, H2 = h + 2;
        auto free = [&](int x, int y) { // точка куска с рамкой в одну точку вокруг: не фон пузыря
            if (x == 0 || y == 0 || x == W2 - 1 || y == H2 - 1)
                return true;
            return lab[size_t(y - 1) * w + (x - 1)] != main;
        };
        std::vector<int> st{0};
        outside[0] = 1;
        while (!st.empty()) {
            const int p = st.back();
            st.pop_back();
            const int px = p % W2, py = p / W2;
            const int nb[4][2] = {{px - 1, py}, {px + 1, py}, {px, py - 1}, {px, py + 1}};
            for (auto &q : nb) {
                if (q[0] < 0 || q[1] < 0 || q[0] >= W2 || q[1] >= H2)
                    continue;
                const size_t k = size_t(q[1]) * W2 + q[0];
                if (!outside[k] && free(q[0], q[1])) {
                    outside[k] = 1;
                    st.push_back(int(k));
                }
            }
        }
    }
    std::vector<uint8_t> core(size_t(w) * h, 0), fgAll(size_t(w) * h, 0);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const size_t k = size_t(y) * w + x;
            const bool enclosed = lab[k] != main && !outside[size_t(y + 1) * (w + 2) + (x + 1)];
            fgAll[k] = dist[k] > 30.0f;
            core[k] = enclosed && fgAll[k];
        }
    long coreIn = 0;
    for (int y = ja; y < jb; ++y)
        for (int x = ia; x < ib; ++x)
            coreIn += core[size_t(y) * w + x];
    const double area = double(coreIn) / double((jb - ja) * (ib - ia));
    if (area < 0.02 || area > 0.45)
        return false;
    // в середине блока почти всё «не фоновое» должно быть буквами
    const int my = int(bh * 0.14), mx = int(bw * 0.14);
    const int ra = qBound(0, iy0 + my, h), rb = qBound(0, iy0 + bh - my, h), ca = qBound(0, ix0 + mx, w), cb = qBound(0, ix0 + bw - mx, w);
    double cAll = 0, cIn = 0;
    for (int y = ra; y < rb; ++y)
        for (int x = ca; x < cb; ++x) {
            cAll += fgAll[size_t(y) * w + x];
            cIn += core[size_t(y) * w + x];
        }
    if (cAll > 0 && cIn / cAll < 0.85)
        return false;
    if (!bubble) {
        // текст без пузыря: только мелкий текст на ровном фоне
        int n = 0;
        const std::vector<int> l8 = components(core, w, h, true, &n);
        std::vector<long> areas(size_t(n) + 1, 0);
        for (int l : l8)
            if (l)
                ++areas[size_t(l)];
        long amax = 0;
        for (int i = 1; i <= n; ++i)
            amax = std::max(amax, areas[size_t(i)]);
        if (n < 6 || double(amax) > 0.04 * bw * bh)
            return false;
    }
    return true;
}

// ---------------------------------------------------------------- поиск и распознавание
struct Finder::Impl {
    std::unique_ptr<Ml::Model> det, rec;
    QStringList chars;
    QString error;
};

Finder::Finder(const QString &modelsDir, bool readOnly) : d(std::make_unique<Impl>()) {
    const QString detPath = modelsDir + QStringLiteral("/detector.onnx"), recPath = modelsDir + QStringLiteral("/ppocrv6/inference.onnx"),
                  ymlPath = modelsDir + QStringLiteral("/ppocrv6/inference.yml");
    for (const QString &p : {detPath, recPath, ymlPath})
        if (!(readOnly && p == detPath) && !QFile::exists(p)) {
            d->error = QStringLiteral("Нет модели «%1»").arg(p);
            return;
        }
    d->chars = readCharDict(ymlPath, &d->error);
    if (d->chars.isEmpty())
        return;
    if (!readOnly)
        d->det = std::make_unique<Ml::Model>(detPath, QStringLiteral("Поиск текста"));
    d->rec = std::make_unique<Ml::Model>(recPath, QStringLiteral("Распознавание текста"));
    if (d->det && !d->det->ok())
        d->error = d->det->error();
    else if (!d->rec->ok())
        d->error = d->rec->error();
}

Finder::~Finder() = default;
bool Finder::ok() const { return d->error.isEmpty(); }
QString Finder::error() const { return d->error; }
Ml::Model *Finder::detector() { return d->det.get(); }
Ml::Model *Finder::recognizer() { return d->rec.get(); }
const QStringList &Finder::chars() const { return d->chars; }

namespace {
QImage rgb888(const QImage &img) { return img.format() == QImage::Format_RGB888 ? img : img.convertToFormat(QImage::Format_RGB888); }
}

std::vector<Box> Finder::detect(const QImage &page0, double thr) {
    if (!d->det) // Finder только для чтения рамок
        return {};
    const QImage page = rgb888(page0);
    const int h = page.height(), w = page.width();
    auto once = [&](int y0, int th) {
        std::vector<Box> res;
        const QImage part = page.copy(0, y0, w, th);
        const QImage small = resizeLinear(part, 640, 640);
        Ml::Tensor img = Ml::Tensor::floats({1, 3, 640, 640});
        for (int y = 0; y < 640; ++y) {
            const uchar *p = small.constScanLine(y);
            for (int x = 0; x < 640; ++x, p += 3)
                for (int c = 0; c < 3; ++c)
                    img.f[size_t(c) * 640 * 640 + size_t(y) * 640 + x] = p[c] / 255.0f;
        }
        const Ml::Tensor sizes = Ml::Tensor::ints({1, 2}, {w, th});
        const std::vector<Ml::Tensor> out = d->det->run({img, sizes});
        if (out.empty())
            return res;
        const QStringList names = d->det->outputNames();
        const Ml::Tensor *labels = nullptr, *boxes = nullptr, *scores = nullptr;
        for (int i = 0; i < names.size() && i < int(out.size()); ++i) {
            const QString n = names[i].toLower();
            if (n == QLatin1String("labels"))
                labels = &out[size_t(i)];
            else if (n == QLatin1String("boxes"))
                boxes = &out[size_t(i)];
            else if (n == QLatin1String("scores"))
                scores = &out[size_t(i)];
        }
        if (!labels || !boxes || !scores)
            return res;
        const size_t n = scores->f.size();
        for (size_t k = 0; k < n; ++k) {
            const int lab = int(labels->isInt ? labels->i[k] : int64_t(labels->f[k]));
            const QString cls = lab == 1 ? QStringLiteral("text_bubble") : lab == 2 ? QStringLiteral("text_free") : QStringLiteral("bubble");
            const double sc = scores->f[k];
            // текст поверх рисунка (звуки) модель находит менее уверенно — порог для него ниже
            if (cls == QLatin1String("bubble") || sc < (cls == QLatin1String("text_bubble") ? thr : thr * 0.65))
                continue;
            double bx0 = boxes->f[k * 4], by0 = boxes->f[k * 4 + 1], bx1 = boxes->f[k * 4 + 2], by1 = boxes->f[k * 4 + 3];
            bx0 = std::max(0.0, bx0);
            by0 = std::max(0.0, by0);
            bx1 = std::min(double(w), bx1);
            by1 = std::min(double(th), by1);
            if (bx1 - bx0 < 4 || by1 - by0 < 4)
                continue;
            res.push_back({bx0, by0, bx1 - bx0, by1 - by0, cls, sc});
        }
        return res;
    };
    std::vector<Box> boxes;
    if (h <= w * 1.8) {
        boxes = once(0, h);
        // второй проход по двум половинам страницы: мелкий и бледный текст так находится лучше
        if (std::max(h, w) >= 1000) {
            const int th = int(h * 0.58);
            for (int y0 : {0, h - th})
                for (Box b : once(y0, th)) {
                    const bool cut = (y0 == 0 && b.y + b.h > th - 4) || (y0 > 0 && b.y < 4);
                    b.score *= cut ? 0.4 : 0.9;
                    b.y += y0;
                    boxes.push_back(b);
                }
        }
    } else {
        // длинная страница (вебтун): куски с перекрытием
        const int th = int(w * 1.3), step = int(th * 0.75);
        for (int y = 0;; y += step) {
            const int y0 = std::min(y, std::max(0, h - th));
            const int tall = std::min(th, h - y0);
            for (Box b : once(y0, tall)) {
                // блоки, обрезанные краем куска, найдутся целиком в соседнем куске
                const bool cutTop = b.y < 3 && y0 > 0, cutBot = b.y + b.h > th - 3 && y0 + th < h;
                if (cutTop || cutBot)
                    b.score *= 0.5;
                b.y += y0;
                boxes.push_back(b);
            }
            if (y0 + th >= h)
                break;
        }
    }
    boxes = suppress(boxes);
    for (Box &b : boxes) {
        b.x = std::nearbyint(b.x);
        b.y = std::nearbyint(b.y);
        b.w = std::nearbyint(b.w);
        b.h = std::nearbyint(b.h);
    }
    return boxes;
}

namespace {
bool hasAlnum(const QString &s) {
    for (const QChar c : s)
        if (c.isLetterOrNumber())
            return true;
    return false;
}
int ulen(const QString &s) { return int(s.toUcs4().size()); } // число знаков, как len() в Python
bool allAlnum(const QString &s) {
    if (s.isEmpty())
        return false;
    for (const QChar c : s)
        if (!c.isLetterOrNumber())
            return false;
    return true;
}
// поворот на четверть оборота: k = 1 — против часовой стрелки, 3 — по часовой (как np.rot90)
QImage rot90(const QImage &img, int k) { return img.transformed(QTransform().rotate(k == 1 ? -90 : 90)).convertToFormat(QImage::Format_RGB888); }
}

Read Finder::recognize(const QImage &crop0) {
    const QImage crop = rgb888(crop0);
    const int h = crop.height(), w = crop.width();
    // одна строка: высота 48, ширина по пропорции (не меньше 8 и не больше 3200), холст не уже 320
    auto line = [&](const QImage &img) -> std::pair<QString, double> {
        const int lh = img.height(), lw = img.width();
        if (lh < 2 || lw < 2)
            return {QString(), 0.0};
        int nw = int(std::ceil(48.0 * lw / double(lh)));
        nw = std::clamp(nw, 8, 3200);
        const QImage r = resizeLinear(img, nw, 48);
        const int cw = std::max(320, nw);
        Ml::Tensor t = Ml::Tensor::floats({1, 3, 48, cw});
        for (int y = 0; y < 48; ++y) {
            const uchar *p = r.constScanLine(y);
            for (int x = 0; x < nw; ++x, p += 3)
                for (int c = 0; c < 3; ++c) // модель обучена на BGR
                    t.f[size_t(c) * 48 * cw + size_t(y) * cw + x] = (p[2 - c] / 255.0f - 0.5f) / 0.5f;
        }
        const std::vector<Ml::Tensor> out = d->rec->run({t});
        if (out.empty() || out[0].shape.size() < 3)
            return {QString(), 0.0};
        const int steps = int(out[0].shape[1]), classes = int(out[0].shape[2]);
        QString text;
        double sum = 0;
        int kept = 0, prev = -1;
        for (int s = 0; s < steps; ++s) {
            const float *row = out[0].f.data() + size_t(s) * classes;
            int idx = 0;
            for (int c = 1; c < classes; ++c)
                if (row[c] > row[idx])
                    idx = c;
            if (idx != prev && idx != 0) {
                text += idx < d->chars.size() ? d->chars[idx] : QString();
                sum += row[idx];
                ++kept;
            }
            prev = idx;
        }
        return {text.trimmed(), kept ? sum / kept : 0.0};
    };
    struct Cand { QStringList lines; QString orient; double score; };
    std::vector<Cand> cands;
    const std::vector<uint8_t> mask = roughTextMask(crop);
    QStringList parts;
    std::vector<double> scores;
    for (const Line &l : splitLines(mask, w, h)) {
        const int pad = 3;
        const int ya = std::max(0, l.y0 - pad), yb = std::min(h, l.y1 + pad), xa = std::max(0, l.x0 - pad), xb = std::min(w, l.x1 + pad);
        const auto [t, s] = line(crop.copy(xa, ya, xb - xa, yb - ya));
        if (!t.isEmpty() && s >= 0.3) {
            parts << t;
            scores.push_back(s);
        }
    }
    if (parts.isEmpty()) {
        const auto [t, s] = line(crop);
        if (!t.isEmpty()) {
            parts << t;
            scores = {s};
        }
    }
    if (!parts.isEmpty()) {
        bool single = true;
        for (const QString &p : parts)
            single = single && ulen(p) == 1;
        cands.push_back({parts, single && parts.size() >= 3 ? QStringLiteral("stack") : QStringLiteral("h"),
                         std::accumulate(scores.begin(), scores.end(), 0.0) / double(scores.size())});
    }
    if (h > w * 1.8) { // высокий узкий блок: буквы столбиком или текст лежит на боку
        const int base = int(std::nearbyint(double(h) / w));
        std::vector<int> ks{std::max(2, base), std::max(2, base + 1)};
        std::sort(ks.begin(), ks.end());
        ks.erase(std::unique(ks.begin(), ks.end()), ks.end());
        for (int k : ks) {
            const double seg = double(h) / k;
            QStringList chars;
            std::vector<double> sc;
            for (int j = 0; j < k; ++j) {
                const int ya = int(j * seg), yb = int((j + 1) * seg);
                auto [t, s] = line(crop.copy(0, ya, w, yb - ya));
                t.remove(QLatin1Char(' '));
                if (ulen(t) != 1 || !allAlnum(t)) {
                    chars.clear();
                    break;
                }
                chars << t;
                sc.push_back(s);
            }
            if (!chars.isEmpty())
                cands.push_back({chars, QStringLiteral("stack"), std::accumulate(sc.begin(), sc.end(), 0.0) / double(sc.size()) + 0.05});
        }
        for (const auto &[orient, k] : {std::pair<QString, int>{QStringLiteral("ccw"), 3}, {QStringLiteral("cw"), 1}}) {
            const auto [t, s] = line(rot90(crop, k));
            if (!t.isEmpty() && ulen(t) >= 2)
                cands.push_back({{t}, orient, s - 0.1});
        }
    }
    Read r;
    if (cands.empty())
        return r;
    const Cand *best = &cands[0];
    for (const Cand &c : cands)
        if (c.score > best->score)
            best = &c;
    QString text;
    if (best->orient == QLatin1String("stack")) {
        text = best->lines.join(QString());
    } else {
        for (const QString &ln : best->lines) {
            // перенос со знаком «-» в конце строки — слово продолжается без пробела
            if (text.endsWith(QLatin1Char('-')) && text.size() > 1 && text[text.size() - 2].isLetter())
                text += ln;
            else
                text += (text.isEmpty() ? QString() : QStringLiteral(" ")) + ln;
        }
    }
    r.text = text.simplified();
    r.lines = best->lines;
    r.orient = best->orient;
    r.score = best->score;
    return r;
}

Read Finder::readBox(const QImage &page, int x, int y, int w, int h) {
    const QRect r = QRect(x, y, w, h).intersected(page.rect());
    if (r.width() < 2 || r.height() < 2)
        return {};
    Read rd = recognize(page.copy(r));
    if (rd.text.isEmpty() || !hasAlnum(rd.text))
        return {};
    return rd;
}

std::vector<Phrase> Finder::findPage(const QImage &page0, bool noSfx) {
    const QImage page = rgb888(page0);
    const int W = page.width(), H = page.height();
    std::vector<Phrase> out;
    for (const Box &b : readingOrder(detect(page), W, H)) {
        const int x0 = std::max(0, int(b.x) - 2), y0 = std::max(0, int(b.y) - 2), x1 = std::min(W, int(b.x + b.w) + 2), y1 = std::min(H, int(b.y + b.h) + 2);
        Phrase p;
        p.read = recognize(page.copy(x0, y0, x1 - x0, y1 - y0));
        if (p.read.text.isEmpty() || !hasAlnum(p.read.text))
            continue;
        p.x = int(b.x);
        p.y = int(b.y);
        p.w = int(b.w);
        p.h = int(b.h);
        p.cls = b.cls;
        p.score = b.score;
        p.simple = isSimple(page, b);
        const int words = int(p.read.text.split(QLatin1Char(' '), Qt::SkipEmptyParts).size());
        // звук: текст не горизонтальный, или поверх рисунка на неровном фоне и короткий
        p.sfx = p.read.orient != QLatin1String("h") || (b.cls == QLatin1String("text_free") && !p.simple && words <= 2 && ulen(p.read.text) <= 14);
        if (p.sfx && noSfx)
            continue;
        out.push_back(p);
    }
    return out;
}

}
