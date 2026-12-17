#include "Translation.h"
#include <QRegularExpression>
#include <algorithm>

namespace Translation {

QString defaultPrompt() {
    // Дословно PROMPT_HEAD старого Transbik (core/project.py)
    return QStringLiteral(
        "Ты переводишь комикс с английского на русский. Я приложил страницы комикса: на каждой фразе стоит красная рамка с номером. "
        "Ниже — распознанный текст с теми же номерами.\n"
        "\n"
        "Как переводить:\n"
        "1. Смотри на картинки: кто говорит, кому, какого пола персонажи, какая эмоция и что происходит в сцене. "
        "От этого зависят род глаголов, «ты» или «вы» и тон.\n"
        "2. Пиши живым разговорным русским, как в хорошем переводе комиксов, а не дословно.\n"
        "3. Перевод должен быть примерно той же длины, что и оригинал: он должен поместиться на то же место.\n"
        "4. Строки с пометкой [ЗВУК] — звуковые эффекты. Дай короткий русский звук (например BOOM → БУМ).\n"
        "5. Имена и прозвища пиши одинаково во всех фразах.\n"
        "6. Текст распознан автоматически и может содержать ошибки — если видишь ошибку, верь картинке.\n"
        "7. Если под номером не реплика и не звук, а надпись, которая является частью рисунка (на одежде, этикетке, вывеске), "
        "или мусор распознавания — напиши после номера слово ПРОПУСК.\n"
        "\n"
        "Формат ответа — строго список «номер. перевод», по одной строке на каждый номер, без пропусков, без объединения фраз, "
        "без пояснений и без оригинала.\n"
        "ВАЖНО: весь ответ помести в один блок кода (между строками ```), чтобы номера не превратились в маркеры списка "
        "и не сбились при копировании.");
}

bool needs(const Project::Phrase &p, bool sfxTranslate) {
    if (p.kind == QLatin1String("skip"))
        return false;
    if (p.kind == QLatin1String("sfx"))
        return sfxTranslate;
    return true;
}

QString plural(int n, const QString &one, const QString &few, const QString &many) {
    const int m10 = qAbs(n) % 10, m100 = qAbs(n) % 100;
    if (m10 == 1 && m100 != 11)
        return one;
    if (m10 >= 2 && m10 <= 4 && (m100 < 12 || m100 > 14))
        return few;
    return many;
}

QString ranges(QList<int> nums) {
    std::sort(nums.begin(), nums.end());
    nums.erase(std::unique(nums.begin(), nums.end()), nums.end());
    QStringList out;
    for (int i = 0; i < nums.size();) {
        int j = i;
        while (j + 1 < nums.size() && nums[j + 1] == nums[j] + 1)
            ++j;
        out << (i == j ? QString::number(nums[i]) : QStringLiteral("%1–%2").arg(nums[i]).arg(nums[j]));
        i = j + 1;
    }
    return out.join(QStringLiteral(", "));
}

QList<QList<int>> parts(const QList<Page> &pages, int perPart, bool sfxTranslate) {
    const int per = std::max(1, perPart);
    QList<int> idx;
    for (int i = 0; i < pages.size(); ++i)
        if (std::any_of(pages[i].phrases.begin(), pages[i].phrases.end(), [&](const Project::Phrase &p) { return needs(p, sfxTranslate); }))
            idx << i;
    QList<QList<int>> out;
    for (int i = 0; i < idx.size(); i += per)
        out << idx.mid(i, per);
    return out;
}

Copy copyText(const QList<Page> &pages, const QList<int> &part, bool onlyMissing, bool sfxTranslate, const QString &prompt) {
    auto want = [&](const Project::Phrase &p) { return needs(p, sfxTranslate) && (!onlyMissing || !translated(p)); };
    Copy c;
    for (int i : part)
        if (i >= 0 && i < pages.size())
            for (const Project::Phrase &p : pages[i].phrases)
                if (want(p))
                    c.numbers << p.n;
    if (c.numbers.isEmpty())
        return c;
    QString head = (prompt.trimmed().isEmpty() ? defaultPrompt() : prompt).trimmed();
    head += QStringLiteral("\n\nВ этом сообщении %1 фраз с номерами: %2. В ответе должны быть ровно эти номера, все до одного: "
                           "не начинай нумерацию заново с 1, не меняй номера и не пропускай фразы, даже если номер идёт не по порядку.")
                .arg(c.numbers.size())
                .arg(ranges(c.numbers));
    QStringList lines{head, QString()};
    for (int i : part) {
        if (i < 0 || i >= pages.size())
            continue;
        const Page &pg = pages[i];
        if (!std::any_of(pg.phrases.begin(), pg.phrases.end(), want))
            continue;
        c.pages << pg.number;
        lines << QStringLiteral("=== Страница %1 (картинка %2) ===").arg(pg.number).arg(pg.image);
        for (const Project::Phrase &p : pg.phrases) {
            if (!want(p))
                continue;
            // текст оригинала — одной строкой: перевод привязан к номеру в начале строки
            const QString en = QString(p.en).replace(QRegularExpression(QStringLiteral("\\s+")), QStringLiteral(" ")).trimmed();
            lines << QStringLiteral("%1. %2%3").arg(p.n).arg(p.kind == QLatin1String("sfx") ? QStringLiteral("[ЗВУК] ") : QString(), en);
            ++c.count;
        }
        lines << QString();
    }
    c.text = lines.join(QLatin1Char('\n'));
    return c;
}

// Python str.strip("*"): звёздочки с обоих концов
static QString stripStars(QString s) {
    int a = 0, b = int(s.size());
    while (a < b && s[a] == QLatin1Char('*'))
        ++a;
    while (b > a && s[b - 1] == QLatin1Char('*'))
        --b;
    return s.mid(a, b - a);
}

static QString tidy(const QString &s) { return stripStars(s.trimmed()).trimmed(); }

QMap<int, QString> parseAnswer(const QString &text, QList<int> expected) {
    std::sort(expected.begin(), expected.end());
    auto next = [&](int n) {
        const auto it = std::upper_bound(expected.begin(), expected.end(), n);
        return it != expected.end() ? *it : n + 1;
    };
    static const QRegularExpression numbered(QStringLiteral("^\\**(\\d{1,5})\\**\\s*[.):]\\s*(.*)$"));
    static const QRegularExpression bullet(QStringLiteral("^[*•·▪◦\\x{25cf}\\-–—]\\s*(.*)$"));
    QMap<int, QString> got;
    int cur = -1;              // номер последнего пункта
    bool emptyOpen = false;    // последний пункт пустой и ещё не «съел» вложенный пустой пункт
    QString t = text;
    t.remove(QLatin1Char('\r'));
    for (const QString &raw : t.split(QLatin1Char('\n'))) {
        const QString line = raw.trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1String("===")) || line.startsWith(QLatin1String("```")))
            continue;
        QString body;
        const auto m = numbered.match(line);
        if (m.hasMatch()) {
            cur = m.captured(1).toInt();
            body = tidy(m.captured(2));
        } else {
            const auto b = bullet.match(line);
            if (b.hasMatch() && cur >= 0) {
                body = tidy(b.captured(1));
                if (body == QLatin1String("-") || body == QStringLiteral("—") || body == QStringLiteral("–"))
                    body.clear();
                if (body.isEmpty() && emptyOpen) {
                    emptyOpen = false;   // вложенный пустой пункт того же номера
                    continue;
                }
                cur = next(cur);
            } else if (cur >= 0 && !b.hasMatch()) {
                got[cur] = (got.value(cur) + QLatin1Char(' ') + tidy(line)).trimmed();
                emptyOpen = false;
                continue;
            } else {
                continue;
            }
        }
        got[cur] = body;
        emptyOpen = body.isEmpty();
    }
    return got;
}

