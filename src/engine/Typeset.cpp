#include <functional>
#include <QFile>
#include <unordered_map>
#include <climits>
#include "Typeset.h"
#include <QHash>
#include <QPainter>
#include <QPen>
#include <QPolygonF>
#include <QRegularExpression>
#include <cstdio>
#include <cstdlib>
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
        QStringLiteral("\\{=(?:(") + num + QStringLiteral(")%)?,?(?:(") + num + QStringLiteral(")°)?,?(?:(") + num + QStringLiteral(")px)?,?(?:(") + num + QStringLiteral(")°)?\\}")));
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
                const LetterFix v{qMax(20.0, qMin(400.0, val(1, 100.0))), qMax(-180.0, qMin(180.0, val(2, 0.0))), qMax(-500.0, qMin(500.0, val(3, 0.0))),
                                  qMax(-180.0, qMin(180.0, val(4, 0.0)))};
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

namespace {
struct HyphenRules {
    QHash<QString, QByteArray> patterns; // буквы шаблона → уровни между буквами (на одну больше, чем букв)
    QHash<QString, QList<int>> exceptions;
    int longest = 0;
    HyphenRules() {
        QFile f(QStringLiteral(":/hyphen/hyph-ru.tex"));
        if (!f.open(QIODevice::ReadOnly))
            return;
        const QString all = QString::fromUtf8(f.readAll());
        auto block = [&](const QString &name) {
            QStringList out;
            const int at = all.indexOf(QLatin1Char('\\') + name + QLatin1Char('{'));
            if (at < 0)
                return out;
            const int end = all.indexOf(QLatin1Char('}'), at);
            for (const QString &line : all.mid(at + name.size() + 2, end - at - name.size() - 2).split(QLatin1Char('\n'))) {
                const int cut = line.indexOf(QLatin1Char('%'));
                out += splitWs(cut >= 0 ? line.left(cut) : line);
            }
            return out;
        };
        for (const QString &pat : block(QStringLiteral("patterns"))) {
            QString letters;
            QByteArray levels(1, 0);
            for (QChar c : pat) {
                if (c.isDigit()) {
                    levels[levels.size() - 1] = char(c.digitValue());
                } else {
                    letters += c;
                    levels.append(char(0));
                }
            }
            patterns.insert(letters, levels);
            longest = qMax(longest, int(letters.size()));
        }
        for (const QString &word : block(QStringLiteral("hyphenation"))) {
            QList<int> at;
            QString letters;
            for (QChar c : word) {
                if (c == QLatin1Char('-'))
                    at << int(letters.size());
                else
                    letters += c;
            }
            exceptions.insert(letters, at);
        }
    }
};
}

