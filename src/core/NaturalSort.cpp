#include "NaturalSort.h"

// Свой разбор вместо системного сравнения строк: одинаковый результат на любом компьютере.
bool naturalLess(const QString &a, const QString &b) {
    qsizetype i = 0, j = 0;
    while (i < a.size() && j < b.size()) {
        if (a[i].isDigit() && b[j].isDigit()) {
            qsizetype i0 = i, j0 = j;
            while (i < a.size() && a[i] == QLatin1Char('0')) ++i;
            while (j < b.size() && b[j] == QLatin1Char('0')) ++j;
            qsizetype is = i, js = j;
            while (i < a.size() && a[i].isDigit()) ++i;
            while (j < b.size() && b[j].isDigit()) ++j;
            const qsizetype la = i - is, lb = j - js;
            if (la != lb)
                return la < lb; // длиннее число — больше
            for (qsizetype k = 0; k < la; ++k)
                if (a[is + k] != b[js + k])
                    return a[is + k] < b[js + k];
            if ((is - i0) != (js - j0))
                return (is - i0) > (js - j0); // «01» раньше «1»
            continue;
        }
        const QChar ca = a[i].toCaseFolded(), cb = b[j].toCaseFolded();
        if (ca != cb)
            return ca < cb;
        ++i;
        ++j;
    }
    if ((a.size() - i) != (b.size() - j))
        return (a.size() - i) < (b.size() - j);
    return a < b; // равны без учёта регистра — порядок всё равно определён
}
