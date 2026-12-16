#include "Typeset.h"
#include <QHash>
#include <QRegularExpression>
#include <QSet>
#include <algorithm>
#include <cmath>
#include <queue>

namespace Typeset {
namespace {
const double kRowK = 0.5;   // доля вертикального отступа, в пределах которой проверяется ширина строки
const QString kVowels = QStringLiteral("аеёиоуыэюя");

// Округление как в Python: половинки — к чётному
int pyRound(double v) { return int(std::nearbyint(v)); }
int fontSize(double size) { return qMax(6, pyRound(size)); }
// Как str.split() в Python: пробелом считается любой пробельный знак Юникода (и неразрывный пробел тоже)
QStringList splitWs(const QString &text) {
    static const QRegularExpression re(QStringLiteral("\\s+"), QRegularExpression::UseUnicodePropertiesOption);
    return text.split(re, Qt::SkipEmptyParts);
}

// re.findall(r"[^-]+-+|[^-]+|-+", wd)
QStringList hyphenParts(const QString &wd) {
    QStringList out;
    int i = 0;
    const int n = wd.size();
    while (i < n) {
        int j = i;
        while (j < n && wd[j] != QLatin1Char('-'))
            ++j;
        while (j < n && wd[j] == QLatin1Char('-'))
            ++j;
        out << wd.mid(i, j - i);
        i = j;
    }
    return out;
}

double strokeAt(double stroke, bool manual, double k) {
    if (stroke <= 0)
        return 0.0;
    return manual ? stroke : stroke * k;
}

std::optional<QStringList> greedy(const QList<Piece> &words, const FontFace &font, double maxw) {
    QStringList lines;
    QString cur;
    for (const Piece &p : words) {
        if (font.length(p.text) > maxw)
            return std::nullopt;
        const QString t = cur.isEmpty() ? p.text : cur + (p.space ? QStringLiteral(" ") : QString()) + p.text;
        if (font.length(t) <= maxw) {
            cur = t;
        } else {
            lines << cur;
            cur = p.text;
        }
    }
    if (!cur.isEmpty())
        lines << cur;
    return lines;
}

// fill_lines: разложить куски по строкам заданной ширины, нужно ровно widths.size() строк
std::optional<QStringList> fillLines(const QList<Piece> &ps, const FontFace &font, const std::vector<double> &widths,
                                     const std::vector<double> *targets = nullptr) {
    int i = 0;
    QStringList lines;
    for (size_t li = 0; li < widths.size(); ++li) {
        QString cur;
        bool softEnd = false;
        const bool last = li == widths.size() - 1;
        while (i < ps.size()) {
            const Piece &p = ps[i];
            const QString cand = cur + ((p.space && !cur.isEmpty()) ? QStringLiteral(" ") : QString()) + p.text;
            if (font.length(cand + (p.soft ? QStringLiteral("-") : QString())) > widths[li])
                break;
            if (targets && !last && !cur.isEmpty() && font.length(cand) > (*targets)[li] + 0.5 * font.length(p.text))
                break;
            cur = cand;
            softEnd = p.soft;
            ++i;
        }
        if (cur.isEmpty())
            return std::nullopt;
        lines << cur + (softEnd ? QStringLiteral("-") : QString());
    }
    if (i != ps.size())
        return std::nullopt;
    return lines;
}

std::optional<QStringList> wrapHyph(const QString &text, const FontFace &font, double maxw) {
    const QList<Piece> ps = makePieces(text, true);
    for (int n = 1; n < 30; ++n) {
        const auto lines = fillLines(ps, font, std::vector<double>(size_t(n), maxw));
        if (lines)
            return lines;
    }
    return std::nullopt;
}

// _runs_at: для каждой строки маски — границы свободного участка вокруг столбца x
struct Runs {
    std::vector<quint8> ok;
    std::vector<int> l, r;
};
Runs runsAt(const Mask &fr, int x, int y0 = 0, int y1 = -1) {
    if (y1 < 0)
        y1 = fr.h;
    Runs out;
    const int n = qMax(0, y1 - y0);
    out.ok.resize(size_t(n));
    out.l.resize(size_t(n));
    out.r.resize(size_t(n));
    for (int k = 0; k < n; ++k) {
        const int y = y0 + k;
        out.ok[size_t(k)] = fr.at(x, y);
        int kl = 0;
        while (kl <= x && fr.at(x - kl, y))
            ++kl;                       // сколько свободно влево, считая сам столбец
        int kr = 0;
        while (x + kr < fr.w && fr.at(x + kr, y))
            ++kr;
        out.l[size_t(k)] = x - kl + 1;
        out.r[size_t(k)] = x + kr - 1;
    }
    return out;
}

// np.percentile(values, 25) — линейная интерполяция, как в numpy
double percentile25(std::vector<double> v) {
    std::sort(v.begin(), v.end());
    const double pos = 0.25 * double(v.size() - 1);
    const size_t lo = size_t(std::floor(pos));
    const size_t hi = qMin(v.size() - 1, lo + 1);
    const double t = pos - double(lo);
    const double a = v[lo], b = v[hi];
    return t >= 0.5 ? b - (b - a) * (1.0 - t) : a + (b - a) * t;
}

bool isAlpha(QChar c) { return c.isLetter(); }
}

bool isMark(QChar ch) {
    const char16_t u = ch.unicode();
    return (u >= kBoldOn && u <= kStrikeOff) || u == kColorOff || u == kLetterOff || (u >= 0xE100 && u <= 0xE2FF);
}

namespace {
const QRegularExpression &userMark() {
    static const QRegularExpression re(QStringLiteral("(\\*\\*|//|__|\\{s\\}|\\{/s\\}|\\{#[0-9a-fA-F]{6}\\}|\\{/\\}|\\{=[-0-9.,%°px]{2,40}\\}|\\{/=\\})"));
    return re;
}
// re.split с захватом: куски текста вперемежку с самими пометками
QStringList splitMarks(const QString &text) {
    QStringList out;
    qsizetype last = 0;
    auto it = userMark().globalMatch(text);
    while (it.hasNext()) {
        const auto m = it.next();
        out << text.mid(last, m.capturedStart() - last) << m.captured(0);
        last = m.capturedEnd();
    }
    out << text.mid(last);
    return out;
}
}

QString plain(const QString &text) {
    QString t = text;
    return t.remove(userMark());
}

Marked markStyles(const QString &text) {
    static const QString num = QStringLiteral("-?\\d+(?:[.,]\\d+)?");
    static const QRegularExpression letter(QRegularExpression::anchoredPattern(
        QStringLiteral("\\{=(?:(") + num + QStringLiteral(")%)?,?(?:(") + num + QStringLiteral(")°)?,?(?:(") + num + QStringLiteral(")px)?\\}")));
    static const QRegularExpression color(QRegularExpression::anchoredPattern(QStringLiteral("\\{#[0-9a-fA-F]{6}\\}")));
    Marked out;
    bool bold = false, italic = false, under = false;
    for (const QString &part : splitMarks(text)) {
        if (part == QLatin1String("**")) {
            bold = !bold;
            out.text += QChar(bold ? kBoldOn : kBoldOff);
        } else if (part == QLatin1String("//")) {
            italic = !italic;
            out.text += QChar(italic ? kItalicOn : kItalicOff);
        } else if (part == QLatin1String("__")) {
            under = !under;
            out.text += QChar(under ? kUnderOn : kUnderOff);
        } else if (part == QLatin1String("{s}")) {
            out.text += QChar(kStrikeOn);
        } else if (part == QLatin1String("{/s}")) {
            out.text += QChar(kStrikeOff);
        } else if (part.startsWith(QLatin1String("{#")) && color.match(part).hasMatch()) {
            const QString c = QLatin1Char('#') + part.mid(2, 6).toLower();
            if (!out.colors.contains(c))
                out.colors << c;
            out.text += QChar(char16_t(0xE100 + qMin(int(out.colors.indexOf(c)), 0xFF)));
        } else if (part == QLatin1String("{/}")) {
            out.text += QChar(kColorOff);
        } else if (part == QLatin1String("{/=}")) {
            out.text += QChar(kLetterOff);
        } else {
            const auto m = part.startsWith(QLatin1String("{=")) ? letter.match(part) : QRegularExpressionMatch();
            if (m.hasMatch() && (!m.captured(1).isEmpty() || !m.captured(2).isEmpty() || !m.captured(3).isEmpty())) {
                auto val = [&](int g, double def) { return m.captured(g).isEmpty() ? def : QString(m.captured(g)).replace(QLatin1Char(','), QLatin1Char('.')).toDouble(); };
                const LetterFix v{qMax(20.0, qMin(400.0, val(1, 100.0))), qMax(-180.0, qMin(180.0, val(2, 0.0))), qMax(-500.0, qMin(500.0, val(3, 0.0)))};
                if (!out.letters.contains(v))
                    out.letters << v;
                out.text += QChar(char16_t(0xE200 + qMin(int(out.letters.indexOf(v)), 0xFF)));
            } else {
                out.text += part;
            }
        }
    }
    return out;
}

Prepared prepareText(const QString &textIn, const QString &path, bool upper) {
    static const QHash<QChar, QString> subs{{u'«', "\""}, {u'»', "\""}, {u'„', "\""}, {u'“', "\""}, {u'”', "\""}, {u'’', "'"}, {u'‘', "'"},
                                            {u'—', "-"}, {u'–', "-"}, {u'…', "..."}, {u'ё', "е"}, {u'Ё', "Е"}, {QChar(0x00A0), " "}};
    static const QString tildes = QStringLiteral("~～〜∼˜");
    QStringList rows;
    for (const QString &r : QString(textIn).remove(QLatin1Char('\r')).split(QLatin1Char('\n')))
        rows << splitWs(r).join(QLatin1Char(' '));
    while (!rows.isEmpty() && rows.first().isEmpty())
        rows.removeFirst();
    while (!rows.isEmpty() && rows.last().isEmpty())
        rows.removeLast();
    QStringList keep;
    for (const QString &r : std::as_const(rows)) // несколько пустых строк подряд — один промежуток
        if (!r.isEmpty() || (!keep.isEmpty() && !keep.last().isEmpty()))
            keep << r;
    QString text = keep.join(QLatin1Char('\n'));
    if (upper)
        text = text.toUpper();
    Prepared out;
    const auto font = fontAt(path, 48);
    auto has = [&](char32_t c) { return font && font->draws(c); };
    auto hasAll = [&](const QString &t) {
        const QList<uint> us = t.toUcs4();
        bool ok = !us.isEmpty();
        for (uint x : us)
            ok = ok && has(x);
        return ok;
    };
    const QList<uint> ucs = text.toUcs4();
    for (uint u : ucs) {
        const char32_t c32 = u;
        const QString ch = QString::fromUcs4(&c32, 1);
        if (u == '\n' || (ch.size() == 1 && isMark(ch[0])) || has(u)) {
            out.text += ch;
            continue;
        }
        const QString alt = ch.size() == 1 ? subs.value(ch[0]) : QString();
        bool altOk = !alt.isEmpty();
        for (QChar a : alt)
            altOk = altOk && has(a.unicode());
        const QString up = ch.toUpper(), lo = ch.toLower();
        if (altOk) {
            out.text += alt;
        } else if (up != ch && hasAll(up)) {  // «ﬁ» заглавными — «FI»: знаков может стать больше одного
            out.text += up;
        } else if (lo != ch && hasAll(lo)) {
            out.text += lo;
        } else if (tildes.contains(ch)) {
            out.text += QLatin1Char('~'); // волнистой черты в шрифте нет — дорисуем её сами
        } else {
            if (!out.missing.contains(ch))
                out.missing << ch;
            out.text += ch;
        }
    }
    return out;
}

QList<int> hyphenPoints(const QString &word) {
    const QString w = word.toLower();
    const int n = w.size();
    if (n < 5)
        return {};
    for (QChar c : w)
        if (!isAlpha(c))
            return {};
    QString t;
    for (QChar c : w)
        t += kVowels.contains(c) ? QLatin1Char('g') : QStringLiteral("ьъй").contains(c) ? QLatin1Char('x') : QLatin1Char('s');
    static const QList<QPair<QString, QString>> rules{{"x", "ll"}, {"gss", "ssg"}, {"gs", "ssg"}, {"sg", "sg"}, {"gs", "sg"}, {"sg", "gl"}};
    QSet<int> pts;
    for (const auto &[left, right] : rules) {
        for (int p = left.size(); p <= n - right.size(); ++p) {
            if (t.mid(p - left.size(), left.size()) != left)
                continue;
            bool ok = true;
            for (int k = 0; k < right.size() && ok; ++k)
                ok = right[k] == QLatin1Char('l') || right[k] == t[p + k];
            if (ok)
                pts << p;
        }
    }
    QList<int> sorted = pts.values();
    std::sort(sorted.begin(), sorted.end());
    QList<int> good;
    for (int p : sorted) {
        if (p < 2 || n - p < 3)
            continue;
        bool v1 = false, v2 = false;
        for (int k = 0; k < p; ++k)
            v1 = v1 || kVowels.contains(w[k]);
        for (int k = p; k < n; ++k)
            v2 = v2 || kVowels.contains(w[k]);
        if (v1 && v2)
            good << p;
    }
    return good;
}

QList<Piece> pieces(const QString &text) {
    QList<Piece> out;
    for (const QString &wd : splitWs(text)) {
        const QStringList parts = hyphenParts(wd);
        for (int k = 0; k < parts.size(); ++k)
            out << Piece{parts[k], k == 0, false};
    }
    return out;
}

QList<Piece> makePieces(const QString &text, bool hyphenate, const QSet<QString> *only) {
    static const QRegularExpression re(QStringLiteral("^([^A-Za-zА-Яа-яЁё]*)([A-Za-zА-Яа-яЁё]+)(.*)$"), QRegularExpression::DotMatchesEverythingOption);
    QList<Piece> out;
    for (const QString &wd : splitWs(text)) {
        const QStringList parts = hyphenParts(wd);
        for (int k = 0; k < parts.size(); ++k) {
            QStringList sub{parts[k]};
            if (hyphenate && (!only || only->contains(wd))) {
                const auto m = re.match(parts[k]);
                if (m.hasMatch()) {
                    const QString pre = m.captured(1), core = m.captured(2), post = m.captured(3);
                    const QList<int> pts = hyphenPoints(core);
                    if (!pts.isEmpty()) {
                        QList<int> cuts{0};
                        cuts += pts;
                        cuts << int(core.size());
                        sub.clear();
                        for (int i = 0; i + 1 < cuts.size(); ++i)
                            sub << core.mid(cuts[i], cuts[i + 1] - cuts[i]);
                        sub.first() = pre + sub.first();
                        sub.last() = sub.last() + post;
                    }
                }
            }
            for (int j = 0; j < sub.size(); ++j)
                out << Piece{sub[j], k == 0 && j == 0, j < sub.size() - 1};
        }
    }
    return out;
}

std::optional<QStringList> wrap(const QString &text, const FontFace &font, double maxw) {
    const QList<Piece> words = pieces(text);
    if (words.isEmpty())
        return QStringList{QString()};
    const auto base = greedy(words, font, maxw);
    if (!base || base->size() == 1)
        return base;
    double lo = 0;
    for (const Piece &p : words)
        lo = qMax(lo, font.length(p.text));
    double hi = maxw;
    QStringList best = *base;
    for (int i = 0; i < 12; ++i) { // самые ровные строки при том же числе строк
        const double mid = (lo + hi) / 2;
        const auto cand = greedy(words, font, mid);
        if (cand && cand->size() <= base->size()) {
            best = *cand;
            hi = mid;
        } else {
            lo = mid;
        }
    }
    return best;
}

double lineWidth(const QString &line, const FontFace &font, double cap) {
    // Волнистая черта, которой нет в шрифте, рисуется линией — у неё своя ширина
    if (!line.contains(QLatin1Char('~')) || font.hasGlyph(U'~'))
        return font.length(line);
    double total = 0;
    int i = 0;
    const int n = line.size();
    while (i < n) {
        int j = i;
        const bool tilde = line[i] == QLatin1Char('~');
        while (j < n && (line[j] == QLatin1Char('~')) == tilde)
            ++j;
        total += tilde ? cap * 1.0 * (j - i) + cap * 0.15 : font.length(line.mid(i, j - i));
        i = j;
    }
    return total;
}

std::vector<float> distance(const Mask &free) {
    // Как cv2.distanceTransform(DIST_L2, 5) в сборке OpenCV у старого Transbik: два прохода маской 5×5,
    // расстояния копятся дробными числами (шаги 1, 1.4 и 2.1969). Вокруг маски — рамка занятых точек
    // (в старом коде маску обкладывали нулями).
    const int W = free.w + 2, H = free.h + 2, B = 2;
    const float HV = 1.0f, DG = 1.4f, LG = 2.1969f, INF = 1e9f;
    const int TW = W + 2 * B, TH = H + 2 * B;
    std::vector<float> t(size_t(TW) * TH, INF);
    auto T = [&](int y, int x) -> float & { return t[size_t(y + B) * TW + (x + B)]; };
    auto src = [&](int y, int x) { return y >= 1 && y <= free.h && x >= 1 && x <= free.w && free.at(x - 1, y - 1); };
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            if (!src(y, x)) {
                T(y, x) = 0;
                continue;
            }
            float v = T(y - 2, x - 1) + LG;
            v = qMin(v, T(y - 2, x + 1) + LG);
            v = qMin(v, T(y - 1, x - 2) + LG);
            v = qMin(v, T(y - 1, x - 1) + DG);
            v = qMin(v, T(y - 1, x) + HV);
            v = qMin(v, T(y - 1, x + 1) + DG);
            v = qMin(v, T(y - 1, x + 2) + LG);
            v = qMin(v, T(y, x - 1) + HV);
            T(y, x) = v;
        }
    std::vector<float> out(size_t(free.w) * free.h, 0.0f);
    for (int y = H - 1; y >= 0; --y)
        for (int x = W - 1; x >= 0; --x) {
            float v = T(y, x);
            if (v > HV) {
                v = qMin(v, T(y + 2, x + 1) + LG);
                v = qMin(v, T(y + 2, x - 1) + LG);
                v = qMin(v, T(y + 1, x + 2) + LG);
                v = qMin(v, T(y + 1, x + 1) + DG);
                v = qMin(v, T(y + 1, x) + HV);
                v = qMin(v, T(y + 1, x - 1) + DG);
                v = qMin(v, T(y + 1, x - 2) + LG);
                v = qMin(v, T(y, x + 1) + HV);
                T(y, x) = v;
            }
            if (y >= 1 && y <= free.h && x >= 1 && x <= free.w)
                out[size_t(y - 1) * free.w + (x - 1)] = v;
        }
    return out;
}