QList<int> hyphenPointsDict(const QString &word) {
    static const HyphenRules rules;
    const QString w = word.toLower();
    const int n = int(w.size());
    if (n < 5 || rules.patterns.isEmpty())
        return {};
    for (QChar c : w)
        if (!(c >= QChar(0x430) && c <= QChar(0x44F)) && c != QChar(0x451)) // только русские буквы
            return {};
    QList<int> raw;
    const auto known = rules.exceptions.constFind(w);
    if (known != rules.exceptions.constEnd()) {
        raw = known.value();
    } else {
        // способ Ляна: по всем кускам слова (с точками по краям) берём наибольший уровень в каждом промежутке; нечётный — можно рвать
        const QString dotted = QLatin1Char('.') + w + QLatin1Char('.');
        QByteArray levels(dotted.size() + 1, 0);
        for (int from = 0; from < dotted.size(); ++from)
            for (int len = 1; len <= rules.longest && from + len <= dotted.size(); ++len) {
                const auto it = rules.patterns.constFind(dotted.mid(from, len));
                if (it == rules.patterns.constEnd())
                    continue;
                for (int k = 0; k < it->size(); ++k)
                    levels[from + k] = qMax(levels[from + k], it->at(k));
            }
        for (int p = 1; p < n; ++p)
            if (levels[p + 1] % 2 == 1) // промежуток перед буквой p слова — это место p+1 в строке с точкой
                raw << p;
    }
    QList<int> good;
    for (int p : raw) {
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

QList<Piece> makePieces(const QString &text, bool hyphenate, const QSet<QString> *only, bool dictionary) {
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
                    const QList<int> pts = dictionary ? hyphenPointsDict(core) : hyphenPoints(core);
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
// ------------------------------------------------------------------ поворот как в Pillow
namespace {
inline unsigned mulDiv255(unsigned a, unsigned b) {
    const unsigned t = a * b + 128;
    return ((t >> 8) + t) >> 8;
}
// round(x, 15) из Python
double round15(double v) {
    char buf[64];
    snprintf(buf, sizeof buf, "%.15f", v);
    return strtod(buf, nullptr);
}
inline double cubic(double v1, double v2, double v3, double v4, double d) {
    const double p1 = v2, p2 = -v1 + v3, p3 = 2 * (v1 - v2) + v3 - v4, p4 = -v1 + v2 - v3 + v4;
    return p1 + d * (p2 + d * (p3 + d * p4));
}
}

QImage affineLikePillow(const QImage &src, QSize outSize, const double m[6]) {
    Q_ASSERT(src.format() == QImage::Format_RGBA8888);
    const int w = src.width(), h = src.height(), nw = outSize.width(), nh = outSize.height();
    // Pillow переносит картинку с умноженной прозрачностью и потом делит обратно
    std::vector<uchar> pre(size_t(w) * h * 4);
    for (int y = 0; y < h; ++y) {
        const uchar *in = src.constScanLine(y);
        uchar *o = pre.data() + size_t(y) * w * 4;
        for (int x = 0; x < w; ++x, in += 4, o += 4) {
            const unsigned a = in[3];
            o[0] = uchar(mulDiv255(in[0], a));
            o[1] = uchar(mulDiv255(in[1], a));
            o[2] = uchar(mulDiv255(in[2], a));
            o[3] = in[3];
        }
    }
    auto px = [&](int y, int x, int b) { return double(pre[(size_t(y) * w + x) * 4 + b]); };
    auto clipX = [&](int x) { return x < 0 ? 0 : x < w ? x : w - 1; };
    auto clipY = [&](int y) { return y < 0 ? 0 : y < h ? y : h - 1; };
    QImage out(nw, nh, QImage::Format_RGBA8888);
    out.fill(Qt::transparent);
    for (int y = 0; y < nh; ++y) {
        uchar *o = out.scanLine(y);
        for (int x = 0; x < nw; ++x, o += 4) {
            const double xi = x + 0.5, yi = y + 0.5;
            double xin = m[0] * xi + m[1] * yi + m[2];
            double yin = m[3] * xi + m[4] * yi + m[5];
            if (xin < 0.0 || xin >= w || yin < 0.0 || yin >= h)
                continue;
            xin -= 0.5;
            yin -= 0.5;
            int X = int(std::floor(xin)), Y = int(std::floor(yin));
            const double dx = xin - X, dy = yin - Y;
            --X;
            --Y;
            const int x0 = clipX(X), x1 = clipX(X + 1), x2 = clipX(X + 2), x3 = clipX(X + 3);
            uchar res[4];
            for (int b = 0; b < 4; ++b) {
                const int r0 = clipY(Y);
                double v1 = cubic(px(r0, x0, b), px(r0, x1, b), px(r0, x2, b), px(r0, x3, b), dx), v2, v3, v4;
                if (Y + 1 >= 0 && Y + 1 < h)
                    v2 = cubic(px(Y + 1, x0, b), px(Y + 1, x1, b), px(Y + 1, x2, b), px(Y + 1, x3, b), dx);
                else
                    v2 = v1;
                if (Y + 2 >= 0 && Y + 2 < h)
                    v3 = cubic(px(Y + 2, x0, b), px(Y + 2, x1, b), px(Y + 2, x2, b), px(Y + 2, x3, b), dx);
                else
                    v3 = v2;
                if (Y + 3 >= 0 && Y + 3 < h)
                    v4 = cubic(px(Y + 3, x0, b), px(Y + 3, x1, b), px(Y + 3, x2, b), px(Y + 3, x3, b), dx);
                else
                    v4 = v3;
                const double v = cubic(v1, v2, v3, v4, dy);
                res[b] = v <= 0.0 ? 0 : v >= 255.0 ? 255 : uchar(v);
            }
            const unsigned a = res[3];
            if (a == 255 || a == 0) {
                o[0] = res[0];
                o[1] = res[1];
                o[2] = res[2];
            } else {
                for (int b = 0; b < 3; ++b) {
                    const unsigned v = (255u * res[b]) / a;
                    o[b] = uchar(v < 256 ? v : 255);
                }
            }
            o[3] = res[3];
        }
    }
    return out;
}

void alphaCompositeLikePillow(QImage &dstImg, const QImage &srcImg, QPoint at) {
    Q_ASSERT(dstImg.format() == QImage::Format_RGBA8888 && srcImg.format() == QImage::Format_RGBA8888);
    const int PB = 7;
    for (int y = 0; y < srcImg.height(); ++y) {
        const int ty = y + at.y();
        if (ty < 0 || ty >= dstImg.height())
            continue;
        const uchar *s = srcImg.constScanLine(y);
        uchar *d = dstImg.scanLine(ty);
        for (int x = 0; x < srcImg.width(); ++x) {
            const int tx = x + at.x();
            if (tx < 0 || tx >= dstImg.width())
                continue;
            const uchar *sp = s + x * 4;
            uchar *dp = d + tx * 4;
            if (sp[3] == 0)
                continue;
            const quint32 blend = quint32(dp[3]) * (255 - sp[3]);
            const quint32 outa255 = quint32(sp[3]) * 255 + blend;
            const quint32 coef1 = quint32(sp[3]) * 255 * 255 * (1u << PB) / outa255;
            const quint32 coef2 = 255 * (1u << PB) - coef1;
            for (int b = 0; b < 3; ++b) {
                const quint32 t = sp[b] * coef1 + dp[b] * coef2 + (0x80u << PB);
                dp[b] = uchar((((t >> 8) + t) >> 8) >> PB);
            }
            const quint32 ta = outa255 + 0x80;
            dp[3] = uchar(((ta >> 8) + ta) >> 8);
        }
    }
}

QImage rotateLikePillow(const QImage &src, double angleIn) {
    Q_ASSERT(src.format() == QImage::Format_RGBA8888);
    double angle = std::fmod(angleIn, 360.0);
    if (angle < 0)
        angle += 360.0;
    if (angle == 0)
        return src.copy();
    int w = src.width(), h = src.height();
    if (angle == 180 || angle == 90 || angle == 270) {
        // Pillow здесь просто переставляет точки
        const bool quarter = angle != 180;
        QImage out(quarter ? h : w, quarter ? w : h, QImage::Format_RGBA8888);
        for (int y = 0; y < out.height(); ++y)
            for (int x = 0; x < out.width(); ++x) {
                int sx, sy;
                if (angle == 180) {
                    sx = w - 1 - x;
                    sy = h - 1 - y;
                } else if (angle == 90) { // против часовой
                    sx = w - 1 - y;
                    sy = x;
                } else {
                    sx = y;
                    sy = h - 1 - x;
                }
                memcpy(out.scanLine(y) + x * 4, src.constScanLine(sy) + sx * 4, 4);
            }
        return out;
    }
    const double cx = w / 2.0, cy = h / 2.0;
    const double rad = -(angle * M_PI / 180.0);
    double m[6] = {round15(std::cos(rad)), round15(std::sin(rad)), 0.0, round15(-std::sin(rad)), round15(std::cos(rad)), 0.0};
    auto tr = [&](double x, double y, double &ox, double &oy) {
        ox = m[0] * x + m[1] * y + m[2];
        oy = m[3] * x + m[4] * y + m[5];
    };
    tr(-cx, -cy, m[2], m[5]);
    m[2] += cx;
    m[5] += cy;
    double xs[4], ys[4];
    const double corners[4][2] = {{0, 0}, {double(w), 0}, {double(w), double(h)}, {0, double(h)}};
    for (int i = 0; i < 4; ++i)
        tr(corners[i][0], corners[i][1], xs[i], ys[i]);
    const int nw = int(std::ceil(*std::max_element(xs, xs + 4)) - std::floor(*std::min_element(xs, xs + 4)));
    const int nh = int(std::ceil(*std::max_element(ys, ys + 4)) - std::floor(*std::min_element(ys, ys + 4)));
    double c2, c5;
    tr(-(nw - w) / 2.0, -(nh - h) / 2.0, c2, c5);
    m[2] = c2;
    m[5] = c5;
    return affineLikePillow(src, QSize(nw, nh), m);
}

// ------------------------------------------------------------------ готовый слой фразы
Rendered render(const QString &textIn, const QString &path, const Geom &geomIn, const Style &st, QPoint origin, const Mask *free, bool bubble,
                bool shared, const QList<QPointF> &centers, bool boldAll, const Layout *preset) {
    Rendered out;
    Geom geom = geomIn;
    QString text = textIn;
    int tail = 0;
    // Жирность: буквы утолщаются на месте, ширина строк и переносы от неё не зависят.
    QList<QChar> srcChars;
    QList<bool> srcBold;
    bool anyMark = false;
    for (QChar c : text)
        anyMark = anyMark || isMark(c);
    if (boldAll || anyMark) {
        QString chars;
        QList<bool> flags;
        bool b = boldAll;
        for (QChar c : text) {
            const char16_t u = c.unicode();
            if (u == kBoldOn)
                b = true;
            else if (u == kBoldOff)
                b = boldAll;
            else if (isMark(c)) {
                if (u != kColorOff && u != kLetterOff && !(u >= kItalicOn && u <= kStrikeOff))
                    out.unsupported = true; // свой цвет слова или правка букв
                else
                    out.unsupported = out.unsupported || (u >= kItalicOn && u <= kStrikeOff && (u % 2 == 0));
            } else {
                chars += c;
                flags << b;
            }
        }
        text = chars;
        for (int i = 0; i < chars.size(); ++i)
            if (!chars[i].isSpace()) {
                srcChars << chars[i];
                srcBold << flags[i];
            }
    }
    const auto probe = fontAt(path, 48);
    const bool hasTilde = probe && probe->draws(U'~');
    if (!hasTilde) {
        int start = text.size();
        while (start > 0 && text[start - 1] == QLatin1Char('~'))
            --start;
        if (start < text.size() && !text.left(start).trimmed().isEmpty()) {
            // В шрифте нет волнистой черты, а текст ею кончается («Ах~»). Черту дорисуем после слова сами
            // и размер букв подбираем без неё.
            tail = int(text.size()) - start;
            text = text.left(start);
            while (!text.isEmpty() && text.back().isSpace())
                text.chop(1);
            QString noSp = text;
            const int nLet = qMax(1, int(noSp.remove(QLatin1Char(' ')).size()));
            const double keep = geom.flatMarks ? (nLet * 0.8) / (nLet * 0.8 + tail * 0.95) : 1.0;
            geom.w *= keep;
            if (geom.maxW != 0)
                geom.maxW *= keep;
        }
    }
    const double sw0 = !st.stroke.isEmpty() ? st.strokeW : 0.0;
    const bool man = st.strokeManual;
    QStringList ownLines;
    const bool hasBreaks = text.contains(QLatin1Char('\n'));
    if (hasBreaks && !geom.vertical)
        ownLines = text.split(QLatin1Char('\n'));
    if (hasBreaks)
        text = splitWs(text).join(QLatin1Char(' '));
    // небольшой наклон — до 6 градусов — вписыванию в пузырь не мешает
    const bool useFree = free && !free->empty() && std::abs(geom.angle) < 6 && !geom.vertical;
    std::optional<Layout> layOpt;
    if (preset)
        layOpt = *preset;
    else if (useFree)
        layOpt = layoutShape(text, path, geom, *free, bubble, shared, sw0, man, centers);
    if (!layOpt)
        layOpt = layoutBox(text, path, geom, 1.0, sw0, man);
    if (!ownLines.isEmpty() && !preset)
        layOpt = layoutFixed(ownLines, path, geom, layOpt->center, useFree ? free : nullptr, sw0, man);
    const Layout lay = *layOpt;
    const auto font = lay.font;
    const QStringList lines = lay.lines;
    const double pitch = lay.pitch, cap = lay.cap;
    int sw = 0;
    if (!st.stroke.isEmpty() && st.strokeW > 0) {
        if (st.strokeManual) {
            sw = pyRound(qMax(1.0, st.strokeW));
        } else {
            sw = pyRound(qMax(1.0, st.strokeW * lay.shrink));
            sw = qMin(sw, qMax(1, int(cap * 0.3)));
        }
    }
    // какие буквы готовых строк жирные: идём по строкам и сверяем буквы с исходным текстом по порядку
    QList<QList<bool>> lineFlags;
    int boldW = 0;
    if (!srcChars.isEmpty()) {
        int idx = 0;
        bool prev = false, any = false;
        for (bool f : std::as_const(srcBold))
            any = any || f;
        for (const QString &l : lines) {
            QList<bool> row;
            for (QChar c : l) {
                if (!c.isSpace() && idx < srcChars.size() && c == srcChars[idx]) {
                    prev = srcBold[idx];
                    ++idx;
                }
                row << prev; // пробел и дефис переноса — как у соседней буквы
            }
            lineFlags << row;
        }
        if (any)
            boldW = qMax(1, pyRound(cap * 0.055));
        else
            lineFlags.clear();
    }
    std::vector<double> widths;
    double bw = lines.isEmpty() ? 1.0 : 0.0;
    for (int i = 0; i < lines.size(); ++i) {
        widths.push_back(lineWidth(lines[i], *font, cap));
        bw = i == 0 ? widths.back() : qMax(bw, widths.back());
    }
    const double bh = pitch * (lines.size() - 1) + cap;
    const int pad = int(sw + boldW + font->size() * 0.6 + 6 + 0);
    const double tailW = tail ? cap * (0.85 * tail + 0.1) : 0.0;
    const int padx = pad + int(std::ceil(tailW)); // место под висячую черту (с обеих сторон, чтобы центр не уехал)
    const int cw = int(bw + 2 * padx) + 2, ch = int(bh + 2 * pad) + 2;
    QImage layer(cw, ch, QImage::Format_RGBA8888);
    layer.fill(Qt::transparent);
    const QString align = geom.vertical ? QStringLiteral("center") : geom.align;
    struct Spot { double x, baseY; QString line, anchor; };
    QList<Spot> spots;
    for (int i = 0; i < lines.size(); ++i) {
        const double baseY = pad + cap + i * pitch;
        if (align == QLatin1String("left"))
            spots << Spot{double(padx), baseY, lines[i], QStringLiteral("ls")};
        else if (align == QLatin1String("right"))
            spots << Spot{padx + bw, baseY, lines[i], QStringLiteral("rs")};
        else
            spots << Spot{padx + bw / 2.0, baseY, lines[i], QStringLiteral("ms")};
    }
    // Волнистая линия (черты нет в шрифте) — рисуется своими средствами, не точка в точку со старой программой
    auto wavy = [&](double x0, double x1, double baseY, int n, int extra, const QColor &color) {
        out.approx = true;
        QPainter p(&layer);
        p.setRenderHint(QPainter::Antialiasing, false);
        const double mid = baseY - cap * 0.45, amp = cap * 0.16;
        QPolygonF pts;
        for (int t = 0; t <= 40; ++t)
            pts << QPointF(x0 + (x1 - x0) * t / 40.0, mid - amp * std::sin(2 * M_PI * n * t / 40.0));
        const int wd = qMax(2, pyRound(cap * 0.15)) + 2 * extra;
        p.setPen(QPen(color, wd, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setCompositionMode(QPainter::CompositionMode_Source);
        p.drawPolyline(pts);
    };
    auto drawLine = [&](double x, double baseY, const QString &line, const QString &anchor, const QColor &color, int width) {
        if (!line.contains(QLatin1Char('~')) || hasTilde) {
            drawText(layer, QPointF(x, baseY), line, *font, color, anchor, width);
            return;
        }
        const double total = lineWidth(line, *font, cap);
        double cur = anchor[0] == QLatin1Char('l') ? x : anchor[0] == QLatin1Char('r') ? x - total : x - total / 2.0;
        int i = 0;
        while (i < line.size()) {
            int j = i;
            const bool tilde = line[i] == QLatin1Char('~');
            while (j < line.size() && (line[j] == QLatin1Char('~')) == tilde)
                ++j;
            const QString seg = line.mid(i, j - i);
            double w;
            if (tilde) {
                w = cap * 1.0 * seg.size() + cap * 0.15;
                wavy(cur + cap * 0.15, cur + w - cap * 0.05, baseY, int(seg.size()), width, color);
            } else {
                w = font->length(seg);
                drawText(layer, QPointF(cur, baseY), seg, *font, color, QStringLiteral("ls"), width);
            }
            cur += w;
            i = j;
        }
    };
    auto drawLines = [&](const QColor &color, int width) {
        for (const Spot &s : std::as_const(spots))
            if (!s.line.isEmpty())
                drawLine(s.x, s.baseY, s.line, s.anchor, color, width);
    };
    auto boldPass = [&](const QColor &color, int width) {
        // Поверх обычных букв — те же буквы потолще, только на жирных кусках
        for (int li = 0; li < spots.size() && li < lineFlags.size(); ++li) {
            const Spot &s = spots[li];
            const QList<bool> &lf = lineFlags[li];
            const double total = widths[size_t(li)];
            const double x0 = s.anchor[0] == QLatin1Char('l') ? s.x : s.anchor[0] == QLatin1Char('r') ? s.x - total : s.x - total / 2.0;
            int i = 0;
            while (i < s.line.size()) {
                if (!lf[i] || s.line[i].isSpace()) {
                    ++i;
                    continue;
                }
                int j = i;
                while (j < s.line.size() && lf[j])
                    ++j;
                QString seg = s.line.mid(i, j - i);
                while (!seg.isEmpty() && seg.back().isSpace())
                    seg.chop(1);
                if (!seg.isEmpty())
                    drawText(layer, QPointF(x0 + font->length(s.line.left(i)), s.baseY), seg, *font, color, QStringLiteral("ls"), width);
                i = j;
            }
        }
    };
    auto wave = [&](const QColor &color, int extra) {
        const Spot &s = spots.last();
        const double w = widths.back();
        const double end = s.anchor[0] == QLatin1Char('l') ? s.x + w : s.anchor[0] == QLatin1Char('r') ? s.x : s.x + w / 2.0;
        wavy(end + cap * 0.12, end + tailW, s.baseY, tail, extra, color);
    };
    // Два прохода: сначала обводка всех строк, потом заливка всех строк —
    // иначе обводка следующей строки закрашивает буквы предыдущей.
    if (sw > 0) {
        const QColor sc(st.stroke);
        drawLines(sc, sw);
        boldPass(sc, sw + boldW);
        if (tail)
            wave(sc, sw);
    }
    const QColor fc(st.fill);
    drawLines(fc, 0);
    if (boldW > 0)
        boldPass(fc, boldW);
    if (tail)
        wave(fc, 0);
    const double angle = geom.angle;
    if (std::abs(angle) >= 0.5)
        layer = rotateLikePillow(layer, angle);
    double cx = origin.x() + geom.cx, cy = origin.y() + geom.cy;
    if (lay.center) {
        cx = origin.x() + lay.center->x();
        cy = origin.y() + lay.center->y();
    }
    // выравнивание по краю: держим тот же левый (или правый) край, что в оригинале
    double shift = 0.0;
    if (align == QLatin1String("left"))
        shift = (bw - geom.w) / 2.0;
    else if (align == QLatin1String("right"))
        shift = -(bw - geom.w) / 2.0;
    if (shift != 0.0) {
        const double a = angle * M_PI / 180.0;
        cx += shift * std::cos(a);
        cy -= shift * std::sin(a);
    }
    out.left = pyRound(cx - layer.width() / 2.0);
    out.top = pyRound(cy - layer.height() / 2.0);
    out.layer = layer;
    out.size = font->size();
    out.shrink = lay.shrink;
    out.lines = lines;
    out.strokeW = sw;
    return out;
}
// ------------------------------------------------------------------ новая раскладка в пузыре
std::vector<float> edgeDistance(const Mask &free) {
    // Всё свободно (рамка надписи): ближайшая занятая точка — край картинки прямо слева, справа, сверху или снизу,
    // расстояние — целое число точек; общий расчёт даёт то же самое (проверено автотестом edgeDistanceFullRect)
    if (!free.bits.empty() && std::all_of(free.bits.begin(), free.bits.end(), [](quint8 b) { return b != 0; })) {
        const int W = free.w, H = free.h;
        std::vector<float> out(size_t(W) * H);
        for (int y = 0; y < H; ++y) {
            const int dy = qMin(y + 1, H - y);
            float *row = out.data() + size_t(y) * W;
            for (int x = 0; x < W; ++x)
                row[x] = float(qMin(dy, qMin(x + 1, W - x)));
        }
        return out;
    }
    return detail::edgeDistanceExact(free);
}

std::vector<float> detail::edgeDistanceExact(const Mask &free) {
    // Точное евклидово расстояние (Фельценсвальб — Хуттенлохер): сначала по столбцам, потом по строкам
    const int W = free.w, H = free.h;
    const float INF = 1e20f;
    std::vector<float> g(size_t(W) * H);
    for (int x = 0; x < W; ++x) {
        // по столбцу: расстояние до ближайшей занятой точки сверху и снизу; край картинки — занято
        int d = 0;
        for (int y = 0; y < H; ++y) {
            d = free.at(x, y) ? d + 1 : 0;
            g[size_t(y) * W + x] = float(d);
        }
        d = 0;
        for (int y = H - 1; y >= 0; --y) {
            d = free.at(x, y) ? d + 1 : 0;
            g[size_t(y) * W + x] = qMin(g[size_t(y) * W + x], float(d));
        }
    }
    std::vector<float> out(size_t(W) * H);
    std::vector<float> f(size_t(W) + 2), z(size_t(W) + 3);
    std::vector<int> v(size_t(W) + 2);
    for (int y = 0; y < H; ++y) {
        // столбцы −1 и W — занятые (край картинки)
        const int n = W + 2;
        for (int i = 0; i < n; ++i) {
            const float gv = (i == 0 || i == n - 1) ? 0.0f : g[size_t(y) * W + (i - 1)];
            f[size_t(i)] = gv >= INF ? INF : gv * gv;
        }
        int k = 0;
        v[0] = 0;
        z[0] = -INF;
        z[1] = INF;
        for (int q = 1; q < n; ++q) {
            float sInt;
            while (true) {
                const int p = v[size_t(k)];
                sInt = ((f[size_t(q)] + float(q) * q) - (f[size_t(p)] + float(p) * p)) / (2.0f * q - 2.0f * p);
                if (sInt <= z[size_t(k)] && k > 0)
                    --k;
                else
                    break;
            }
            ++k;
            v[size_t(k)] = q;
            z[size_t(k)] = sInt;
            z[size_t(k) + 1] = INF;
        }
        k = 0;
        for (int q = 1; q < n - 1; ++q) {
            while (z[size_t(k) + 1] < float(q))
                ++k;
            const int p = v[size_t(k)];
            out[size_t(y) * W + (q - 1)] = std::sqrt(float(q - p) * (q - p) + f[size_t(p)]);
        }
    }
    return out;
}

namespace {
// Короткие служебные слова: в конце строки смотрятся оторванными от своего слова
bool isFunctionWord(const QString &w) {
    static const QSet<QString> set{"в", "во", "на", "и", "а", "но", "не", "ни", "с", "со", "к", "ко", "у", "о", "об", "за", "из", "от", "по", "до", "для",
                                   "что", "как", "же", "бы", "ли", "да", "то", "без", "при", "над", "под", "про", "я", "ты", "мы", "он", "вы",
                                   "a", "an", "the", "of", "to", "in", "on", "at", "and", "or", "but", "is", "i"};
    QString t = w.toLower();
    while (!t.isEmpty() && !t.back().isLetter())
        t.chop(1);
    return set.contains(t);
}
int letterCount(const QString &s) {
    int n = 0;
    for (QChar c : s)
        n += c.isLetter();
    return n;
}
struct Broken { QStringList lines; std::vector<int> at; double slack = 0, penalty = 0; int soft = 0; bool ok = false; };
QString pieceLine(const QList<Piece> &ps, int a, int b) { // строка из кусков [a, b)
    QString t;
    for (int k = a; k < b; ++k)
        t += ((ps[k].space && k > a) ? QStringLiteral(" ") : QString()) + ps[k].text;
    if (ps[b - 1].soft)
        t += QLatin1Char('-');
    return t;
}

// Лучшее разбиение кусков ровно на widths.size() строк: перебор всех разбиений (динамическое программирование)
// lengths — запомненные ширины строк из кусков [a, b) для этого размера (одни и те же строки меряются сотни раз)
Broken breakLines(const QList<Piece> &ps, const std::function<double(int, int)> &measure, const std::vector<double> &widths, std::vector<double> &lengths) {
    const int n = int(widths.size()), m = int(ps.size());
    Broken res;
    if (m < n || n == 0)
        return res;
    const double BAD = 1e18;
    struct Cell { double cost = 1e18, slack = 0, pen = 0; int from = -1; };
    std::vector<std::vector<Cell>> dp(size_t(n) + 1, std::vector<Cell>(size_t(m) + 1));
    dp[0][0].cost = 0;
    for (int i = 1; i <= n; ++i) {
        for (int b = i; b <= m - (n - i); ++b) {
            for (int a = b - 1; a >= i - 1; --a) {
                if (dp[size_t(i) - 1][size_t(a)].cost >= BAD)
                    continue;
                double &memo = lengths[size_t(a) * (size_t(m) + 1) + size_t(b)];
                if (memo < 0)
                    memo = measure(a, b);
                const double len = memo;
                if (len > widths[size_t(i) - 1])
                    break; // длиннее уже не влезет
                const double fill = len / widths[size_t(i) - 1];
                double slack = (1 - fill) * (1 - fill);
                double pen = 0;
                const bool last = i == n;
                bool oneWord = true;
                for (int k = a + 1; k < b && oneWord; ++k)
                    oneWord = !ps[k].space;
                if (n > 1 && oneWord && !ps[b - 1].soft && b - a == 1 && (letterCount(ps[a].text) <= 3 || isFunctionWord(ps[a].text)))
                    pen += 0.20;                                  // одинокое короткое или служебное слово на строке
                if (!last) {
                    const Piece &endPiece = ps[b - 1];
                    if (endPiece.soft)
                        pen += 0.34;                              // слово разорвано по слогам: только ради заметно более крупных букв
                    else if (!ps[b].space)                         // разрыв по собственному дефису слова;
                        pen += (letterCount(endPiece.text) <= 2 || letterCount(ps[b].text) <= 2) ? 0.45 : 0.30; // «ВА-А-АУ» рвать хуже, чем «КАК-НИБУДЬ»
                    else {
                        const QChar e = endPiece.text.isEmpty() ? QChar() : endPiece.text.back();
                        if (QStringLiteral(".!?…").contains(e))
                            pen -= 0.08;                          // конец предложения — лучшее место для разрыва
                        else if (QStringLiteral(",:;—").contains(e))
                            pen -= 0.05;                          // после запятой тоже хорошо
                        else if (isFunctionWord(endPiece.text) && !oneWord)
                            pen += 0.11;                          // предлог или союз в конце строки
                    }
                } else if (n > 1 && fill < 0.3) {
                    pen += 0.05;                                  // последняя строка-огрызок
                }
                // разрыв по смыслу: начало нового предложения не оставляем хвостом в конце строки,
                // а конец предложения — одиноким словом в начале следующей
                auto endsSentence = [&](int k) {
                    const QString &w = ps[k].text;
                    return !ps[k].soft && !w.isEmpty() && QStringLiteral(".!?…").contains(w.back()) && (k + 1 >= m || ps[k + 1].space);
                };
                if (!last && b - a >= 2 && endsSentence(b - 2) && !endsSentence(b - 1))
                    pen += 0.14;
                if (i > 1 && b - a >= 2 && endsSentence(a) && !endsSentence(a - 1))
                    pen += 0.10;
                const Cell &prev = dp[size_t(i) - 1][size_t(a)];
                const double cost = prev.cost + slack + pen * 6.0;
                Cell &cur = dp[size_t(i)][size_t(b)];
                if (cost < cur.cost - 1e-12) {
                    cur.cost = cost;
                    cur.slack = prev.slack + slack;
                    cur.pen = prev.pen + pen;
                    cur.from = a;
                }
            }
        }
    }
    if (dp[size_t(n)][size_t(m)].cost >= BAD)
        return res;
    QStringList lines;
    int b = m;
    for (int i = n; i >= 1; --i) {
        const int a = dp[size_t(i)][size_t(b)].from;
        lines.prepend(pieceLine(ps, a, b));
        res.at.insert(res.at.begin(), a);
        res.soft += ps[b - 1].soft && i < n;
        b = a;
    }
    res.at.push_back(m);
    res.lines = lines;
    res.slack = dp[size_t(n)][size_t(m)].slack;
    res.penalty = dp[size_t(n)][size_t(m)].pen;
    res.ok = true;
    return res;
}
}

static std::optional<BubbleLayout> layoutBubbleIn(const QString &text, const QString &path, const Mask &bubble, const BubbleOptions &opt);

static std::optional<BubbleLayout> layoutOne(const QString &text, const QString &path, const Mask &whole, const BubbleOptions &opt);
// ширина волны из n знаков «~»: по высоте буквы на знак и небольшой зазор перед волной
static double waveWidth(double cap, int n) { return cap * (1.0 * n + 0.15); }
namespace {
// Каким файлом рисовать кусок: настоящий жирный / наклонный / жирный наклонный той же семьи, а чего нет — делаем сами
// (жирный — утолщением букв, курсив — наклоном букв)
struct FacePick { QString path; bool fauxBold = false, fauxItalic = false; };
FacePick pickFace(const QString &base, quint8 style) {
    const bool bold = style & kStyleBold, italic = style & kStyleItalic;
    if (!bold && !italic)
        return {base, false, false};
    QString p = styleSibling(base, bold, italic);
    if (!p.isEmpty())
        return {p, false, false};
    if (bold && italic) {
        p = styleSibling(base, true, false);
        if (!p.isEmpty())
            return {p, false, true};
        p = styleSibling(base, false, true);
        if (!p.isEmpty())
            return {p, true, false};
    }
    return {base, bold, italic};
}
const double kShear = 0.2; // наклон самодельного курсива: доля высоты
// утолщение самодельного жирного: примерно на треть толщины штриха (больше — у плотных шрифтов заплывают просветы букв)
int fauxThick(double cap) { return qMax(1, pyRound(cap * 0.035)); }
// подчёркивание и зачёркивание: тонкая черта; подчёркивание — чуть ниже базовой линии, зачёркивание — посередине буквы
double barThick(double cap) { return qMax(1.0, std::round(cap * 0.08)); }
double underGap(double cap) { return cap * 0.13; }
// размер шрифта куска с правкой букв
int fixedSize(int size, const LetterFix *fix) { return fix ? qMax(4, int(std::lround(size * fix->sizePercent / 100.0))) : size; }
double runWidthOf(const BubbleLayout::Run &r, const QString &base, int sizeIn, double capIn, const QList<LetterFix> &fixes = {}) {
    const LetterFix *fix = r.fix >= 0 && r.fix < fixes.size() ? &fixes[r.fix] : nullptr;
    const int size = fixedSize(sizeIn, fix);
    const double cap = capIn * size / qMax(1, sizeIn);
    if (r.style & kStyleWave)
        return waveWidth(cap, int(r.text.size()));
    const FacePick pick = pickFace(base, r.style);
    const auto face = fontAt(pick.path, size);
    if (!face)
        return 0;
    // утолщённые буквы шире на толщину с каждой стороны; наклонённые — верх последней буквы уходит вправо
    return face->length(r.text) + (pick.fauxBold ? 2.0 * fauxThick(cap) : 0.0) + (pick.fauxItalic ? cap * kShear * 0.5 : 0.0);
}
}

StyledText decodeStyled(const QString &marked, bool boldAll) {
    StyledText out;
    quint8 now = boldAll ? kStyleBold : 0;
    qint16 color = -1, fix = -1;
    for (QChar c : marked) {
        const char16_t u = c.unicode();
        if (u == kBoldOn)
            now |= kStyleBold;
        else if (u == kBoldOff)
            now = boldAll ? now : quint8(now & ~kStyleBold);
        else if (u == kItalicOn)
            now |= kStyleItalic;
        else if (u == kItalicOff)
            now &= ~kStyleItalic;
        else if (u == kUnderOn)
            now |= kStyleUnder;
        else if (u == kUnderOff)
            now &= ~kStyleUnder;
        else if (u == kStrikeOn)
            now |= kStyleStrike;
        else if (u == kStrikeOff)
            now &= ~kStyleStrike;
        else if (u >= 0xE100 && u <= 0xE1FF)
            color = qint16(u - 0xE100);
        else if (u == kColorOff)
            color = -1;
        else if (u >= 0xE200 && u <= 0xE2FF)
            fix = qint16(u - 0xE200);
        else if (u == kLetterOff)
            fix = -1;
        else if (isMark(c))
            continue;
        else {
            out.text += c;
            out.style << now;
            out.color << color;
            out.fix << fix;
        }
    }
    return out;
}

QString encodeStyled(const QString &text, const QList<quint8> &style, const QList<qint16> &color, const QList<qint16> &fix) {
    static const struct { quint8 bit; char16_t on, off; } marks[] = {
        {kStyleBold, kBoldOn, kBoldOff}, {kStyleItalic, kItalicOn, kItalicOff}, {kStyleUnder, kUnderOn, kUnderOff}, {kStyleStrike, kStrikeOn, kStrikeOff}};
    QString out;
    quint8 now = 0;
    qint16 nowColor = -1, nowFix = -1;
    for (int i = 0; i <= text.size(); ++i) {
        const quint8 want = i < text.size() && i < style.size() ? style[i] : 0;
        for (const auto &mk : marks)
            if ((now ^ want) & mk.bit)
                out += QChar((want & mk.bit) ? mk.on : mk.off);
        now = want;
        const qint16 wantColor = i < text.size() && i < color.size() ? color[i] : qint16(-1);
        if (wantColor != nowColor) {
            if (nowColor >= 0)
                out += QChar(kColorOff);
            if (wantColor >= 0)
                out += QChar(char16_t(0xE100 + wantColor));
            nowColor = wantColor;
        }
        const qint16 wantFix = i < text.size() && i < fix.size() ? fix[i] : qint16(-1);
        if (wantFix != nowFix) {
            if (nowFix >= 0)
                out += QChar(kLetterOff);
            if (wantFix >= 0)
                out += QChar(char16_t(0xE200 + wantFix));
            nowFix = wantFix;
        }
        if (i < text.size())
            out += text[i];
    }
    return out;
}

namespace {
// Разрезать пузырь по «талии»: две глубокие вмятины контура напротив друг друга, короткий разрез между ними,
// по обе стороны — большие части. Хвостик и бугорки «облака» так не режутся: отрезанная часть вышла бы маленькой.
// (По одной только ширине это не поймать: у двух вытянутых пузырей, слипшихся боками, место стыка шире их самих.)
std::optional<std::pair<Mask, Mask>> cutAtWaist(const Mask &m) {
    const int W = m.w, H = m.h;
    std::vector<QPoint> edge;
    qint64 area = 0;
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            if (!m.at(x, y))
                continue;
            ++area;
            if (x == 0 || y == 0 || x == W - 1 || y == H - 1 || !m.at(x - 1, y) || !m.at(x + 1, y) || !m.at(x, y - 1) || !m.at(x, y + 1))
                edge.push_back(QPoint(x, y));
        }
    if (area < 400 || edge.size() < 20)
        return std::nullopt;
    // выпуклая оболочка контура
    std::vector<QPoint> pts = edge;
    std::sort(pts.begin(), pts.end(), [](QPoint a, QPoint b) { return a.x() != b.x() ? a.x() < b.x() : a.y() < b.y(); });
    auto cross = [](QPoint o, QPoint a, QPoint b) { return qint64(a.x() - o.x()) * (b.y() - o.y()) - qint64(a.y() - o.y()) * (b.x() - o.x()); };
    std::vector<QPoint> hull(pts.size() * 2);
    size_t k = 0;
    for (size_t i = 0; i < pts.size(); ++i) {
        while (k >= 2 && cross(hull[k - 2], hull[k - 1], pts[i]) <= 0)
            --k;
        hull[k++] = pts[i];
    }
    for (size_t i = pts.size() - 1, t = k + 1; i-- > 0;) {
        while (k >= t && cross(hull[k - 2], hull[k - 1], pts[i]) <= 0)
            --k;
        hull[k++] = pts[i];
    }
    hull.resize(k > 1 ? k - 1 : k);
    if (hull.size() < 3)
        return std::nullopt;
    // глубина вмятины в каждой точке контура — расстояние до оболочки
    auto depthOf = [&](QPoint p) {
        double best = 1e18;
        for (size_t i = 0; i < hull.size(); ++i) {
            const QPointF a = hull[i], b = hull[(i + 1) % hull.size()];
            const QPointF ab = b - a, ap = QPointF(p) - a;
            const double len2 = ab.x() * ab.x() + ab.y() * ab.y();
            const double t = len2 > 0 ? qBound(0.0, (ap.x() * ab.x() + ap.y() * ab.y()) / len2, 1.0) : 0.0;
            best = qMin(best, std::hypot(ap.x() - t * ab.x(), ap.y() - t * ab.y()));
        }
        return best;
    };
    const double side = std::sqrt(double(area));
    const double deep = qMax(3.0, 0.05 * side);
    std::vector<int> mark(size_t(W) * H, -1); // номер точки контура с глубокой вмятиной
    std::vector<double> depth(edge.size());
    for (size_t i = 0; i < edge.size(); ++i) {
        depth[i] = depthOf(edge[i]);
        if (depth[i] >= deep)
            mark[size_t(edge[i].y()) * W + edge[i].x()] = int(i);
    }
    // вмятины — связные куски контура с заметной глубиной; концы разреза ищем среди их точек (не чаще чем через одну-две)
    struct Spot { QPoint p; int notch; };
    std::vector<Spot> spots;
    std::vector<char> seen(edge.size(), 0);
    int nNotches = 0;
    for (size_t i = 0; i < edge.size(); ++i) {
        if (depth[i] < deep || seen[i])
            continue;
        std::vector<int> stack{int(i)}, members;
        seen[i] = 1;
        while (!stack.empty()) {
            const int c = stack.back();
            stack.pop_back();
            members.push_back(c);
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx) {
                    const int nx = edge[size_t(c)].x() + dx, ny = edge[size_t(c)].y() + dy;
                    if (nx < 0 || ny < 0 || nx >= W || ny >= H)
                        continue;
                    const int j = mark[size_t(ny) * W + nx];
                    if (j >= 0 && !seen[size_t(j)]) {
                        seen[size_t(j)] = 1;
                        stack.push_back(j);
                    }
                }
        }
        std::sort(members.begin(), members.end()); // порядок не должен зависеть от обхода
        const size_t stride = qMax<size_t>(1, members.size() / 200);
        for (size_t q = 0; q < members.size(); q += stride)
            spots.push_back({edge[size_t(members[q])], nNotches});
        ++nNotches;
    }
    if (nNotches < 2 || nNotches > 24)
        return std::nullopt;
    auto linePoints = [](QPoint a, QPoint b) { // линия без диагональных щелей: заливка по четырём соседям через неё не пройдёт
        std::vector<QPoint> out;
        int x = a.x(), y = a.y();
        const int dx = std::abs(b.x() - a.x()), dy = std::abs(b.y() - a.y()), sx = a.x() < b.x() ? 1 : -1, sy = a.y() < b.y() ? 1 : -1;
        int err = dx - dy;
        out.push_back(QPoint(x, y));
        while (x != b.x() || y != b.y()) {
            const int e2 = 2 * err;
            if (e2 > -dy && e2 < dx) { // шаг по диагонали делаем в два приёма
                err -= dy;
                x += sx;
                out.push_back(QPoint(x, y));
                err += dx;
                y += sy;
            } else if (e2 > -dy) {
                err -= dy;
                x += sx;
            } else {
                err += dx;
                y += sy;
            }
            out.push_back(QPoint(x, y));
        }
        return out;
    };
    struct Cut { double len = 1e18; std::vector<quint8> first; qint64 a = 0, b = 0; };
    Cut best;
    // пары точек из разных вмятин, от самого короткого разреза к длинным: первая годная пара и есть талия
    struct Pair { double len; int i, j; };
    std::vector<Pair> pairs;
    for (size_t i = 0; i < spots.size(); ++i)
        for (size_t j = i + 1; j < spots.size(); ++j) {
            if (spots[i].notch == spots[j].notch)
                continue;
            const double len = std::hypot(spots[i].p.x() - spots[j].p.x(), spots[i].p.y() - spots[j].p.y());
            if (len <= 0.9 * side)
                pairs.push_back({len, int(i), int(j)});
        }
    std::stable_sort(pairs.begin(), pairs.end(), [](const Pair &a, const Pair &b) { return a.len < b.len; });
    std::vector<std::pair<QPoint, QPoint>> failed; // рядом с негодным разрезом (поперёк хвостика, например) снова не пробуем
    const double skip = qMax(4.0, 0.04 * side);
    int floods = 0;
    for (const Pair &pr : pairs) {
        if (!best.first.empty() || floods >= 300)
            break;
        const QPoint pi = spots[size_t(pr.i)].p, pj = spots[size_t(pr.j)].p;
        const double len = pr.len;
        bool known = false;
        for (const auto &f : failed)
            known = known || (std::hypot(f.first.x() - pi.x(), f.first.y() - pi.y()) < skip && std::hypot(f.second.x() - pj.x(), f.second.y() - pj.y()) < skip)
                    || (std::hypot(f.first.x() - pj.x(), f.first.y() - pj.y()) < skip && std::hypot(f.second.x() - pi.x(), f.second.y() - pi.y()) < skip);
        if (known)
            continue;
        {
            // вмятина на картинке из точек редко кончается ровно одной точкой: продлеваем разрез за оба конца до края пузыря,
            // иначе части остаются соединены щёлкой в одну точку
            QPoint ends[2] = {pi, pj};
            const double ux = (pj.x() - pi.x()) / qMax(1.0, len), uy = (pj.y() - pi.y()) / qMax(1.0, len);
            for (int e = 0; e < 2; ++e) {
                const double sgn = e ? 1.0 : -1.0;
                for (int step = 1; step <= qMax(6, int(0.25 * len)); ++step) {
                    const QPoint q(int(std::lround((e ? pj : pi).x() + sgn * ux * step)), int(std::lround((e ? pj : pi).y() + sgn * uy * step)));
                    if (q.x() < 0 || q.y() < 0 || q.x() >= W || q.y() >= H || !m.at(q.x(), q.y()))
                        break;
                    ends[e] = q;
                }
            }
            const std::vector<QPoint> line = linePoints(ends[0], ends[1]);
            bool inside = true;
            for (const QPoint &p : line)
                inside = inside && m.at(p.x(), p.y());
            if (!inside) {
                failed.push_back({pi, pj});
                continue;
            }
            std::vector<quint8> part(size_t(W) * H, 0); // 1 — первая часть, 2 — разрез
            for (const QPoint &p : line)
                part[size_t(p.y()) * W + p.x()] = 2;
            // заливка первой части от любой свободной точки вне разреза
            int seed = -1;
            for (int q = 0; q < W * H && seed < 0; ++q)
                if (m.bits[size_t(q)] && !part[size_t(q)])
                    seed = q;
            if (seed < 0)
                continue;
            ++floods;
            std::vector<int> stack{seed};
            part[size_t(seed)] = 1;
            qint64 a = 0;
            while (!stack.empty()) {
                const int c = stack.back();
                stack.pop_back();
                ++a;
                const int cx = c % W, cy = c / W;
                const int nb[4][2] = {{cx - 1, cy}, {cx + 1, cy}, {cx, cy - 1}, {cx, cy + 1}};
                for (const auto &n : nb) {
                    if (n[0] < 0 || n[1] < 0 || n[0] >= W || n[1] >= H)
                        continue;
                    const size_t at = size_t(n[1]) * W + n[0];
                    if (m.bits[at] && !part[at]) {
                        part[at] = 1;
                        stack.push_back(int(at));
                    }
                }
            }
            const qint64 b = area - a - qint64(line.size());
            // обе части большие, и разрез заметно уже каждой из них
            if (a < 0.2 * area || b < 0.2 * area || len > 0.95 * std::sqrt(double(qMin(a, b)))) {
                failed.push_back({pi, pj});
                continue;
            }
            best.len = len;
            best.first = std::move(part);
            best.a = a;
            best.b = b;
        }
    }
    if (best.first.empty())
        return std::nullopt;
    Mask one, two;
    one.w = two.w = W;
    one.h = two.h = H;
    one.bits.assign(size_t(W) * H, 0);
    two.bits.assign(size_t(W) * H, 0);
    for (size_t q = 0; q < best.first.size(); ++q) {
        if (!m.bits[q])
            continue;
        if (best.first[q] == 1)
            one.bits[q] = 1;
        else
            two.bits[q] = 1; // сам разрез отдаём второй части
    }
    return std::make_pair(std::move(one), std::move(two));
}
}

std::vector<Mask> splitLobes(const Mask &bubble) {
    std::vector<Mask> out;
    if (bubble.empty())
        return out;
    out.push_back(bubble);
    // режем по талии, пока режется (не больше четырёх частей)
    for (size_t i = 0; i < out.size() && out.size() < 4;) {
        if (auto cut = cutAtWaist(out[i])) {
            out[i] = std::move(cut->first);
            out.push_back(std::move(cut->second));
        } else {
            ++i;
        }
    }
    if (out.size() < 2)
        return out;
    // порядок чтения: сверху вниз; если части почти на одной высоте — слева направо
    struct Mid { double x = 0, y = 0, n = 0; };
    std::vector<std::pair<Mid, Mask>> parts;
    double total = 0;
    for (Mask &m : out) {
        Mid c;
        for (int y = 0; y < m.h; ++y)
            for (int x = 0; x < m.w; ++x)
                if (m.at(x, y)) {
                    c.x += x;
                    c.y += y;
                    c.n += 1;
                }
        c.x /= c.n;
        c.y /= c.n;
        total += c.n;
        parts.emplace_back(c, std::move(m));
    }
    const double span = std::sqrt(total / double(parts.size()));
    std::stable_sort(parts.begin(), parts.end(), [&](const auto &a, const auto &b) {
        if (std::abs(a.first.y - b.first.y) > 0.35 * span)
            return a.first.y < b.first.y;
        return a.first.x < b.first.x;
    });
    out.clear();
    for (auto &p : parts)
        out.push_back(std::move(p.second));
    return out;
}

static std::optional<BubbleLayout> layoutBubbleFixed(const QString &text, const QString &path, const Mask &whole, const BubbleOptions &opt) {
    if (opt.anchor) {
        // фраза со своим местом в оригинале: в сдвоенном пузыре — только её половинка
        const std::vector<Mask> lobes = splitLobes(whole);
        if (lobes.size() > 1) {
            size_t best = 0;
            double bestD = 1e18;
            for (size_t i = 0; i < lobes.size(); ++i)
                for (int y = 0; y < lobes[i].h; ++y)
                    for (int x = 0; x < lobes[i].w; ++x)
                        if (lobes[i].at(x, y)) {
                            const double d = std::hypot(x - opt.anchor->x(), y - opt.anchor->y());
                            if (d < bestD) {
                                bestD = d;
                                best = i;
                            }
                        }
            return layoutOne(text, path, lobes[best], opt);
        }
    }
    return layoutOne(text, path, whole, opt);
}

static QList<BubblePart> layoutBubblePartsFixed(const QString &text, const QString &path, const Mask &whole, const BubbleOptions &opt) {
    QList<BubblePart> out;
    if (opt.vertical) { // столбик не делится между половинками пузыря
        if (auto one = layoutBubbleFixed(text, path, whole, opt))
            out << BubblePart{text, *one};
        return out;
    }
    // слова чистого текста и оформление каждого знака: куски для половинок собираем заново вместе с пометками
    const StyledText styled = decodeStyled(text, false);
    QStringList words;
    QList<QList<quint8>> wordStyle;
    QList<QList<qint16>> wordColor, wordFix;
    for (int i = 0; i < styled.text.size();) {
        if (styled.text[i].isSpace()) {
            ++i;
            continue;
        }
        int j = i;
        while (j < styled.text.size() && !styled.text[j].isSpace())
            ++j;
        words << styled.text.mid(i, j - i);
        wordStyle << styled.style.mid(i, j - i);
        wordColor << styled.color.mid(i, j - i);
        wordFix << styled.fix.mid(i, j - i);
        i = j;
    }
    auto chunk = [&](int from, int to) {
        QString t;
        QList<quint8> st;
        QList<qint16> col, fx;
        for (int k = from; k < to; ++k) {
            if (k > from) {
                t += QLatin1Char(' ');
                st << quint8(wordStyle[k - 1].last() & wordStyle[k].first());
                col << (wordColor[k - 1].last() == wordColor[k].first() ? wordColor[k].first() : qint16(-1));
                fx << (wordFix[k - 1].last() == wordFix[k].first() ? wordFix[k].first() : qint16(-1));
            }
            t += words[k];
            st += wordStyle[k];
            col += wordColor[k];
            fx += wordFix[k];
        }
        return encodeStyled(t, st, col, fx);
    };
    auto single = [&]() {
        if (auto one = layoutOne(text, path, whole, opt))
            out.append({chunk(0, int(words.size())), *one});
        return out;
    };
    if (words.size() < 2 || opt.anchor)
        return single();
    const std::vector<Mask> lobes = splitLobes(whole);
    const int k = int(lobes.size());
    if (k < 2 || words.size() < k)
        return single();
    // вместимость половинок — по площади; буквы — без пробелов
    std::vector<double> area;
    double areaSum = 0;
    for (const Mask &m : lobes) {
        double a = 0;
        for (quint8 b : m.bits)
            a += b;
        area.push_back(a);
        areaSum += a;
    }
    std::vector<int> cum{0}; // букв в первых j словах
    for (const QString &w : words)
        cum.push_back(cum.back() + int(w.size()));
    const int total = cum.back();
    // места разреза между половинкой i и i+1: около доли по вместимости, плюс ближайшие конец предложения и запятая
    std::vector<std::vector<int>> cuts;
    double share = 0;
    for (int i = 0; i + 1 < k; ++i) {
        share += area[size_t(i)] / areaSum;
        const double want = share * total;
        int near = 1;
        for (int j = 1; j < words.size(); ++j)
            if (std::abs(cum[size_t(j)] - want) < std::abs(cum[size_t(near)] - want))
                near = j;
        std::vector<int> c{near, near - 1, near + 1};
        for (const QString &marks : {QStringLiteral(".!?…"), QStringLiteral(",:;—")}) {
            int bestJ = -1;
            for (int j = 1; j < words.size(); ++j)
                if (marks.contains(words[j - 1].back()) && std::abs(cum[size_t(j)] - want) <= 0.4 * total
                    && (bestJ < 0 || std::abs(cum[size_t(j)] - want) < std::abs(cum[size_t(bestJ)] - want)))
                    bestJ = j;
            if (bestJ > 0)
                c.push_back(bestJ);
        }
        std::vector<int> uniq;
        for (int j : c)
            if (j >= 1 && j < words.size() && std::find(uniq.begin(), uniq.end(), j) == uniq.end())
                uniq.push_back(j);
        cuts.push_back(uniq);
    }
    struct Try { std::vector<int> at; QList<BubblePart> parts; double score = -1e18; bool fits = false; };
    std::optional<Try> best;
    QHash<QString, std::optional<BubbleLayout>> memo; // одна и та же половинка с тем же куском считается один раз
    auto partLayout = [&](int lobe, int from, int to, int maxSize) {
        const QString key = QStringLiteral("%1|%2|%3|%4").arg(lobe).arg(from).arg(to).arg(maxSize);
        auto it = memo.find(key);
        if (it == memo.end()) {
            BubbleOptions o = opt;
            o.maxSize = maxSize;
            it = memo.insert(key, layoutOne(chunk(from, to), path, lobes[size_t(lobe)], o));
        }
        return it.value();
    };
    std::vector<int> pick(size_t(k) - 1, 0);
    while (true) {
        std::vector<int> at{0};
        bool ordered = true;
        for (int i = 0; i + 1 < k; ++i) {
            const int j = cuts[size_t(i)][size_t(pick[size_t(i)])];
            ordered = ordered && j > at.back();
            at.push_back(j);
        }
        at.push_back(int(words.size()));
        if (ordered) {
            int size = opt.maxSize;
            bool ok = true;
            for (int i = 0; i < k && ok; ++i) {
                const auto lay = partLayout(i, at[size_t(i)], at[size_t(i) + 1], opt.maxSize);
                ok = lay.has_value();
                if (ok)
                    size = qMin(size, lay->layout.font->size());
            }
            // одинаковый размер букв во всех половинках — по самой тесной; повторяем, пока размеры не сойдутся
            for (int round = 0; ok && round < 6; ++round) {
                int low = size;
                for (int i = 0; i < k && ok; ++i) {
                    const auto lay = partLayout(i, at[size_t(i)], at[size_t(i) + 1], size);
                    ok = lay.has_value();
                    if (ok)
                        low = qMin(low, lay->layout.font->size());
                }
                if (low == size)
                    break;
                size = low;
            }
            if (ok) {
                Try t;
                t.at = at;
                t.fits = true;
                double pen = 0;
                for (int i = 0; i < k && ok; ++i) {
                    const auto lay = partLayout(i, at[size_t(i)], at[size_t(i) + 1], size);
                    ok = lay.has_value() && lay->layout.font->size() == size;
                    if (!ok)
                        break;
                    t.fits = t.fits && lay->fits;
                    pen += lay->penalty;
                    t.parts.append({chunk(at[size_t(i)], at[size_t(i) + 1]), *lay});
                    if (i + 1 < k) {
                        const QString &last = words[at[size_t(i) + 1] - 1];
                        if (QStringLiteral(".!?…").contains(last.back()))
                            pen -= 0.25; // разрез по концу предложения — лучший
                        else if (QStringLiteral(",:;—").contains(last.back()))
                            pen -= 0.12;
                        else if (isFunctionWord(last))
                            pen += 0.15; // предлог или союз в конце половинки
                    }
                }
                if (ok) {
                    t.score = std::log(double(size)) - pen - (t.fits ? 0.0 : 1.0);
                    if (!best || t.score > best->score + 1e-12)
                        best = t;
                }
            }
        }
        // следующий набор разрезов
        int i = 0;
        for (; i + 1 < k; ++i) {
            if (++pick[size_t(i)] < int(cuts[size_t(i)].size()))
                break;
            pick[size_t(i)] = 0;
        }
        if (i + 1 >= k)
            break;
    }
    if (!best)
        return single();
    return best->parts;
}

// Буквы столбиком (BubbleOptions::vertical): одна буква — одна строка, по центру; между словами промежуток в половину
// высоты буквы (в старом Transbik промежутка не было и слова сливались). Размер — самый крупный, при котором столбик
// весь в свободном месте: в рамке — целиком в ней, в пузыре — с воздухом до края, как у обычных строк.
// Столбик стоит в самом просторном месте: по вертикали — посередине свободного участка в этом месте.
static constexpr double kColumnWordGap = 0.5; // промежуток между словами столбика, в высотах буквы
static std::optional<BubbleLayout> layoutColumnIn(const QString &marked, const QString &path, const Mask &free, const BubbleOptions &opt) {
    const StyledText styled = decodeStyled(marked, opt.boldAll);
    // буквы столбика и где начинается новое слово
    QList<int> at;          // номер знака в тексте
    QList<bool> wordStart;
    bool gap = false;
    for (int i = 0; i < styled.text.size(); ++i) {
        if (styled.text[i].isSpace()) {
            gap = !at.isEmpty();
            continue;
        }
        at << i;
        wordStart << gap;
        gap = false;
    }
    if (at.isEmpty() || free.empty())
        return std::nullopt;
    const int W = free.w, H = free.h;
    const std::vector<float> dt = edgeDistance(free);
    // самое просторное место: точка, дальше всех от края
    int bx = -1, by = -1;
    float best = -1;
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x)
            if (dt[size_t(y) * W + x] > best) {
                best = dt[size_t(y) * W + x];
                bx = x;
                by = y;
            }
    if (bx < 0 || best <= 0)
        return std::nullopt;
    const double ratio = capRatio(path);
    const double pitchK = qMax(1.1, opt.spacing);
    // Всё о столбике этого размера: строки (буквы), их ширина, верх каждой от верха столбика, высота столбика,
    // запас над первой буквой (Й, Ё) и под последней (Щ, Р)
    struct Col { int size = 0; double cap = 0; QStringList lines; QList<QList<BubbleLayout::Run>> runs; QList<double> tops, widths; double up = 0, down = 0, height = 0; };
    auto column = [&](int size) {
        Col c;
        c.size = size;
        const auto font = fontAt(path, size);
        if (!font)
            return c;
        c.cap = size * ratio;
        double top = 0;
        double prevBottom = 0;
        for (int k = 0; k < at.size(); ++k) {
            const int i = at[k];
            const QString ch = styled.text.mid(i, 1);
            BubbleLayout::Run r{ch, styled.style.value(i), styled.color.value(i, -1), styled.fix.value(i, -1)};
            const QRect b = font->bbox(ch); // от базовой линии: b.top() < 0 — выше
            const double over = qMax(0.0, -b.top() - c.cap), under = qMax(0.0, double(b.bottom() + 1));
            if (k > 0) {
                // обычный шаг; буквам с хвостами и значками — сколько нужно, чтобы не столкнуться (обводки сливаются)
                const double need = prevBottom + over + qMax(1.5, c.cap * 0.09) + opt.stroke;
                top += qMax(c.cap * pitchK + (wordStart[k] ? c.cap * kColumnWordGap : 0.0), c.cap + need);
            } else {
                c.up = over;
            }
            prevBottom = under;
            c.lines << ch;
            c.runs << QList<BubbleLayout::Run>{r};
            c.tops << top;
            c.widths << runWidthOf(r, path, size, c.cap, opt.letterAdj);
        }
        c.down = prevBottom;
        c.height = c.tops.last() + c.cap;
        return c;
    };
    // Помещается ли столбик с серединой (x, cy): каждая буква с обводкой и воздухом — внутри свободного места
    auto fits = [&](const Col &c, double cy, double air) {
        const double y0 = cy - c.height / 2.0;
        if (y0 - c.up - opt.stroke < -0.5 || y0 + c.height + c.down + opt.stroke > H - 0.5)
            return false;
        for (int k = 0; k < c.lines.size(); ++k) {
            const double half = c.widths[k] / 2.0 + opt.stroke + air;
            const int ry0 = int(std::floor(y0 + c.tops[k] - (k == 0 ? c.up : 0) - opt.stroke));
            const int ry1 = int(std::ceil(y0 + c.tops[k] + c.cap + (k + 1 == c.lines.size() ? c.down : 0) + opt.stroke));
            const int x0 = int(std::floor(bx - half)), x1 = int(std::ceil(bx + half));
            if (x0 < 0 || x1 >= W)
                return false;
            for (int y = qMax(0, ry0); y <= qMin(H - 1, ry1); ++y)
                for (int x = x0; x <= x1; x += qMax(1, (x1 - x0) / 8)) // края строки и середина
                    if (!free.at(x, y))
                        return false;
            for (int y = qMax(0, ry0); y <= qMin(H - 1, ry1); ++y)
                if (!free.at(x1, y))
                    return false;
        }
        return true;
    };
    // середина свободного участка по вертикали в этом месте
    int vy0 = by, vy1 = by;
    while (vy0 > 0 && free.at(bx, vy0 - 1))
        --vy0;
    while (vy1 + 1 < H && free.at(bx, vy1 + 1))
        ++vy1;
    const double cy = (vy0 + vy1) / 2.0;
    auto airOf = [&](const Col &c) { // воздух в долях ширины буквы, как у строк
        double sum = 0;
        for (double w : c.widths)
            sum += w;
        return opt.minAir * sum / qMax(1, int(c.widths.size()));
    };
    // самый крупный размер, при котором столбик помещается (поиск делением пополам; дальше — проверка соседних)
    int lo = 4, hi = qMax(5, qMin(opt.maxSize, int(H / (ratio * qMax(1, int(at.size())))) * 2 + 8));
    std::optional<Col> found;
    {
        const Col c = column(lo);
        if (!c.lines.isEmpty() && fits(c, cy, airOf(c)))
            found = c;
    }
    if (!found)
        return std::nullopt;
    while (hi - lo > 1) {
        const int mid = (lo + hi) / 2;
        const Col c = column(mid);
        if (!c.lines.isEmpty() && fits(c, cy, airOf(c))) {
            lo = mid;
            found = c;
        } else {
            hi = mid;
        }
    }
    const Col &c = *found;
    BubbleLayout out;
    out.layout.font = fontAt(path, c.size);
    out.layout.lines = c.lines;
    out.layout.cap = c.cap;
    out.layout.pitch = c.lines.size() > 1 ? c.tops.last() / (c.lines.size() - 1) : c.cap * pitchK;
    out.layout.shrink = 1.0;
    // центр блока строк: по ширине — ось столбика; по высоте — середина от верха первой до низа последней буквы
    out.layout.center = QPointF(bx, cy);
    out.tops = c.tops;
    out.runs = c.runs;
    out.letterAdj = opt.letterAdj;
    {
        double sum = 0;
        for (double w : c.widths)
            sum += w;
        out.letter = sum / qMax(1, int(c.widths.size())); // средняя ширина буквы столбика
    }
    out.air = airOf(c); // воздух, который столбик гарантированно держит до края (в рамке — 0)
    out.fits = true;
    out.align = 0;
    for (quint8 f : styled.style)
        if (f & kStyleBold)
            out.boldPath = styleSibling(path, true, false);
    return out;
}

static std::optional<BubbleLayout> layoutOne(const QString &text, const QString &path, const Mask &whole, const BubbleOptions &opt) {
    if (splitWs(decodeStyled(text).text).isEmpty() || whole.empty())
        return std::nullopt;
    // работаем только с прямоугольником вокруг пузыря: страница большая, пузырь маленький
    int x0 = whole.w, y0 = whole.h, x1 = -1, y1 = -1;
    for (int y = 0; y < whole.h; ++y)
        for (int x = 0; x < whole.w; ++x)
            if (whole.at(x, y)) {
                x0 = qMin(x0, x);
                x1 = qMax(x1, x);
                y0 = qMin(y0, y);
                y1 = qMax(y1, y);
            }
    if (x1 < 0)
        return std::nullopt;
    Mask m;
    m.w = x1 - x0 + 1;
    m.h = y1 - y0 + 1;
    m.bits.resize(size_t(m.w) * m.h);
    for (int y = 0; y < m.h; ++y)
        for (int x = 0; x < m.w; ++x)
            m.bits[size_t(y) * m.w + x] = whole.at(x + x0, y + y0);
    // Наклонный текст: поворачиваем пузырь «навстречу», раскладываем в нём строки как обычные горизонтальные,
    // а место блока потом возвращаем на страницу. Так строки идут вдоль наклона и не вылезают за край.
    const bool tilted = std::abs(opt.angle) >= 0.05;
    const double rad = opt.angle * 3.14159265358979323846 / 180.0, co = std::cos(rad), si = std::sin(rad);
    const double mx = (m.w - 1) / 2.0, my = (m.h - 1) / 2.0; // центр прямоугольника пузыря
    double tx = 0, ty = 0;                                    // центр повёрнутой картинки
    if (tilted) {
        const int side = int(std::ceil(std::hypot(m.w, m.h))) + 2;
        Mask t;
        t.w = t.h = side;
        t.bits.assign(size_t(side) * side, 0);
        tx = ty = (side - 1) / 2.0;
        for (int v = 0; v < side; ++v)
            for (int u = 0; u < side; ++u) {
                // точка (u, v) системы текста → точка пузыря на странице
                const double du = u - tx, dv = v - ty;
                const int px = int(std::lround(mx + du * co + dv * si)), py = int(std::lround(my - du * si + dv * co));
                if (px >= 0 && py >= 0 && px < m.w && py < m.h)
                    t.bits[size_t(v) * side + u] = m.bits[size_t(py) * m.w + px];
            }
        m = std::move(t);
    }
    auto back = [&](std::optional<BubbleLayout> &lay) {
        if (!lay)
            return;
        lay->angle = tilted ? opt.angle : 0.0;
        if (tilted) {
            const double du = lay->layout.center->x() - tx, dv = lay->layout.center->y() - ty;
            lay->layout.center = QPointF(mx + du * co + dv * si, my - du * si + dv * co);
        }
    };
    auto out = opt.vertical ? layoutColumnIn(text, path, m, opt) : layoutBubbleIn(text, path, m, opt);
    back(out);
    for (int grow = 0; !out && grow < 5; ++grow) {
        // совсем не помещается (фраза длинная, пузырь крошечный): кладём по прямоугольнику пузыря, с каждым кругом шире,
        // и помечаем, что текст не поместился, — программа покажет это человеку
        const int padX = m.w * grow / 2, padY = m.h * grow / 2;
        Mask box;
        box.w = m.w + 2 * padX;
        box.h = m.h + 2 * padY;
        box.bits.assign(size_t(box.w) * box.h, 1);
        BubbleOptions loose = opt;
        loose.minAir = 0.0;
        out = loose.vertical ? layoutColumnIn(text, path, box, loose) : layoutBubbleIn(text, path, box, loose);
        if (out) {
            out->layout.center = *out->layout.center - QPointF(padX, padY);
            out->fits = false;
            back(out);
        }
    }
    if (out)
        out->layout.center = *out->layout.center + QPointF(x0, y0);
    return out;
}

static std::optional<BubbleLayout> layoutBubbleIn(const QString &marked, const QString &path, const Mask &bubble, const BubbleOptions &opt) {
    const StyledText styled = decodeStyled(marked, opt.boldAll);
    const QString text = styled.text;
    bool anyBold = false;
    for (quint8 f : styled.style)
        anyBold = anyBold || (f & kStyleBold);
    // жирные куски — жирным файлом той же семьи; нет такого файла — буквы утолщаются на месте
    const QString boldPath = anyBold ? styleSibling(path, true, false) : QString();
    // знака «~» в шрифте нет — рисуем его линией-волной (кусок со своей шириной)
    const auto probe = fontAt(path, 48);
    const bool wave = text.contains(QLatin1Char('~')) && (opt.waveAlways || !(probe && probe->draws(U'~')));
    bool anyStyle = false, anyUnder = false;
    for (int i = 0; i < styled.style.size(); ++i) {
        anyStyle = anyStyle || styled.style[i] || styled.color[i] >= 0 || (styled.fix[i] >= 0 && styled.fix[i] < opt.letterAdj.size());
        anyUnder = anyUnder || (styled.style[i] & kStyleUnder);
    }
    const bool styledRuns = anyStyle || wave;
    const int W = bubble.w, H = bubble.h;
    const std::vector<float> dt = edgeDistance(bubble);
    float dmax = 0;
    for (float v : dt)
        dmax = qMax(dmax, v);
    if (dmax < 3)
        return std::nullopt;
    // Тело пузыря без хвостика: «ядро» — точки далеко от края; тело — всё, что рядом с ядром
    const float core = 0.45f * dmax;
    Mask coreMask;
    coreMask.w = W;
    coreMask.h = H;
    coreMask.bits.resize(size_t(W) * H);
    for (size_t k = 0; k < dt.size(); ++k)
        coreMask.bits[k] = dt[k] < core; // «свободно» там, где НЕ ядро: расстояние до ядра
    const std::vector<float> toCore = edgeDistance(coreMask);
    std::vector<quint8> body(size_t(W) * H);
    double sx = 0, sy = 0;
    qint64 cnt = 0;
    int bodyTop = H, bodyBot = -1;
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            const size_t k = size_t(y) * W + x;
            // точка ядра: toCore = 0; рядом с ядром: ближе, чем радиус ядра
            body[k] = bubble.at(x, y) && (dt[k] >= core || toCore[k] <= core + 1.0f);
            if (body[k]) {
                sx += x;
                sy += y;
                ++cnt;
                bodyTop = qMin(bodyTop, y);
                bodyBot = qMax(bodyBot, y);
            }
        }
    if (cnt < 50)
        return std::nullopt;
    const double bodyCx = sx / double(cnt), bodyCy = sy / double(cnt);
    // самое просторное место тела (для сдвоенных и кривых пузырей середина тела может попасть в перемычку)
    double roomX = bodyCx, roomY = bodyCy;
    {
        float best = -1;
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x)
                if (dt[size_t(y) * W + x] > best) {
                    best = dt[size_t(y) * W + x];
                    roomX = x;
                    roomY = y;
                }
    }
    double cx = bodyCx, cy0 = bodyCy;
    int icx = int(std::lround(cx));
    const double ratio = capRatio(path);
    QString letters;
    for (QChar c : text)
        if (!c.isSpace())
            letters += c;

    const QList<Piece> piecesPlain = makePieces(text, false), piecesHyph = makePieces(text, true, nullptr, true);
    // где каждый кусок стоит в чистом тексте (чтобы знать оформление его знаков)
    auto startsOf = [&](const QList<Piece> &ps) {
        std::vector<int> at;
        int cur = 0;
        for (const Piece &pc : ps) {
            while (cur < text.size() && text[cur].isSpace())
                ++cur;
            at.push_back(cur);
            cur += int(pc.text.size());
        }
        return at;
    };
    const std::vector<int> startPlain = startsOf(piecesPlain), startHyph = startsOf(piecesHyph);
    // строка из кусков [a, b) по кускам одного оформления
    auto runsOf = [&](bool hyph, int a, int b) {
        const QList<Piece> &ps = hyph ? piecesHyph : piecesPlain;
        const std::vector<int> &st = hyph ? startHyph : startPlain;
        QList<BubbleLayout::Run> runs;
        auto put = [&](QChar c, quint8 f, qint16 col, qint16 fx) {
            if (wave && c == QLatin1Char('~'))
                f = kStyleWave;
            if (runs.isEmpty() || runs.last().style != f || runs.last().color != col || runs.last().fix != fx)
                runs.append({QString(), f, col, fx});
            runs.last().text += c;
        };
        auto fixAt = [&](int i) { return i >= 0 && i < styled.fix.size() && styled.fix[i] < opt.letterAdj.size() ? styled.fix[i] : qint16(-1); };
        auto styleAt = [&](int i) { return i >= 0 && i < styled.style.size() ? styled.style[i] : quint8(0); };
        auto colorAt = [&](int i) { return i >= 0 && i < styled.color.size() ? styled.color[i] : qint16(-1); };
        for (int k = a; k < b; ++k) {
            if (ps[k].space && k > a) {
                // пробел оформлен так, как оба его соседа (подчёркивание идёт под пробелом, только если подчёркнуты оба слова)
                const int next = st[size_t(k)], prev = st[size_t(k) - 1] + int(ps[k - 1].text.size()) - 1;
                put(QLatin1Char(' '), styleAt(next) & styleAt(prev), colorAt(next) == colorAt(prev) ? colorAt(next) : qint16(-1),
                    fixAt(next) == fixAt(prev) ? fixAt(next) : qint16(-1));
            }
            for (int i = 0; i < ps[k].text.size(); ++i)
                put(ps[k].text[i], styleAt(st[size_t(k)] + i), colorAt(st[size_t(k)] + i), fixAt(st[size_t(k)] + i));
        }
        if (ps[b - 1].soft) {
            const int lastAt = st[size_t(b) - 1] + int(ps[b - 1].text.size()) - 1;
            put(QLatin1Char('-'), styleAt(lastAt), colorAt(lastAt), fixAt(lastAt));
        }
        return runs;
    };
    std::unordered_map<int, std::vector<double>> lengthMemo;
    std::unordered_map<int, std::pair<double, double>> extents;
    QString extremeLetters;
    struct PieceWidths { std::vector<double> sum, joint, jsum, dash; };
    std::unordered_map<int, PieceWidths> pieceWidths;
    QString uniqueLetters;
    for (QChar c : letters)
        if (!uniqueLetters.contains(c) && !(wave && c == QLatin1Char('~')))
            uniqueLetters += c;
    double airK = opt.minAir;
    std::vector<float> reachR(size_t(W) * H), reachL(size_t(W) * H);
    struct Cand { int size = 0; bool hyph = false; Broken br; double cx = 0, cy = 0, pitch = 0, cap = 0, letter = 0, air = 0, score = -1e18;
                  std::vector<double> tops; /* верх каждой строки от верха блока */ double bh = 0; };
    // Запас под правку букв (крупнее, сдвинуты, повёрнуты): вверх и вниз от строки
    // (width — ширина куска: при повороте куска целиком его концы уходят вверх и вниз на половину ширины × синус угла)
    auto fixReach = [&](const LetterFix &lf, double cap, double width) {
        const double rad = 3.14159265358979323846 / 180.0;
        // поворот буквы выносит её углы вверх и вниз примерно на 0,6 высоты × синус; поворот куска — ещё и концы куска
        const double sway = cap * (lf.sizePercent / 100.0) * 0.6 * std::abs(std::sin((std::abs(lf.angle) + std::abs(lf.turn)) * rad))
                            + width / 2.0 * std::abs(std::sin(lf.turn * rad));
        return std::pair<double, double>(qMax(0.0, (lf.sizePercent / 100.0 - 1.0) * cap + lf.shiftPx + sway), qMax(0.0, -lf.shiftPx + sway));
    };
    // exactFix: запас под правку букв считается только для тех строк, где такие буквы есть (после разбиения на строки),
    // а не для всех строк сразу — так буквы выходят крупнее. Сначала ищем размер с общим запасом, потом уточняем.
    bool exactFix = false;
    // свой шаг для каждой пары соседних строк (в высотах буквы); пусто — обычный шаг везде
    std::vector<double> gapK;
    auto tryAt = [&](int size, int n, double cy, bool hyph, double pitchK) -> std::optional<Cand> {
        const auto font = fontAt(path, size);
        if (!font)
            return std::nullopt;
        const double cap = font->size() * ratio;
        // хвосты (Щ, Д, у) и значки над буквами (Й, Ё) этой фразы: место под них сверху и снизу блока
        auto ext = extents.find(size);
        if (ext == extents.end()) {
            // Мерить все буквы фразы на каждом размере — самая долгая часть раскладки. Поэтому один раз на крупном размере
            // находим буквы, которые выше и ниже всех (по три с каждой стороны — с запасом на подгонку под точки),
            // и на нужном размере меряем только их: результат тот же, работы в разы меньше
            if (extremeLetters.isEmpty()) {
                const auto bigFont = fontAt(path, 256);
                QList<std::pair<int, QChar>> tops, bottoms;
                for (QChar c : uniqueLetters) {
                    const QRect box = bigFont ? bigFont->bbox(QString(c)) : QRect();
                    tops.append({box.top(), c});
                    bottoms.append({-box.bottom(), c});
                }
                std::stable_sort(tops.begin(), tops.end(), [](const auto &x, const auto &y) { return x.first < y.first; });
                std::stable_sort(bottoms.begin(), bottoms.end(), [](const auto &x, const auto &y) { return x.first < y.first; });
                for (int k = 0; k < 3 && k < tops.size(); ++k) {
                    if (!extremeLetters.contains(tops[k].second))
                        extremeLetters += tops[k].second;
                    if (!extremeLetters.contains(bottoms[k].second))
                        extremeLetters += bottoms[k].second;
                }
                if (extremeLetters.isEmpty())
                    extremeLetters = QStringLiteral(" ");
            }
            const QRect box = font->bbox(extremeLetters);
            ext = extents.emplace(size, std::pair<double, double>(qMax(0.0, -box.top() - cap), qMax(0.0, double(box.bottom())))).first;
        }
        double fixOver = 0, fixUnder = 0;
        if (!exactFix)
            for (int fx = 0; fx < opt.letterAdj.size(); ++fx) {
                // самый длинный кусок с этой правкой (по словам): его ширина нужна для запаса на поворот куска
                double widest = 0;
                QString piece;
                for (int i = 0; i <= text.size(); ++i) {
                    if (i < text.size() && styled.fix[i] == fx && !text[i].isSpace()) {
                        piece += text[i];
                        continue;
                    }
                    if (!piece.isEmpty())
                        widest = qMax(widest, runWidthOf(BubbleLayout::Run{piece, 0, -1, qint16(fx)}, path, size, cap, opt.letterAdj));
                    piece.clear();
                }
                if (widest == 0)
                    continue;
                const auto reach = fixReach(opt.letterAdj[fx], cap, widest);
                fixOver = qMax(fixOver, reach.first);
                fixUnder = qMax(fixUnder, reach.second);
            }
        const double over = ext->second.first + fixOver, under = qMax(ext->second.second, anyUnder ? underGap(cap) + barThick(cap) : 0.0) + fixUnder;
        // Обводки соседних строк могут сливаться (как в оригиналах), но обводка строки не должна закрывать буквы
        // другой строки: между буквами строк — не меньше одной толщины обводки (решение Дмитрия 17 декабря)
        const double pitch = qMax(cap * pitchK, cap * 1.1 + opt.stroke);
        const double letter = font->length(letters) / qMax(1, int(letters.size())); // средняя ширина буквы этой фразы
        const double air = airK * letter + opt.stroke;
        // верх каждой строки: обычный шаг, а где паре строк нужно больше места (gapK) — больше
        std::vector<double> tops(size_t(n), 0.0);
        for (int i = 1; i < n; ++i) {
            const double k = int(gapK.size()) == n - 1 ? qMax(pitchK, gapK[size_t(i) - 1]) : pitchK;
            tops[size_t(i)] = tops[size_t(i) - 1] + qMax(cap * k, cap * 1.1 + opt.stroke);
        }
        const double bh = tops.back() + cap;
        const double top = cy - bh / 2.0;
        // ширина, доступная строке i, если она занимает по высоте от «верх − up» до «низ + down»; меньше нуля — не помещается
        auto bandWidth = [&](int i, double up, double down) -> double {
            // полоса строки с запасом на хвосты букв (у, р, щ) и на значки над буквами (й, ё)
            const int y0 = int(std::floor(top + tops[size_t(i)] - up)), y1 = int(std::ceil(top + tops[size_t(i)] + cap + down));
            if (y0 < 0 || y1 >= H)
                return -1;
            double half = 1e9;
            for (int y = y0; y <= y1; ++y) {
                // свободный участок строки точек вокруг оси блока, на расстоянии воздуха от края тела:
                // по заранее посчитанным «наименьшим расстояниям до края при движении от оси» — поиск делением пополам
                const float need = float(air);
                const float *right = &reachR[size_t(y) * size_t(W)], *left = &reachL[size_t(y) * size_t(W)];
                const int nr = W - icx, nl = icx + 1;
                if (right[0] < need)
                    return -1;
                const int kr = int(std::partition_point(right, right + nr, [need](float v) { return v >= need; }) - right) - 1;
                const int kl = int(std::partition_point(left, left + nl, [need](float v) { return v >= need; }) - left) - 1;
                half = qMin(half, qMin(cx - (icx - kl), double(icx + kr) - cx));
            }
            return half * 2 <= cap ? -1 : half * 2;
        };
        std::vector<double> widths;
        for (int i = 0; i < n; ++i) {
            const double w = bandWidth(i, over, under);
            if (w < 0)
                return std::nullopt;
            widths.push_back(w);
        }
        const QList<Piece> &ps = hyph ? piecesHyph : piecesPlain;
        // весь текст одной строкой заведомо не короче суммы строк: если не лезет в сумму ширин — дальше не считаем
        std::vector<double> &lengths = lengthMemo[size * 2 + int(hyph)];
        if (lengths.empty())
            lengths.assign((size_t(ps.size()) + 1) * (size_t(ps.size()) + 1), -1.0);
        double room = 0;
        for (double w : widths)
            room += w;
        if (font->length(letters) > room)
            return std::nullopt;
        // Ширина строки из кусков [a, b) без сборки самой строки: ширины кусков + поправки на стыках (пробел и сближение
        // пар букв на стыке) + дефис переноса в конце. Буквы меряются по одной с целыми поправками пар, поэтому сумма точна.
        PieceWidths &pw = pieceWidths[size * 2 + int(hyph)];
        if (!styledRuns && pw.sum.empty()) {
            const int m = int(ps.size());
            pw.sum.assign(size_t(m) + 1, 0.0);
            pw.joint.assign(size_t(m) + 1, 0.0);
            pw.dash.assign(size_t(m), 0.0);
            for (int k = 0; k < m; ++k) {
                const double w = font->length(ps[k].text);
                pw.sum[size_t(k) + 1] = pw.sum[size_t(k)] + w;
                if (k + 1 < m)
                    pw.joint[size_t(k) + 1] = font->length(ps[k].text + (ps[k + 1].space ? QStringLiteral(" ") : QString()) + ps[k + 1].text)
                                              - w - font->length(ps[k + 1].text);
                if (ps[k].soft)
                    pw.dash[size_t(k)] = font->length(ps[k].text + QLatin1Char('-')) - w;
            }
            // поправки стыков — тоже суммой с начала: jsum[k] — сумма поправок стыков до куска k включительно
            pw.jsum.assign(size_t(m) + 1, 0.0);
            for (int k = 1; k <= m; ++k)
                pw.jsum[size_t(k)] = pw.jsum[size_t(k) - 1] + pw.joint[size_t(k)];
        }
        const std::function<double(int, int)> measure = [&](int a, int b) {
            if (!styledRuns)
                // стыки внутри строки — между кусками a|a+1 … b−2|b−1: это joint[a+1] … joint[b−1]
                return pw.sum[size_t(b)] - pw.sum[size_t(a)] + (pw.jsum[size_t(b) - 1] - pw.jsum[size_t(a)]) + pw.dash[size_t(b) - 1];
            double w = 0;
            for (const BubbleLayout::Run &r : runsOf(hyph, a, b))
                w += runWidthOf(r, path, size, cap, opt.letterAdj);
            return w;
        };
        // в режиме exactFix ширины зависят от того, какие слова попали в строку, — запомненные ширины строк те же, годятся
        Broken br = breakLines(ps, measure, widths, lengths);
        if (!br.ok)
            return std::nullopt;
        if (exactFix) {
            // теперь строки известны: строкам с правкой букв нужно больше места по высоте — проверяем, что они всё ещё влезают
            for (int i = 0; i < n; ++i) {
                double up = 0, down = 0;
                for (const BubbleLayout::Run &r : runsOf(hyph, br.at[size_t(i)], br.at[size_t(i) + 1]))
                    if (r.fix >= 0) {
                        const auto reach = fixReach(opt.letterAdj[r.fix], cap, runWidthOf(r, path, size, cap, opt.letterAdj));
                        up = qMax(up, reach.first);
                        down = qMax(down, reach.second);
                    }
                if (up == 0 && down == 0)
                    continue;
                const double w = bandWidth(i, over + up, under + down);
                if (w < 0 || measure(br.at[size_t(i)], br.at[size_t(i) + 1]) > w)
                    return std::nullopt;
            }
        }
        Cand c;
        c.size = size;
        c.hyph = hyph;
        c.br = br;
        c.cx = cx;
        c.cy = cy;
        c.pitch = pitch;
        c.tops = tops;
        c.bh = bh;
        c.cap = cap;
        c.letter = letter;
        c.air = air;
        return c;
    };
    const double bodyH = bodyBot - bodyTop + 1;
    QList<double> cys;
    struct Prof { int x0 = 0; std::vector<int> top, bot; };
    QHash<QString, Prof> profMemo; // ссылки на значения QHash живут, пока в него не добавляют: берём указатели только в пределах одного вызова
    // Какой шаг строк нужен, чтобы буквы соседних строк не сталкивались: смотрим настоящие очертания строк
    // (нижний край верхней строки и верхний край нижней — по каждому столбцу точек)
    // (для каждой пары соседних строк — свой ответ)
    auto needPitch = [&](const Cand &c) -> std::vector<double> {
        const auto font = fontAt(path, c.size);
        const double gap = qMax(1.5, c.cap * 0.09) + opt.stroke; // обводки сливаются, буквы другой строки не закрываются
        std::vector<const Prof *> profs;
        for (int li = 0; li < c.br.lines.size(); ++li) {
            const QString &line = c.br.lines[li];
            // подчёркнутая строка занимает место и под базовой линией — на всю ширину подчёркнутых слов
            bool under = false;
            if (anyUnder && size_t(li) + 1 < c.br.at.size())
                for (const BubbleLayout::Run &r : runsOf(c.hyph, c.br.at[size_t(li)], c.br.at[size_t(li) + 1]))
                    under = under || (r.style & kStyleUnder);
            double fixUp = 0, fixDown = 0;
            if (!opt.letterAdj.isEmpty() && size_t(li) + 1 < c.br.at.size())
                for (const BubbleLayout::Run &r : runsOf(c.hyph, c.br.at[size_t(li)], c.br.at[size_t(li) + 1]))
                    if (r.fix >= 0) {
                        const auto reach = fixReach(opt.letterAdj[r.fix], c.cap, runWidthOf(r, path, c.size, c.cap, opt.letterAdj));
                        fixUp = qMax(fixUp, reach.first);
                        fixDown = qMax(fixDown, reach.second);
                    }
            const QString key = QString::number(c.size) + QLatin1Char(under ? 'u' : '|') + QString::number(int(fixUp * 4)) + QLatin1Char('^') + QString::number(int(fixDown * 4)) + line;
            auto known = profMemo.find(key);
            if (known != profMemo.end()) {
                profs.push_back(&known.value());
                continue;
            }
            // волну в очертаниях строки не учитываем: она ниже верха букв и выше базовой линии
            const FontFace::TextMask tm = font->mask(wave ? QString(line).replace(QLatin1Char('~'), QLatin1Char(' ')) : line, 0, QStringLiteral("ms"));
            Prof pr;
            pr.x0 = tm.offsetX;
            const int w = tm.image.width(), h = tm.image.height();
            pr.top.assign(size_t(w), INT_MAX);
            pr.bot.assign(size_t(w), INT_MIN);
            for (int y = 0; y < h; ++y) {
                const uchar *row = tm.image.constScanLine(y);
                for (int x = 0; x < w; ++x)
                    if (row[x] > 48) {
                        pr.top[size_t(x)] = qMin(pr.top[size_t(x)], y + tm.offsetY);
                        pr.bot[size_t(x)] = qMax(pr.bot[size_t(x)], y + tm.offsetY);
                    }
            }
            if (fixUp > 0 || fixDown > 0) {
                // увеличенные, приподнятые или опущенные буквы: строка занимает больше места вверх и вниз
                const int capPx = int(std::ceil(c.cap));
                for (size_t x = 0; x < pr.bot.size(); ++x)
                    if (pr.bot[x] != INT_MIN) {
                        pr.top[x] = qMin(pr.top[x], -capPx - int(std::ceil(fixUp)));
                        pr.bot[x] = qMax(pr.bot[x], int(std::ceil(fixDown)));
                    }
            }
            if (under) {
                const int low = int(std::ceil(underGap(c.cap) + barThick(c.cap)));
                for (size_t x = 0; x < pr.bot.size(); ++x) {
                    pr.bot[x] = qMax(pr.bot[x], low);
                    pr.top[x] = qMin(pr.top[x], low);
                }
            }
            profs.push_back(&profMemo.insert(key, std::move(pr)).value());
        }
        std::vector<double> needs;
        const int reach = qMax(1, int(std::ceil(gap))); // буквы не должны сближаться и наискосок
        for (size_t i = 0; i + 1 < profs.size(); ++i) {
            double need = 0;
            const Prof &a = *profs[i], &b = *profs[i + 1];
            for (int k = 0; k < int(a.bot.size()); ++k) {
                if (a.bot[size_t(k)] == INT_MIN)
                    continue;
                for (int dx = -reach; dx <= reach; ++dx) {
                    const int j = k + a.x0 - b.x0 + dx;
                    if (j < 0 || j >= int(b.top.size()) || b.top[size_t(j)] == INT_MAX)
                        continue;
                    need = qMax(need, double(a.bot[size_t(k)] - b.top[size_t(j)]) + 1 + gap);
                }
            }
            needs.push_back(need);
        }
        return needs;
    };
    // Самый крупный размер, при котором фраза ложится в n строк (деление пополам по размеру), пока без проверки столкновений строк
    // minSize — мельче этого вариант заведомо проиграет уже найденному, такие не ищем (это только ускорение)
    auto largest = [&](int n, bool hyph, int minSize) -> std::optional<Cand> {
        // n строк по высоте не поместятся, если буквы крупнее этого
        const int top = qMin(opt.maxSize, int(bodyH / (qMax(0.05, ratio) * (1.0 + (n - 1) * qMax(1.1, opt.spacing)))) + 2);
        if (minSize > top)
            return std::nullopt;
        std::optional<Cand> best;
        for (double cy : cys) {
            int lo = qMax(5, minSize), hi = top;
            if (best) { // сдвинутый блок интересен, только если он крупнее уже найденного
                lo = best->size + 1;
                if (!tryAt(lo, n, cy, hyph, opt.spacing))
                    continue;
            }
            std::optional<Cand> got;
            while (lo <= hi) {
                const int mid = (lo + hi) / 2;
                auto c = tryAt(mid, n, cy, hyph, opt.spacing);
                if (c) {
                    got = c;
                    lo = mid + 1;
                } else {
                    hi = mid - 1;
                }
            }
            // «влезает» не всегда строго убывает с размером (округление до точек): пробуем чуть крупнее найденного
            for (int up = 1; got && up <= 2; ++up) {
                if (got->size + up > top)
                    break;
                if (auto c = tryAt(got->size + up, n, cy, hyph, opt.spacing)) {
                    got = c;
                    up = 0;
                }
            }
            if (got && (!best || got->size > best->size))
                best = got;
        }
        if (best && !opt.letterAdj.isEmpty()) {
            // уточнение для правки букв: запас по высоте только у строк, где такие буквы есть
            exactFix = true;
            for (int s2 = best->size + 1; s2 <= top; ++s2) {
                auto c = tryAt(s2, n, best->cy, hyph, opt.spacing);
                if (!c)
                    break;
                best = c;
            }
            exactFix = false;
        }
        return best;
    };
    // Раздвигаем строки, если буквы сталкиваются; если из-за этого блок не влез — уменьшаем буквы
    auto settle = [&](std::optional<Cand> best, int n, bool hyph) -> std::optional<Cand> {
        std::vector<double> ks(size_t(qMax(0, n - 1)), 0.0); // шаг каждой пары строк; растёт, пока строки не перестанут сталкиваться
        for (int round = 0; best && round < 10; ++round) {
            std::vector<double> needs = needPitch(*best);
            // У обычных строк шаг общий — ровный ритм текста важнее пары точек; свой шаг — только у пар,
            // где в одной из строк есть буквы с правкой (крупнее, сдвинуты, повёрнуты)
            std::vector<char> special(needs.size(), 0);
            if (!opt.letterAdj.isEmpty())
                for (size_t li = 0; li + 1 < best->br.at.size(); ++li) {
                    bool has = false;
                    for (const BubbleLayout::Run &r : runsOf(hyph, best->br.at[li], best->br.at[li + 1]))
                        has = has || r.fix >= 0;
                    if (has) {
                        if (li < special.size())
                            special[li] = 1;
                        if (li > 0)
                            special[li - 1] = 1;
                    }
                }
            double common = 0;
            for (size_t i = 0; i < needs.size(); ++i)
                if (!special[i])
                    common = qMax(common, needs[i]);
            for (size_t i = 0; i < needs.size(); ++i)
                if (!special[i])
                    needs[i] = common;
            bool clash = false;
            for (size_t i = 0; i < needs.size() && i < ks.size(); ++i) {
                const double have = best->tops[i + 1] - best->tops[i];
                if (needs[i] > have + 1e-6) {
                    clash = true;
                    ks[i] = qMax(ks[i], needs[i] / best->cap + 1e-4);
                }
            }
            if (!clash)
                break;
            std::optional<Cand> got;
            exactFix = !opt.letterAdj.isEmpty();
            gapK = ks;
            for (int size = best->size; size >= 5 && !got; --size)
                got = tryAt(size, n, best->cy, hyph, opt.spacing);
            gapK.clear();
            exactFix = false;
            best = got;
        }
        return best;
    };
    // Оценка: размер важнее всего; изъяны разбиения «стоят» как уменьшение букв; при равенстве — ровнее заполнение.
    // Переносы по слогам: решиться на первый — дорого (нужны буквы крупнее примерно на треть), каждый следующий — дешевле.
    auto scoreOf = [&](const Cand &c, int n, int spot) {
        const int soft = c.br.soft;
        const double softCost = soft > 0 ? 0.28 + 0.07 * (soft - 1) : 0.0;
        return std::log(double(c.size)) - (c.br.penalty - 0.34 * soft + softCost) - 0.02 * c.br.slack / n
               - (spot ? 0.10 : 0.0); // уходить с середины тела — только ради заметно более крупных букв
    };
    std::optional<Cand> pick;
    const bool sameSpot = std::hypot(roomX - bodyCx, roomY - bodyCy) < 0.06 * std::sqrt(double(cnt));
    auto search = [&]() {
        pick.reset();
        for (int spot = 0; spot < (sameSpot ? 1 : 2); ++spot) {
            cx = spot ? roomX : bodyCx;
            cy0 = spot ? roomY : bodyCy;
            icx = qBound(0, int(std::lround(cx)), W - 1);
            lengthMemo.clear();
            for (int y = 0; y < H; ++y) {
                // reachR[y][k] — наименьшее расстояние до края на отрезке от оси до точки ось+k (вне тела — 0); reachL — влево
                float run = 1e9f;
                for (int k = 0; icx + k < W; ++k) {
                    const size_t at = size_t(y) * W + size_t(icx + k);
                    run = qMin(run, body[at] ? dt[at] : 0.0f);
                    reachR[size_t(y) * W + size_t(k)] = run;
                }
                run = 1e9f;
                for (int k = 0; icx - k >= 0; ++k) {
                    const size_t at = size_t(y) * W + size_t(icx - k);
                    run = qMin(run, body[at] ? dt[at] : 0.0f);
                    reachL[size_t(y) * W + size_t(k)] = run;
                }
            }
            cys = QList<double>{cy0, cy0 - 0.04 * bodyH, cy0 + 0.04 * bodyH};
            // перебор: число строк × без переносов и с ними. Вариант, который даже при лучшем раскладе не обгонит
            // уже найденный, не считаем: это только ускорение, выбор от него не меняется
            for (bool hyph : {false, true}) {
                const int maxLines = qMin(14, int((hyph ? piecesHyph : piecesPlain).size()));
                for (int n = 1; n <= maxLines; ++n) {
                    int minSize = 5;
                    if (pick) {
                        // лучшее, на что может рассчитывать вариант: бонус за каждый разрыв по концу предложения;
                        // с переносами интересны только разбиения, где перенос есть (без него — то же, что уже посчитано)
                        const double edge = 0.08 * (n - 1) - (hyph ? 0.28 : 0.0) - (spot ? 0.10 : 0.0);
                        minSize = qMax(5, int(std::ceil(std::exp(pick->score - edge) - 1e-6)));
                    }
                    std::optional<Cand> c = largest(n, hyph, minSize);
                    if (!c)
                        continue;
                    if (pick && scoreOf(*c, n, spot) <= pick->score + 1e-12)
                        continue;
                    c = settle(c, n, hyph);
                    if (!c)
                        continue;
                    c->score = scoreOf(*c, n, spot);
                    if (!pick || c->score > pick->score + 1e-12)
                        pick = c;
                }
            }
        }
    };
    // Воздух до края: как задано; если фраза совсем не помещается — уступаем воздух, но за край не выходим
    bool fits = true;
    for (double k : {opt.minAir, opt.minAir * 0.5, 0.12}) {
        airK = k;
        search();
        if (pick)
            break;
        fits = false;
        extents.clear();
    }
    if (!pick)
        return std::nullopt;
    BubbleLayout out;
    out.layout.font = fontAt(path, pick->size);
    out.layout.lines = pick->br.lines;
    out.layout.pitch = pick->pitch;
    out.tops = QList<double>(pick->tops.begin(), pick->tops.end());
    out.layout.cap = pick->cap;
    out.layout.shrink = 1.0;
    out.layout.center = QPointF(pick->cx, pick->cy);
    for (int k = 0; k + 1 < out.layout.lines.size(); ++k)
        out.layout.hyph += out.layout.lines[k].endsWith(QLatin1Char('-'));
    out.air = pick->air;
    out.letter = pick->letter;
    out.penalty = pick->br.penalty;
    out.fits = fits;
    out.boldPath = boldPath;
    out.letterAdj = opt.letterAdj;
    for (size_t i = 0; i + 1 < pick->br.at.size(); ++i)
        out.runs.append(runsOf(pick->hyph, pick->br.at[i], pick->br.at[i + 1]));
    return out;
}
static std::optional<BubbleLayout> layoutFrameFixed(const QString &text, const QString &path, QPointF center, QSizeF size, int align, const BubbleOptions &optIn) {
    const int w = qMax(1, int(std::floor(size.width()))), h = qMax(1, int(std::floor(size.height())));
    // рамка — прямоугольник «всё свободно»; воздуха до края нет: оригинальный текст сам занимал рамку целиком
    Mask box;
    box.w = w;
    box.h = h;
    box.bits.assign(size_t(w) * h, 1);
    BubbleOptions opt = optIn;
    opt.minAir = 0.0;
    const double angle = opt.angle;
    opt.angle = 0; // раскладываем в системе текста, наклон добавляем в конце
    opt.anchor.reset();
    auto lay = layoutOne(text, path, box, opt);
    if (!lay)
        return lay;
    // самая широкая строка — чтобы прижать блок к краю рамки при выравнивании влево или вправо
    double bw = 0;
    for (int i = 0; i < lay->layout.lines.size(); ++i) {
        double lw = 0;
        if (i < lay->runs.size())
            for (const BubbleLayout::Run &r : lay->runs[i])
                lw += runWidthOf(r, path, lay->layout.font->size(), lay->layout.cap, lay->letterAdj);
        else
            lw = lay->layout.font->length(lay->layout.lines[i]);
        bw = qMax(bw, lw);
    }
    double x = lay->layout.center->x(), y = lay->layout.center->y();
    // обводка букв тоже остаётся внутри рамки
    if (align < 0)
        x = bw / 2.0 + opt.stroke;
    else if (align > 0)
        x = w - bw / 2.0 - opt.stroke;
    lay->align = align < 0 ? -1 : align > 0 ? 1 : 0;
    // из системы рамки (её середина — center) на страницу, с наклоном против часовой стрелки
    const double dx = x - (w - 1) / 2.0, dy = y - (h - 1) / 2.0;
    const double rad = angle * 3.14159265358979323846 / 180.0, co = std::cos(rad), si = std::sin(rad);
    lay->layout.center = QPointF(center.x() + dx * co + dy * si, center.y() - dx * si + dy * co);
    lay->angle = std::abs(angle) >= 0.05 ? angle : 0.0;
    return lay;
}