QString clean(const QString &line) {
    static const QRegularExpression tag(QStringLiteral("^\\[(ЗВУК|SFX|звук)\\]\\s*"));
    static const QRegularExpression braced(QStringLiteral("^[\\[(<].*[\\])>]$"), QRegularExpression::DotMatchesEverythingOption);
    QString t = line;
    t.remove(tag);
    t = tidy(t);
    // кавычки вокруг всего перевода — убрать, если внутри таких кавычек больше нет
    // (в старом Transbik прямые кавычки "…" так и оставались — у них открывающая и закрывающая одинаковые)
    if (t.size() >= 2) {
        const QChar a = t.front(), z = t.back();
        const bool pair = (a == QChar(0x00AB) && z == QChar(0x00BB)) || (a == QChar(0x201C) && z == QChar(0x201D))
                          || (a == QLatin1Char('"') && z == QLatin1Char('"'));
        const QString inner = t.mid(1, t.size() - 2);
        if (pair && !inner.contains(a) && !inner.contains(z))
            t = inner.trimmed();
    }
    const QString up = t.toUpper();
    if (t.isEmpty() || t == QLatin1String("-") || t == QStringLiteral("—") || t == QStringLiteral("–")
        || up == QStringLiteral("ПРОПУСК") || up == QStringLiteral("ПРОПУЩЕНО") || braced.match(t).hasMatch())
        return QStringLiteral("-");
    return t;
}