namespace {
Layout layoutBoxAt(const QString &text, const QString &path, const Geom &geom, double W, double H, double scale, double stroke, bool manual) {
    const double cap = qMax(4.0, geom.cap) * scale;
    const double ratio = capRatio(path);
    const double size0 = cap / ratio;
    double size = size0;
    const double floor_ = qMax(7.0, size0 * 0.3);
    std::shared_ptr<FontFace> font;
    std::optional<QStringList> lines;
    double pitch = 0;
    while (true) {
        font = fontAt(path, fontSize(size));
        const double capx = font->size() * ratio;
        const double sw = strokeAt(stroke, manual, font->size() / qMax(1.0, size0));
        // строки с обводкой не должны наезжать друг на друга: между ними место под две обводки
        pitch = qMax(capx * qMax(1.25, geom.hasSpacing ? geom.spacing : 1.25), capx * 1.12 + 2 * sw);
        bool ok;
        if (geom.vertical) {
            QStringList chars;
            for (QChar c : text)
                if (!c.isSpace())
                    chars << QString(c);
            if (chars.isEmpty())
                chars << QString();
            lines = chars;
            pitch = qMax(capx * qMax(1.1, geom.hasSpacing ? geom.spacing : 1.2), capx * 1.08 + 2 * sw);
            double widest = 0;
            for (const QString &c : std::as_const(chars))
                widest = qMax(widest, font->length(c));
            ok = widest <= qMax(W, capx * 1.6);
        } else {
            lines = wrap(text, *font, qMax(8.0, W - 2 * sw));
            if (!lines && size < size0 * 0.62)
                lines = wrapHyph(text, *font, qMax(8.0, W - 2 * sw));
            ok = lines.has_value();
        }
        if (ok) {
            const double total = pitch * (lines->size() - 1) + capx;
            if (total <= H)
                break;
        }
        if (size <= floor_) {
            if (!lines) {
                QStringList words = splitWs(text);
                if (words.isEmpty())
                    words << QString();
                lines = words;
            }
            break;
        }
        size *= 0.955;
    }
    Layout lay;
    lay.font = font;
    lay.lines = *lines;
    lay.pitch = pitch;
    lay.cap = font->size() * ratio;
    lay.shrink = font->size() / qMax(1.0, size0);
    return lay;
}

struct ShapeCtx {
    QString text, path, align;
    const Geom *geom;
    const Mask *fr;
    bool bubble, lens;
    double cx, cy, stroke, ratio, size0, spacing, minAspect;
    bool manual;
    int icx, icy, yTop, yBot, freeH, bodyH;
    std::vector<float> leftRun, rightRun;
    std::optional<double> gapX, gapY;
};

std::optional<Layout> attempt(const ShapeCtx &c, double size, int hyph /* 0 — нет, 1, 2 — столько слов, -1 — любые */, double widen) {
    auto font = fontAt(c.path, fontSize(size));
    const double cap = font->size() * c.ratio;
    const double sw = strokeAt(c.stroke, c.manual, font->size() / qMax(1.0, c.size0));
    const double pitch = qMax(cap * c.spacing, cap * 1.12 + 2 * sw);
    // от края пузыря до текста — ширина одной буквы, без лишнего запаса
    const double lw = font->length(QStringLiteral("НОАЕТСИ")) / 7.0;
    double mx = c.bubble ? lw : cap * 0.32, my = c.bubble ? lw * 0.9 : cap * 0.28;
    if (c.bubble) { // не дальше от края, чем стоял оригинал (но и не вплотную)
        if (c.gapX)
            mx = qMin(mx, qMax(2.0, *c.gapX));
        if (c.gapY)
            my = qMin(my, qMax(2.0, *c.gapY));
    }
    mx += sw;
    my += sw;
    QSet<QString> only;
    bool useOnly = false;
    if (hyph > 0) {
        // переносить разрешено только самые длинные слова (hyph — сколько таких слов)
        QStringList uniq;
        for (const QString &w : splitWs(c.text))
            if (!uniq.contains(w))
                uniq << w;
        std::stable_sort(uniq.begin(), uniq.end(), [](const QString &a, const QString &b) { return a.size() > b.size(); });
        for (int k = 0; k < hyph && k < uniq.size(); ++k)
            only << uniq[k];
        useOnly = true;
    }
    const QList<Piece> ps = makePieces(c.text, hyph != 0, useOnly ? &only : nullptr);
    const double total = font->length(c.text);
    const int nMax = int(qMax(1.0, qMin(14.0, std::floor((c.freeH - 2 * my - cap) / pitch) + 1)));
    struct Best { double score; QStringList lines; int hy, orph; };
    std::optional<Best> best;
    const int nWords = int(splitWs(c.text).size());
    auto minRun = [](const std::vector<float> &v, int a, int b) {
        float m = v[size_t(a)];
        for (int k = a + 1; k < b; ++k)
            m = qMin(m, v[size_t(k)]);
        return m;
    };
    const double ow = c.geom->w;
    for (int n = 1; n <= nMax; ++n) {
        const double bh = pitch * (n - 1) + cap;
        const double top = c.cy - bh / 2.0;
        std::vector<double> widths;
        bool ok = true;
        for (int i = 0; i < n; ++i) {
            int a = int(std::floor(top + i * pitch - my));
            int b = int(std::ceil(top + i * pitch + cap + my));
            if (a < c.yTop || b > c.yBot + 1) {
                ok = false;
                break;
            }
            // Ширину строки меряем по рядам самой строки с небольшим запасом, а не по всей полосе отступа
            a = int(std::floor(top + i * pitch - my * kRowK));
            b = int(std::ceil(top + i * pitch + cap + my * kRowK));
            double wd;
            if (c.lens) {
                const double half = double(qMin(minRun(c.leftRun, a, b), minRun(c.rightRun, a, b)));
                wd = 2 * (half - mx);
            } else if (c.align == QLatin1String("left")) {
                wd = qMin(ow * widen + 2, double(minRun(c.rightRun, a, b)) + ow / 2 - mx);
                if (double(minRun(c.leftRun, a, b)) < ow / 2 - 2) {
                    ok = false;
                    break;
                }
            } else if (c.align == QLatin1String("right")) {
                wd = qMin(ow * widen + 2, double(minRun(c.leftRun, a, b)) + ow / 2 - mx);
                if (double(minRun(c.rightRun, a, b)) < ow / 2 - 2) {
                    ok = false;
                    break;
                }
            } else {
                const double half = double(qMin(minRun(c.leftRun, a, b), minRun(c.rightRun, a, b)));
                wd = qMin(ow * widen + 2, 2 * (half - mx));
            }
            if (wd <= cap) {
                ok = false;
                break;
            }
            widths.push_back(wd);
        }
        if (!ok)
            continue;
        double sumW = 0;
        for (double w : widths)
            sumW += w;
        if (total > sumW)
            continue;
        std::optional<QStringList> lines;
        // форма места, смягчённая наполовину: крайние строки короче средних, но не одно слово на строку
        const double wmax = *std::max_element(widths.begin(), widths.end());
        std::vector<double> soft;
        double sumSoft = 0;
        for (double w : widths) {
            soft.push_back(0.5 * w + 0.5 * wmax);
            sumSoft += soft.back();
        }
        if (c.lens && n > 1) {
            const double k = total / sumSoft;
            std::vector<double> targets;
            for (double w : soft)
                targets.push_back(k * w * 1.04);
            lines = fillLines(ps, *font, widths, &targets);
        }
        if (!lines && !c.lens && n > 1) {
            // вне пузыря: строки примерно одной длины, без одинокого слова посреди блока
            const std::vector<double> targets(size_t(n), total / n * 1.05);
            lines = fillLines(ps, *font, widths, &targets);
        }
        if (!lines)
            lines = fillLines(ps, *font, widths);
        if (!lines)
            continue;
        int ends = 0;
        for (int k = 0; k + 1 < lines->size(); ++k)
            ends += (*lines)[k].endsWith(QLatin1Char('-'));
        const int hy = hyph != 0 ? ends : 0;
        // строка из одного коротенького слова («Я», «НЕ», «И») посреди реплики смотрится оторванной
        int orph = 0;
        if (nWords > 2 && lines->size() > 1) {
            for (const QString &l : std::as_const(*lines)) {
                int letters = 0;
                for (QChar ch : l)
                    letters += isAlpha(ch);
                if (!l.trimmed().contains(QLatin1Char(' ')) && letters <= 2 && !l.endsWith(QLatin1Char('-')))
                    ++orph;
            }
        }
        const int nat = hyph != 0 ? 0 : ends;
        double score;
        if (c.lens) {
            // насколько строки повторяют форму места: длина каждой строки ~ ширине места на её высоте
            const double k = total / sumSoft;
            double dev = 0, mw = 0;
            for (int q = 0; q < lines->size(); ++q) {
                const double len = font->length((*lines)[q]);
                dev += std::abs(len - k * soft[size_t(q)]);
                mw = qMax(mw, len);
            }
            dev /= qMax(1.0, total);
            const double roomW = 2 * double(qMin(c.leftRun[size_t(c.icy)], c.rightRun[size_t(c.icy)])) - 2 * mx;
            const double roomH = c.bodyH - 2 * my;
            const double want = qMax(c.minAspect, roomW / qMax(1.0, roomH));
            const double shape = std::abs(std::log(qMax(0.05, mw / bh) / want)); // пропорции блока текста ~ пропорциям пузыря
            score = dev + 0.5 * shape + 0.9 * hy + 0.9 * nat + 0.8 * orph;
            if (n == 1 && c.geom->nLines == 1)
                score -= 1.0; // в оригинале одна строка и перевод тоже влезает в одну — так и оставляем
        } else {
            score = n + 0.5 * hy + 0.4 * nat + 0.6 * orph; // вне пузыря: как можно меньше строк при ширине оригинала
        }
        if (!best || score < best->score)
            best = Best{score, *lines, hy, orph};
        if (!c.lens)
            break;
    }
    if (!best)
        return std::nullopt;
    Layout lay;
    lay.font = font;
    lay.lines = best->lines;
    lay.pitch = pitch;
    lay.cap = cap;
    lay.hyph = best->hy;
    lay.orph = best->orph;
    if (hyph == 0)
        for (int k = 0; k + 1 < lay.lines.size(); ++k)
            lay.nat += lay.lines[k].endsWith(QLatin1Char('-'));
    if (c.bubble && c.align == QLatin1String("center"))
        lay.center = QPointF(c.cx, c.cy);
    lay.shrink = font->size() / qMax(1.0, c.size0);
    return lay;
}

std::optional<Layout> layoutAt(const QString &text, const QString &path, const Geom &geom, const Mask &fr, bool bubble, double cx, double cy,
                               bool shared, double stroke, bool manual, double minAspect = 0.05) {
    if (splitWs(text).isEmpty())
        return std::nullopt;
    ShapeCtx c;
    c.text = text;
    c.path = path;
    c.geom = &geom;
    c.fr = &fr;
    c.bubble = bubble;
    c.cx = cx;
    c.cy = cy;
    c.stroke = stroke;
    c.manual = manual;
    c.minAspect = minAspect;
    const double cap0 = qMax(4.0, geom.cap);
    c.ratio = capRatio(path);
    c.size0 = cap0 / c.ratio;
    const int H = fr.h, W = fr.w;
    c.align = geom.align;
    c.spacing = qMin(1.6, qMax(1.25, geom.hasSpacing ? geom.spacing : 1.25));
    // несколько блоков в одном пузыре: форму пузыря делить не на что — держим пропорции оригинального блока
    c.lens = bubble && c.align == QLatin1String("center") && !shared;
    c.icx = pyRound(cx);
    c.icy = pyRound(cy);
    if (!(0 <= c.icx && c.icx < W && 0 <= c.icy && c.icy < H))
        return std::nullopt;
    // для каждой строки точек: сколько свободно влево и вправо от центра блока
    const Runs runs = runsAt(fr, c.icx);
    c.leftRun.resize(size_t(H));
    c.rightRun.resize(size_t(H));
    bool any = false;
    for (int y = 0; y < H; ++y) {
        c.leftRun[size_t(y)] = runs.ok[size_t(y)] ? float(cx - runs.l[size_t(y)]) : 0.0f;
        c.rightRun[size_t(y)] = runs.ok[size_t(y)] ? float(runs.r[size_t(y)] - cx) : 0.0f;
        any = any || (c.leftRun[size_t(y)] + c.rightRun[size_t(y)] > 0);
    }
    if (!any)
        return std::nullopt;
    auto open = [&](int y) { return c.leftRun[size_t(y)] + c.rightRun[size_t(y)] > 0; };
    // непрерывный участок по вертикали вокруг центра
    c.yTop = c.icy;
    while (c.yTop > 0 && open(c.yTop - 1))
        --c.yTop;
    c.yBot = c.icy;
    while (c.yBot < H - 1 && open(c.yBot + 1))
        ++c.yBot;
    c.freeH = c.yBot - c.yTop + 1;
    // «тело» пузыря по вертикали: участок вокруг центра, где ширина не меньше половины ширины в центре
    const double wc = double(qMin(c.leftRun[size_t(c.icy)], c.rightRun[size_t(c.icy)]));
    auto half = [&](int y) { return double(qMin(c.leftRun[size_t(y)], c.rightRun[size_t(y)])); };
    int bTop = c.icy;
    while (bTop > c.yTop && half(bTop - 1) >= 0.5 * wc)
        --bTop;
    int bBot = c.icy;
    while (bBot < c.yBot && half(bBot + 1) >= 0.5 * wc)
        ++bBot;
    c.bodyH = qMax(1, bBot - bTop + 1);
    // Насколько близко к краю пузыря стоял сам оригинал: перевод не обязан держаться от края дальше
    if (bubble) {
        const int ocx = pyRound(geom.cx), ocy = pyRound(geom.cy);
        const int oy0 = pyRound(geom.cy - geom.h / 2), oy1 = pyRound(geom.cy + geom.h / 2);
        const int ya = qMax(0, oy0), yb = qMin(H, oy1 + 1);
        if (0 <= ocx && ocx < W && yb > ya) {
            const Runs g = runsAt(fr, ocx, ya, yb);
            std::vector<double> gaps;
            for (size_t k = 0; k < g.ok.size(); ++k)
                if (g.ok[k])
                    gaps.push_back(qMin((geom.cx - geom.w / 2) - g.l[k], g.r[k] - (geom.cx + geom.w / 2)));
            if (!gaps.empty())
                c.gapX = percentile25(gaps);
        }
        if (0 <= ocx && ocx < W && 0 <= ocy && ocy < H && fr.at(ocx, ocy)) {
            int t = ocy;
            while (t > 0 && fr.at(ocx, t - 1))
                --t;
            int b = ocy;
            while (b < H - 1 && fr.at(ocx, b + 1))
                ++b;
            c.gapY = double(qMin(oy0 - t, b - oy1));
        }
    }

    const double floor_ = qMax(7.0, c.size0 * 0.3);
    std::vector<double> sizes;
    for (double size = c.size0; size >= floor_; size *= 0.955)
        sizes.push_back(size);
    // 1) без переносов слов и в ширину оригинала: самый крупный размер, при котором текст помещается
    auto firstPlain = [&](double widen) -> std::optional<Layout> {
        for (size_t k = 0; k < sizes.size(); ++k) {
            const double size = sizes[k];
            auto lay = attempt(c, size, 0, widen);
            if (!lay)
                continue;
            if (lay->nat) {
                // Слово разорвано по его собственному дефису. Если чуть меньшим шрифтом (до 20%) оно встаёт целиком — лучше так.
                for (size_t q = k + 1; q < sizes.size(); ++q) {
                    if (sizes[q] < size * 0.8)
                        break;
                    auto alt = attempt(c, sizes[q], 0, widen);
                    if (alt && !alt->nat)
                        return alt;
                }
            }
            if (lay->orph) {
                // одинокое коротенькое слово на строке: если чуть меньшим шрифтом (до 15%) строки складываются без него — лучше так
                for (size_t q = k + 1; q < sizes.size(); ++q) {
                    if (sizes[q] < size * 0.85)
                        break;
                    auto alt = attempt(c, sizes[q], 0, widen);
                    if (alt && !alt->orph && !alt->nat)
                        return alt;
                }
            }
            return lay;
        }
        return std::nullopt;
    };
    std::optional<Layout> plain = firstPlain(1.06);
    const double WIDE = 1.5;
    if (plain && plain->shrink >= 0.9) {
        if (!c.lens && plain->lines.size() > qMax(1, geom.nLines > 0 ? geom.nLines : 1)) {
            // строк вышло больше, чем в оригинале: если рядом есть место, лучше блок пошире, чем лишняя строка
            auto wide = firstPlain(WIDE);
            if (wide && wide->lines.size() < plain->lines.size() && wide->shrink >= plain->shrink - 0.01)
                return wide;
        }
        return plain;
    }
    if (!c.lens) {
        // 2) вне пузыря: если рядом есть свободное место, даём блоку стать шире оригинала (до полутора раз)
        auto wide = firstPlain(WIDE);
        if (wide && (!plain || wide->shrink > plain->shrink + 0.03))
            plain = wide;
    }
    if (plain && plain->shrink >= (c.lens ? 0.9 : 0.62))
        return plain;
    // 3) без переносов пришлось бы сильно уменьшать: пробуем переносы слов. Каждый перенос «стоит» как уменьшение
    //    шрифта на 15% (в пузыре на 5%): выбираем самый дешёвый вариант.
    std::optional<Layout> best = plain;
    double bestCost = plain ? (1 - plain->shrink) : 9.0;
    for (double size : sizes) {
        if (plain && size <= plain->font->size())
            break;
        for (int level : {1, 2, -1}) { // сначала переносим одно самое длинное слово, потом два, потом любые
            auto lay = attempt(c, size, level, c.lens ? 1.06 : WIDE);
            if (lay) {
                const double cost = (1 - lay->shrink) + (c.lens ? 0.05 : 0.15) * lay->hyph;
                if (cost < bestCost) {
                    best = lay;
                    bestCost = cost;
                }
                break;
            }
        }
    }
    return best;
}
}