// Обводка под мелкие буквы (BubbleOptions::strokeForSize): раскладываем с заданной обводкой; буквы вышли мельче
// оригинала — раскладываем заново с обводкой тоньше в той же доле (в целых точках, как она и рисуется). С тонкой
// обводкой буквы могут стать крупнее — тогда пробуем обводку под этот размер, и берём её, только если с ней
// буквы не мельче, чем ей положено: обводка никогда не толще своей доли и всегда совпадает с той, под которую разложено.
template <class R, class Run, class SizeOf, class Mark>
static R withThinStroke(const BubbleOptions &opt, Run run, SizeOf sizeOf, Mark mark) {
    R first = run(opt);
    const double ref = opt.strokeForSize, s = opt.stroke;
    const int size1 = sizeOf(first);
    if (ref <= 0 || s <= 0 || size1 <= 0 || size1 >= ref)
        return first;
    auto strokeFor = [&](int size) { return qMax(1.0, double(pyRound(s * qMin(1.0, size / ref)))); };
    BubbleOptions o = opt;
    o.stroke = strokeFor(size1);
    if (o.stroke >= s)
        return first;
    R second = run(o);
    const int size2 = sizeOf(second);
    if (size2 <= 0)
        return first;
    const double sk0 = o.stroke, sk1 = strokeFor(size2);
    if (sk1 > sk0) {
        o.stroke = sk1;
        R third = run(o);
        const int size3 = sizeOf(third);
        if (size3 > 0 && strokeFor(size3) >= sk1) {
            mark(third, sk1);
            return third;
        }
    }
    mark(second, sk0);
    return second;
}