Pasted paste(QList<Project::Phrase> &phrases, const QString &answer, bool sfxTranslate, const QSet<int> &copied) {
    QList<int> expected;
    QSet<int> known;
    for (const Project::Phrase &p : phrases) {
        known.insert(p.n);
        if (needs(p, sfxTranslate))
            expected << p.n;
    }
    const QMap<int, QString> got = parseAnswer(answer, expected);
    Pasted r;
    r.got = int(got.size());
    for (Project::Phrase &p : phrases) {
        if (!needs(p, sfxTranslate))
            continue;
        const auto it = got.constFind(p.n);
        if (it == got.cend()) {
            if (!translated(p))
                r.missing << p.n;
            continue;
        }
        const QString t = clean(*it);
        // перевод обычно близок по длине к оригиналу; если у многих фраз длина совсем другая,
        // значит, строки попали не на свои номера
        if (t != QLatin1String("-") && p.kind != QLatin1String("sfx")) {
            const int a = int(p.en.size()), b = int(t.size());
            ++r.compared;
            if (a >= 4 && !(b >= 0.3 * a && b <= 3.0 * a))
                ++r.odd;
        }
        if (p.ru != t) {
            r.before.insert(p.n, p.ru);
            if (translated(p) && p.ru != QLatin1String("-"))
                r.replaced << p.n;
            p.ru = t;
        }
        if (!copied.isEmpty() && !copied.contains(p.n))
            r.foreign << p.n;
        ++r.matched;
    }
    r.suspicious = r.compared >= 3 && r.odd >= std::max(2.0, 0.3 * r.compared);
    for (auto it = got.cbegin(); it != got.cend(); ++it)
        if (!known.contains(it.key()))
            r.unknown << it.key();
    return r;
}

} // namespace Translation

QList<Translation::Match> Translation::find(const QList<Project::Phrase> &phrases, const QString &query, bool original, bool matchCase, bool wholeWord) {
    QList<Match> out;
    if (query.isEmpty())
        return out;
    QString pattern = QRegularExpression::escape(query);
    if (wholeWord)
        pattern = QStringLiteral("(?<![\\p{L}\\p{N}_])") + pattern + QStringLiteral("(?![\\p{L}\\p{N}_])");
    QRegularExpression::PatternOptions opt = QRegularExpression::UseUnicodePropertiesOption;
    if (!matchCase)
        opt |= QRegularExpression::CaseInsensitiveOption;
    const QRegularExpression re(pattern, opt);
    for (const Project::Phrase &p : phrases) {
        const QString &t = original ? p.en : p.ru;
        if (t.isEmpty() || (!original && t == QLatin1String("-")))
            continue;
        for (auto it = re.globalMatch(t); it.hasNext();) {
            const auto m = it.next();
            if (m.capturedLength() > 0)
                out << Match{p.n, int(m.capturedStart()), int(m.capturedLength())};
        }
    }
    return out;
}

int Translation::replace(QList<Project::Phrase> &phrases, const QList<Match> &matches, const QString &with) {
    int k = 0;
    for (Project::Phrase &p : phrases) {
        QList<Match> mine;
        for (const Match &m : matches)
            if (m.n == p.n && m.o >= 0 && m.o + m.l <= p.ru.size())
                mine << m;
        // с конца — позиции впереди не сдвигаются
        std::sort(mine.begin(), mine.end(), [](const Match &a, const Match &b) { return a.o > b.o; });
        for (const Match &m : mine) {
            p.ru.replace(m.o, m.l, with);
            ++k;
        }
    }
    return k;
}