Layout layoutBox(const QString &text, const QString &path, const Geom &geom, double scale, double stroke, bool manual) {
    Layout res = layoutBoxAt(text, path, geom, geom.w * 1.04 + 2, geom.h * 1.08 + 2, scale, stroke, manual);
    // Перевод длиннее оригинала и в ту же рамку влезает только мелким. Если вокруг есть место — лучше занять его, чем мельчить.
    if (res.shrink < 0.9 && geom.maxW != 0 && !geom.vertical) {
        Layout big = layoutBoxAt(text, path, geom, qMax(geom.maxW, geom.w * 1.04 + 2), qMax(geom.maxH, geom.h * 1.08 + 2), scale, stroke, manual);
        if (big.shrink > res.shrink + 0.03)
            return big;
    }
    return res;
}

Layout layoutFixed(const QStringList &lines, const QString &path, const Geom &geom, std::optional<QPointF> center, const Mask *free,
                   double stroke, bool manual) {
    const double ratio = capRatio(path);
    const double size0 = qMax(4.0, geom.cap) / ratio;
    double size = size0;
    const double floor_ = qMax(7.0, size0 * 0.3);
    const double W = qMax(geom.maxW, geom.w * 1.04 + 2);
    const double H = qMax(geom.maxH, geom.h * 1.08 + 2);
    const double cx = center ? center->x() : geom.cx, cy = center ? center->y() : geom.cy;
    const Mask *fr = free && !free->empty() ? free : nullptr;
    if (fr) {
        qint64 sum = 0;
        for (quint8 b : fr->bits)
            sum += b != 0;
        if (!(0 <= int(cy) && int(cy) < fr->h && 0 <= int(cx) && int(cx) < fr->w) || sum < 50)
            fr = nullptr;
    }
    std::shared_ptr<FontFace> font;
    double pitch = 0;
    while (true) {
        font = fontAt(path, fontSize(size));
        const double capx = font->size() * ratio;
        const double sw = strokeAt(stroke, manual, font->size() / qMax(1.0, size0));
        pitch = qMax(capx * qMax(1.25, geom.hasSpacing ? geom.spacing : 1.25), capx * 1.12 + 2 * sw);
        double widest = lines.isEmpty() ? 1.0 : 0.0;
        for (int k = 0; k < lines.size(); ++k)
            widest = k == 0 ? lineWidth(lines[k], *font, capx) : qMax(widest, lineWidth(lines[k], *font, capx));
        const double bw = widest + 2 * sw;
        const double bh = pitch * (lines.size() - 1) + capx + 2 * sw;
        bool ok;
        if (fr) {
            // в пузыре: блок должен почти целиком лежать на свободном месте
            const double g = capx * 0.45; // отступ от края пузыря — около половины высоты буквы
            const int x0 = pyRound(cx - bw / 2 - g), x1 = pyRound(cx + bw / 2 + g);
            const int y0 = pyRound(cy - bh / 2 - g), y1 = pyRound(cy + bh / 2 + g);
            qint64 inside = 0;
            for (int y = qMax(0, y0); y < qMin(fr->h, qMax(0, y1)); ++y)
                for (int x = qMax(0, x0); x < qMin(fr->w, qMax(0, x1)); ++x)
                    inside += fr->at(x, y);
            const double area = double(qMax<qint64>(1, qint64(x1 - x0) * (y1 - y0)));
            ok = double(inside) >= 0.93 * area; // углы блока в круглом пузыре могут чуть выходить за отступ
        } else {
            ok = bw <= W && bh <= H;
        }
        if (ok || size <= floor_)
            break;
        size *= 0.955;
    }
    Layout lay;
    lay.font = font;
    lay.lines = lines;
    lay.pitch = pitch;
    lay.cap = font->size() * ratio;
    lay.shrink = font->size() / qMax(1.0, size0);
    lay.center = center;
    return lay;
}