std::optional<BubbleLayout> layoutFrame(const QString &text, const QString &path, QPointF center, QSizeF size, int align, const BubbleOptions &opt) {
    using R = std::optional<BubbleLayout>;
    return withThinStroke<R>(opt, [&](const BubbleOptions &o) { return layoutFrameFixed(text, path, center, size, align, o); },
                             [](const R &r) { return r ? r->layout.font->size() : 0; },
                             [](R &r, double sw) { r->strokeW = sw; });
}

std::optional<BubbleLayout> layoutBubble(const QString &text, const QString &path, const Mask &whole, const BubbleOptions &opt) {
    using R = std::optional<BubbleLayout>;
    return withThinStroke<R>(opt, [&](const BubbleOptions &o) { return layoutBubbleFixed(text, path, whole, o); },
                             [](const R &r) { return r ? r->layout.font->size() : 0; },
                             [](R &r, double sw) { r->strokeW = sw; });
}

QList<BubblePart> layoutBubbleParts(const QString &text, const QString &path, const Mask &whole, const BubbleOptions &opt) {
    using R = QList<BubblePart>;
    // у половинок пузыря обводка одна на всю фразу: по самым мелким буквам
    return withThinStroke<R>(opt, [&](const BubbleOptions &o) { return layoutBubblePartsFixed(text, path, whole, o); },
                             [](const R &r) {
                                 int m = 0;
                                 for (const BubblePart &p : r)
                                     m = m == 0 ? p.layout.layout.font->size() : qMin(m, p.layout.layout.font->size());
                                 return m;
                             },
                             [](R &r, double sw) {
                                 for (BubblePart &p : r)
                                     p.layout.strokeW = sw;
                             });
}