std::optional<Layout> layoutShape(const QString &text, const QString &path, const Geom &geom, const Mask &free, bool bubble, bool shared,
                                  double stroke, bool manual, const QList<QPointF> &centers) {
    const bool lens = bubble && geom.align == QLatin1String("center");
    if (lens && !centers.isEmpty()) {
        // общий пузырь поделён на части: текст встаёт в середину своей части и повторяет её форму
        std::optional<Layout> best;
        for (const QPointF &p : centers) {
            auto lay = layoutAt(text, path, geom, free, bubble, p.x(), p.y(), false, stroke, manual, 1.0);
            if (lay && (!best || lay->shrink > best->shrink + 0.03))
                best = lay;
        }
        auto here = layoutAt(text, path, geom, free, bubble, geom.cx, geom.cy, false, stroke, manual, 1.0);
        if (!best || (here && here->shrink > best->shrink + 0.05))
            return here;
        return best;
    }
    auto here = layoutAt(text, path, geom, free, bubble, geom.cx, geom.cy, shared, stroke, manual);
    if (!lens)
        return here;
    qint64 sum = 0;
    for (quint8 b : free.bits)
        sum += b != 0;
    if (sum <= 50)
        return here;
    // центр пузыря — середина самого большого круга, который в него помещается; хвостик и перемычки на него не влияют
    const std::vector<float> dt = distance(free);
    const int W = free.w, H = free.h;
    size_t arg = 0;
    for (size_t k = 1; k < dt.size(); ++k)
        if (dt[k] > dt[arg])
            arg = k;
    int fy = int(arg / size_t(W)), fx = int(arg % size_t(W));
    const float mx = dt[arg];
    // у прямоугольной рамки таких кругов много (целая полоса посередине) — берём середину этой полосы
    const float thr = float(double(mx) - 1.5);
    std::vector<quint8> seen(dt.size(), 0);
    std::queue<int> q;
    q.push(int(arg));
    seen[arg] = 1;
    double sy = 0, sx = 0;
    qint64 cnt = 0;
    while (!q.empty()) {
        const int k = q.front();
        q.pop();
        const int y = k / W, x = k % W;
        sy += y;
        sx += x;
        ++cnt;
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx) {
                const int ny = y + dy, nx = x + dx;
                if (ny < 0 || nx < 0 || ny >= H || nx >= W)
                    continue;
                const size_t nk = size_t(ny) * W + nx;
                if (!seen[nk] && dt[nk] >= thr) {
                    seen[nk] = 1;
                    q.push(int(nk));
                }
            }
    }
    const int my_ = pyRound(sy / double(cnt)), mx_ = pyRound(sx / double(cnt));
    if (free.at(mx_, my_) && dt[size_t(my_) * W + mx_] >= float(double(mx) - 3)) {
        fy = my_;
        fx = mx_;
    }
    if (!free.at(fx, fy))
        return here;
    auto mid = layoutAt(text, path, geom, free, bubble, double(fx), double(fy), shared, stroke, manual);
    // У неровного пузыря самый большой круг сидит в широкой части. Середина для глаза — «центр тяжести»; берём её,
    // если текст там помещается не хуже.
    double gsx = 0, gsy = 0;
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x)
            if (free.at(x, y)) {
                gsx += x;
                gsy += y;
            }
    const double gx = gsx / double(sum), gy = gsy / double(sum);
    if (free.at(int(gx), int(gy)) && dt[size_t(int(gy)) * W + int(gx)] >= float(0.6 * double(mx))
        && (std::abs(gx - fx) > 3 || std::abs(gy - fy) > 3)) {
        auto cen = layoutAt(text, path, geom, free, bubble, gx, gy, shared, stroke, manual);
        // ради середины пузыря допускаем шрифт чуть мельче — до 12%: текст не по центру заметнее
        if (cen && (!mid || cen->shrink >= mid->shrink - 0.12))
            mid = cen;
    }
    if (!mid)
        return here;
    if (!here || mid->shrink >= here->shrink - 0.05)
        return mid;
    return here;
}
}