Rendered renderBubble(const BubbleLayout &bl, const QString &path, const Style &st, QPoint origin) {
    Rendered out;
    const Layout &lay = bl.layout;
    if (!lay.font || lay.lines.isEmpty() || !lay.center)
        return out;
    const int size = lay.font->size();
    const std::shared_ptr<FontFace> font = lay.font;
    const double cap = lay.cap, pitch = lay.pitch;
    const int sw = st.stroke.isEmpty() ? 0 : qMax(1, pyRound(bl.strokeW >= 0 ? bl.strokeW : st.strokeW));
    const int thick = fauxThick(cap); // утолщение, когда жирного файла нет
    // толщина волны, подчёркивания и зачёркивания — как у дефиса этого шрифта (если дефис в шрифте есть), иначе доля высоты буквы
    double lineThick = cap * 0.15;
    if (font->draws(U'-')) {
        const QRect dash = font->bbox(QStringLiteral("-"));
        if (dash.height() >= 1 && dash.height() < cap * 0.4)
            lineThick = dash.height();
    }
    lineThick = qMax(1.5, lineThick);
    const double waveThick = lineThick;
    QList<QList<BubbleLayout::Run>> rows = bl.runs;
    if (rows.size() != lay.lines.size()) {
        rows.clear();
        for (const QString &l : lay.lines)
            rows.append({BubbleLayout::Run{l, 0, -1}});
    }
    bool anyFaux = false;
    auto runWidth = [&](const BubbleLayout::Run &r) { return runWidthOf(r, path, size, cap, bl.letterAdj); };
    std::vector<double> widths;
    double bw = 1;
    for (const auto &row : std::as_const(rows)) {
        double w = 0;
        for (const auto &r : row) {
            w += runWidth(r);
            anyFaux = anyFaux || pickFace(path, r.style).fauxBold;
        }
        widths.push_back(w);
        bw = qMax(bw, w);
    }
    // верх каждой строки от верха блока: свой у каждой, если раскладка его дала, иначе обычный шаг
    QList<double> tops = bl.tops;
    if (tops.size() != rows.size()) {
        tops.clear();
        for (int i = 0; i < rows.size(); ++i)
            tops << i * pitch;
    }
    const double bh = tops.last() + cap;
    // куски с правкой букв могут торчать из своей строки (крупнее, сдвинуты, повёрнуты): слою нужен запас, чтобы их не обрезало
    double fixReach = 0;
    for (const auto &row : std::as_const(rows))
        for (const auto &r : row)
            if (r.fix >= 0 && r.fix < bl.letterAdj.size()) {
                const LetterFix &lf = bl.letterAdj[r.fix];
                fixReach = qMax(fixReach, runWidth(r) / 2.0 + cap * lf.sizePercent / 100.0 + std::abs(lf.shiftPx));
            }
    const int pad = sw + (anyFaux ? thick : 0) + int(size * 0.6) + 6 + int(std::ceil(fixReach));
    const bool tilted = std::abs(bl.angle) >= 0.05;
    const double rad = bl.angle * 3.14159265358979323846 / 180.0, co = std::cos(rad), si = std::sin(rad);
    // слой стоит на целых точках страницы, дробная часть места уходит в положение букв внутри слоя;
    // у наклонного текста слой — квадрат вокруг центра блока, куда блок помещается при любом угле
    const double halfW = tilted ? std::hypot(bw, bh) / 2.0 : bw / 2.0, halfH = tilted ? halfW : bh / 2.0;
    const double pageLeft = origin.x() + lay.center->x() - halfW - pad, pageTop = origin.y() + lay.center->y() - halfH - pad;
    out.left = int(std::floor(pageLeft));
    out.top = int(std::floor(pageTop));
    const double cxL = origin.x() + lay.center->x() - out.left, cyL = origin.y() + lay.center->y() - out.top; // центр блока внутри слоя
    QImage layer(int(std::ceil(2 * halfW)) + 2 * pad + 2, int(std::ceil(2 * halfH)) + 2 * pad + 2, QImage::Format_RGBA8888);
    layer.fill(Qt::transparent);
    // точка системы текста (от центра блока) → точка слоя
    auto toLayer = [&](double x, double y) { return tilted ? QPointF(cxL + x * co + y * si, cyL - x * si + y * co) : QPointF(cxL + x, cyL + y); };
    // прямая черта вдоль строки (подчёркивание, зачёркивание): у ровного текста — по целым точкам, резкая; у наклонного — сглаженная
    QImage *target = &layer; // куда рисует проход: слой фразы или отдельный слой букв для перехода цвета
    auto bar = [&](double x0, double x1, double yMid, double t, const QColor &color) {
        QPainter p(target);
        if (!tilted) {
            const int h = qMax(1, int(std::lround(t)));
            const int top = int(std::lround(cyL + yMid - h / 2.0));
            p.fillRect(QRectF(cxL + x0, top, x1 - x0, h), color);
        } else {
            p.setRenderHint(QPainter::Antialiasing, true);
            p.setPen(QPen(color, t, Qt::SolidLine, Qt::FlatCap));
            p.drawLine(toLayer(x0, yMid), toLayer(x1, yMid));
        }
    };
    QList<QColor> gradient;
    for (const QString &c : st.lineGradient)
        if (QColor(c).isValid())
            gradient << QColor(c);
    if (gradient.size() < 2)
        gradient.clear();
    // only: 0 — все куски, 1 — только куски без своего цвета, 2 — только со своим цветом
    auto pass = [&](bool strokePass, int only = 0) {
        const int stroke = strokePass ? sw : 0;
        QImage &layer = *target;
        for (int i = 0; i < rows.size(); ++i) {
            // от центра блока, в системе текста: по центру, либо прижато к левому или правому краю блока
            double x = bl.align < 0 ? -bw / 2.0 : bl.align > 0 ? bw / 2.0 - widths[size_t(i)] : -widths[size_t(i)] / 2.0;
            const double y = -bh / 2.0 + tops[i] + cap;          // базовая линия строки
            for (const auto &r : rows[i]) {
                const double w = runWidth(r);
                // свой цвет слова — только у заливки; обводка у всей фразы одна
                QColor color(strokePass ? st.stroke : st.fill);
                const bool own = !strokePass && r.color >= 0 && r.color < st.wordColors.size() && QColor(st.wordColors[r.color]).isValid();
                if (own)
                    color = QColor(st.wordColors[r.color]);
                if ((only == 1 && own) || (only == 2 && !own)) {
                    x += w;
                    continue;
                }
                if (only == 1)
                    color = Qt::white; // буквы для перехода цвета: важна только их прозрачность
                if (r.style & kStyleWave) {
                    // волна: плавная линия со сглаженными краями; поворачивается вместе с текстом
                    const int n = int(r.text.size());
                    const double x0 = x + cap * 0.15, x1 = x + w - cap * 0.05, mid = y - cap * 0.45, amp = cap * 0.16;
                    QPolygonF pts;
                    const int steps = 24 * n;
                    for (int t = 0; t <= steps; ++t)
                        pts << toLayer(x0 + (x1 - x0) * t / steps, mid - amp * std::sin(2 * 3.14159265358979323846 * n * t / steps));
                    QPainter p(&layer);
                    p.setRenderHint(QPainter::Antialiasing, true);
                    p.setPen(QPen(color, waveThick + 2.0 * stroke, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                    p.drawPolyline(pts);
                } else if (r.fix >= 0 && r.fix < bl.letterAdj.size()) {
                    // правка букв: свой размер (от базовой линии), смещение базовой линии, поворот всего куска вокруг его середины
                    // и каждой буквы вокруг своей середины
                    const LetterFix &lf = bl.letterAdj[r.fix];
                    const int fsize = fixedSize(size, &lf);
                    const double fcap = cap * fsize / qMax(1, size);
                    const FacePick pick = pickFace(path, r.style);
                    const auto face = fontAt(pick.path, fsize);
                    const int fthick = fauxThick(fcap);
                    const double by = y - lf.shiftPx;                      // базовая линия куска
                    const QPointF pieceMid(x + w / 2.0, by - fcap / 2.0);
                    auto spin = [](QPointF p, QPointF c, double deg) {     // поворот точки вокруг центра против часовой стрелки (ось y вниз)
                        const double a = deg * 3.14159265358979323846 / 180.0, dx = p.x() - c.x(), dy = p.y() - c.y();
                        return QPointF(c.x() + dx * std::cos(a) + dy * std::sin(a), c.y() - dx * std::sin(a) + dy * std::cos(a));
                    };
                    for (int k = 0; face && k < r.text.size(); ++k) {
                        if (r.text[k].isSpace())
                            continue;
                        // место буквы — как в обычной строке (с учётом сближения пар букв)
                        const double lx = x + (pick.fauxBold ? fthick : 0) + face->length(r.text.left(k));
                        const double adv = face->length(r.text.left(k + 1)) - face->length(r.text.left(k));
                        const QPointF letterMid(lx + adv / 2.0, by - fcap / 2.0);
                        QPointF at = spin(QPointF(lx, by), letterMid, lf.angle);
                        at = spin(at, pieceMid, lf.turn);
                        const double total = (tilted ? bl.angle : 0.0) + lf.angle + lf.turn;
                        drawText(layer, toLayer(at.x(), at.y()), QString(r.text[k]), *face, color, QStringLiteral("ls"),
                                 stroke + (pick.fauxBold ? fthick : 0), total, pick.fauxItalic ? kShear : 0.0, st.smoothing);
                    }
                } else {
                    const FacePick pick = pickFace(path, r.style);
                    const auto face = fontAt(pick.path, size);
                    if (face && !r.text.trimmed().isEmpty())
                        drawText(layer, toLayer(x + (pick.fauxBold ? thick : 0), y), r.text, *face, color, QStringLiteral("ls"),
                                 stroke + (pick.fauxBold ? thick : 0), tilted ? bl.angle : 0.0, pick.fauxItalic ? kShear : 0.0, st.smoothing);
                    if (r.style & kStyleUnder)
                        bar(x - stroke, x + w + stroke, y + underGap(cap) + barThick(cap) / 2.0, barThick(cap) + 2.0 * stroke, color);
                    if (r.style & kStyleStrike)
                        bar(x - stroke, x + w + stroke, y - cap * 0.42, barThick(cap) + 2.0 * stroke, color);
                }
                x += w;
            }
        }
    };
    // сначала обводка всех строк, потом заливка всех строк — иначе обводка следующей строки закрасит буквы предыдущей
    if (sw > 0)
        pass(true);
    if (gradient.isEmpty()) {
        pass(false);
    } else {
        // буквы отдельно, белым; потом каждая точка красится по месту в строке (или в блоке) и кладётся поверх обводки
        QImage letters(layer.size(), QImage::Format_RGBA8888);
        letters.fill(Qt::transparent);
        target = &letters;
        pass(false, 1);
        target = &layer;
        // границы строк: посередине между низом одной строки и верхом следующей
        std::vector<double> lineTop, cut;
        for (int i = 0; i < rows.size(); ++i) {
            lineTop.push_back(-bh / 2.0 + tops[i]);
            if (i > 0)
                cut.push_back((-bh / 2.0 + tops[i - 1] + cap + -bh / 2.0 + tops[i]) / 2.0);
        }
        const int n = int(gradient.size());
        for (int Y = 0; Y < letters.height(); ++Y) {
            const uchar *src = letters.constScanLine(Y);
            uchar *dst = layer.scanLine(Y);
            for (int X = 0; X < letters.width(); ++X) {
                const int a = src[X * 4 + 3];
                if (!a)
                    continue;
                // точка слоя → система текста (от центра блока)
                const double dx = X + 0.5 - cxL, dy = Y + 0.5 - cyL;
                const double u = tilted ? dx * co - dy * si : dx, v = tilted ? dx * si + dy * co : dy;
                double t;
                if (st.lineGradientAcross) {
                    t = (u + bw / 2.0) / bw;
                } else {
                    const size_t line = size_t(std::upper_bound(cut.begin(), cut.end(), v) - cut.begin());
                    t = (v - lineTop[line]) / qMax(1.0, cap);
                }
                t = qBound(0.0, t, 1.0) * (n - 1);
                const int k = qMin(int(t), n - 2);
                const double f = t - k;
                const QColor &c0 = gradient[k], &c1 = gradient[k + 1];
                const double rgb[3] = {c0.red() * (1 - f) + c1.red() * f, c0.green() * (1 - f) + c1.green() * f, c0.blue() * (1 - f) + c1.blue() * f};
                // поверх обводки: обычное наложение (без умножения на прозрачность)
                uchar *d = dst + X * 4;
                const double sa = a / 255.0, da = d[3] / 255.0, oa = sa + da * (1 - sa);
                for (int ch = 0; ch < 3; ++ch)
                    d[ch] = uchar(qBound(0L, std::lround((rgb[ch] * sa + d[ch] * da * (1 - sa)) / oa), 255L));
                d[3] = uchar(qBound(0L, std::lround(oa * 255.0), 255L));
            }
        }
        pass(false, 2);
    }
    out.layer = layer;
    out.size = size;
    out.shrink = 1.0;
    out.lines = lay.lines;
    out.strokeW = sw;
    return out;
}
}
